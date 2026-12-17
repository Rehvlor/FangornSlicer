// The 3D viewport: drawing the bodies, the camera, and picking faces and edges.
"use strict";

const V3 = {
  add: (a, b) => [a[0] + b[0], a[1] + b[1], a[2] + b[2]],
  sub: (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]],
  mul: (a, s) => [a[0] * s, a[1] * s, a[2] * s],
  dot: (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2],
  cross: (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]],
  len: (a) => Math.hypot(a[0], a[1], a[2]),
  norm: (a) => { const l = Math.hypot(a[0], a[1], a[2]) || 1; return [a[0] / l, a[1] / l, a[2] / l]; },
};

function decode(text, Type) {
  const raw = atob(text), bytes = new Uint8Array(raw.length);
  for (let i = 0; i < raw.length; ++i) bytes[i] = raw.charCodeAt(i);
  return new Type(bytes.buffer);
}

function multiply(a, b) { // column-major 4x4
  const out = new Float32Array(16);
  for (let c = 0; c < 4; ++c)
    for (let r = 0; r < 4; ++r)
      out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
  return out;
}

const BODY_COLORS = ["#8fa9b8", "#c2a878", "#93b38a", "#b491a8", "#a8a3c4", "#c59584", "#7fb0a9", "#b5b184"];
const rgb = (hex) => { const n = parseInt(hex.trim().slice(1), 16); return [(n >> 16 & 255) / 255, (n >> 8 & 255) / 255, (n & 255) / 255]; };

class View3D {
  constructor(canvas) {
    this.canvas = canvas;
    this.bodies = [];
    this.lines = [];    // sketch outlines: {points, color}
    this.overlay = [];  // gizmo and drawing preview, over everything: {points, color, width}
    this.camera = { target: [0, 0, 10], distance: 260, yaw: -55, pitch: 28 };
    this.hover = null;
    this.marks = [];
    const gl = this.gl = canvas.getContext("webgl2", { antialias: true, alpha: false });
    if (!gl) return;
    this.surface = this.program(
      `#version 300 es
      in vec3 pos; in vec3 nrm; in float mark; uniform mat4 mvp; out vec3 n; flat out float m;
      void main() { n = nrm; m = mark; gl_Position = mvp * vec4(pos, 1.); }`,
      `#version 300 es
      precision highp float; in vec3 n; flat in float m; uniform vec3 color, accent, eye; out vec4 o;
      void main() {
        vec3 u = normalize(n), c = m > 1.5 ? accent : m > .5 ? mix(color, accent, .35) : color;
        float light = .46 + .16 * u.z + .34 * max(dot(u, normalize(vec3(-.4, -.75, .9))), 0.) + .14 * max(dot(u, eye), 0.);
        o = vec4(c * light + .10 * pow(max(dot(u, normalize(eye + normalize(vec3(-.4, -.75, .9)))), 0.), 40.), 1.);
      }`);
    // Lines as quads facing the screen: WebGL draws its own lines one pixel wide everywhere.
    this.stroke = this.program(
      `#version 300 es
      in vec2 corner; in vec3 a; in vec3 b; uniform mat4 mvp; uniform vec2 view; uniform float width, bias;
      void main() {
        vec4 p = mvp * vec4(a, 1.), q = mvp * vec4(b, 1.);
        if (p.w < .1 && q.w < .1) { gl_Position = vec4(2., 2., 2., 1.); return; }
        if (p.w < .1) p = mix(q, p, (q.w - .1) / (q.w - p.w));
        if (q.w < .1) q = mix(p, q, (p.w - .1) / (p.w - q.w));
        vec2 d = (q.xy / q.w - p.xy / p.w) * view;
        d = length(d) > 1e-6 ? normalize(d) : vec2(1., 0.);
        vec4 v = corner.x < .5 ? p : q;
        v.xy += (vec2(-d.y, d.x) * corner.y + d * (corner.x * 2. - 1.) * .5) * width / view * v.w;
        v.z -= bias * v.w;
        gl_Position = v;
      }`,
      `#version 300 es
      precision highp float; uniform vec4 color; out vec4 o; void main() { o = color; }`);
    this.quad = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.quad);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, -1, 1, -1, 0, 1, 1, 1]), gl.STATIC_DRAW);
    this.scratch = this.strokes([[0, 0, 0, 0, 0, 0]], true);
    gl.enable(gl.DEPTH_TEST);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    new ResizeObserver(() => this.redraw()).observe(canvas);
  }

  program(vertex, fragment) {
    const gl = this.gl, p = gl.createProgram();
    for (const [type, source] of [[gl.VERTEX_SHADER, vertex], [gl.FRAGMENT_SHADER, fragment]]) {
      const s = gl.createShader(type);
      gl.shaderSource(s, source);
      gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
      gl.attachShader(p, s);
    }
    gl.linkProgram(p);
    const u = {};
    for (let i = 0; i < gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS); ++i) {
      const name = gl.getActiveUniform(p, i).name;
      u[name] = gl.getUniformLocation(p, name);
    }
    return { p, u, attrib: (name) => gl.getAttribLocation(p, name) };
  }

  attribute(buffer, program, name, size, divisor = 0, stride = 0, offset = 0) {
    const gl = this.gl, at = program.attrib(name);
    gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
    gl.enableVertexAttribArray(at);
    gl.vertexAttribPointer(at, size, gl.FLOAT, false, stride, offset);
    gl.vertexAttribDivisor(at, divisor);
  }

  // A batch of polylines, each a flat list of coordinates.
  strokes(polylines) {
    const gl = this.gl, batch = { vao: gl.createVertexArray(), buffer: gl.createBuffer(), count: 0 };
    gl.bindVertexArray(batch.vao);
    this.attribute(this.quad, this.stroke, "corner", 2);
    this.attribute(batch.buffer, this.stroke, "a", 3, 1, 24, 0);
    this.attribute(batch.buffer, this.stroke, "b", 3, 1, 24, 12);
    gl.bindVertexArray(null);
    this.fill(batch, polylines);
    return batch;
  }
  fill(batch, polylines) {
    const data = [];
    for (const l of polylines)
      for (let i = 0; i + 5 < l.length; i += 3) data.push(l[i], l[i + 1], l[i + 2], l[i + 3], l[i + 4], l[i + 5]);
    this.gl.bindBuffer(this.gl.ARRAY_BUFFER, batch.buffer);
    this.gl.bufferData(this.gl.ARRAY_BUFFER, new Float32Array(data), this.gl.DYNAMIC_DRAW);
    batch.count = data.length / 6;
  }
  discard(batch) { this.gl.deleteBuffer(batch.buffer); this.gl.deleteVertexArray(batch.vao); }

  setBodies(bodies) {
    if (!this.gl) return;
    const gl = this.gl;
    for (const b of this.bodies) {
      [b.posBuffer, b.nrmBuffer, b.markBuffer, b.idxBuffer].forEach((x) => gl.deleteBuffer(x));
      gl.deleteVertexArray(b.vao);
      this.discard(b.outline);
    }
    this.bodies = bodies.map((source) => {
      const b = {
        id: source.id, min: source.min, max: source.max, faces: source.faces,
        pos: decode(source.pos, Float32Array), idx: decode(source.idx, Uint32Array), face: decode(source.face, Int32Array),
        edges: source.edges.map((e) => ({ ...e, pts: decode(e.pts, Float32Array) })), vao: gl.createVertexArray(),
      };
      b.faceOfVertex = new Int32Array(b.pos.length / 3);
      for (let i = 0; i < b.idx.length; ++i) b.faceOfVertex[b.idx[i]] = b.face[i / 3 | 0];
      gl.bindVertexArray(b.vao);
      const buffer = (data) => { const x = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, x); gl.bufferData(gl.ARRAY_BUFFER, data, gl.STATIC_DRAW); return x; };
      b.posBuffer = buffer(b.pos);
      this.attribute(b.posBuffer, this.surface, "pos", 3);
      b.nrmBuffer = buffer(decode(source.nrm, Float32Array));
      this.attribute(b.nrmBuffer, this.surface, "nrm", 3);
      b.markBuffer = buffer(new Float32Array(b.faceOfVertex.length));
      this.attribute(b.markBuffer, this.surface, "mark", 1);
      b.idxBuffer = gl.createBuffer();
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, b.idxBuffer);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, b.idx, gl.STATIC_DRAW);
      gl.bindVertexArray(null);
      b.outline = this.strokes(b.edges.filter((e) => !e.smooth).map((e) => e.pts));
      return b;
    });
    this.setMarks(this.marks);
  }

  // Picked and hovered faces are coloured, edges thickened.
  setMarks(picks, hover = this.hover) {
    this.marks = picks;
    this.hover = hover;
    if (!this.gl) return;
    for (const b of this.bodies) {
      const level = new Float32Array(b.faces.length);
      const mark = (p, v) => {
        if (!p || p.body !== b.id) return;
        if (p.kind === "body" || (p.kind === "object" && p.ref === b.id)) level.fill(v);
        else if (p.kind === "object") b.faces.forEach((f, i) => { if (f.ref.startsWith(p.ref + ".")) level[i] = Math.max(level[i], v); });
        else if (p.kind === "face") b.faces.forEach((f, i) => { if (f.ref === p.ref) level[i] = Math.max(level[i], v); });
      };
      picks.forEach((p) => mark(p, p.soft ? 1 : 2));
      mark(hover, 1);
      const signature = level.join("");
      if (signature === b.signature) continue;
      b.signature = signature;
      this.gl.bindBuffer(this.gl.ARRAY_BUFFER, b.markBuffer);
      this.gl.bufferData(this.gl.ARRAY_BUFFER, Float32Array.from(b.faceOfVertex, (f) => level[f]), this.gl.STATIC_DRAW);
    }
    this.redraw();
  }

  // ---- Camera ---------------------------------------------------------------------------------

  axes() {
    const y = this.camera.yaw * Math.PI / 180, p = this.camera.pitch * Math.PI / 180;
    const back = [Math.cos(p) * Math.cos(y), Math.cos(p) * Math.sin(y), Math.sin(p)];
    const right = [-Math.sin(y), Math.cos(y), 0];
    return { back, right, up: V3.cross(back, right) };
  }
  eye() { return V3.add(this.camera.target, V3.mul(this.axes().back, this.camera.distance)); }

  matrix() {
    const { back, right, up } = this.axes(), e = this.eye(), w = this.canvas.clientWidth || 1, h = this.canvas.clientHeight || 1;
    const view = [right[0], up[0], back[0], 0, right[1], up[1], back[1], 0, right[2], up[2], back[2], 0, -V3.dot(right, e), -V3.dot(up, e), -V3.dot(back, e), 1];
    const f = 1 / Math.tan(17.5 * Math.PI / 180), near = this.camera.distance / 50, far = this.camera.distance * 20 + 2000;
    const projection = [f * h / w, 0, 0, 0, 0, f, 0, 0, 0, 0, (far + near) / (near - far), -1, 0, 0, 2 * far * near / (near - far), 0];
    return multiply(projection, view);
  }

  // Screen position in pixels, and the distance in front of the camera.
  project(p, m = this.matrix()) {
    const w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
    return [((m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12]) / w + 1) / 2 * this.canvas.clientWidth,
            (1 - (m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13]) / w) / 2 * this.canvas.clientHeight, w];
  }
  ray(x, y) {
    const { back, right, up } = this.axes(), t = Math.tan(17.5 * Math.PI / 180), w = this.canvas.clientWidth, h = this.canvas.clientHeight;
    const dir = V3.add(V3.mul(back, -1), V3.add(V3.mul(right, (2 * x / w - 1) * t * w / h), V3.mul(up, (1 - 2 * y / h) * t)));
    return { origin: this.eye(), dir: V3.norm(dir) };
  }
  // Millimetres one pixel spans at a point.
  pixel(p) { return Math.max(0.0001, this.project(p)[2]) * 2 * Math.tan(17.5 * Math.PI / 180) / (this.canvas.clientHeight || 1); }

  orbit(dx, dy) {
    this.camera.yaw -= dx * 0.4;
    this.camera.pitch = Math.max(-89.9, Math.min(89.9, this.camera.pitch + dy * 0.4));
    this.redraw();
  }
  pan(dx, dy) {
    const { right, up } = this.axes(), s = this.pixel(this.camera.target);
    this.camera.target = V3.add(this.camera.target, V3.add(V3.mul(right, -dx * s), V3.mul(up, dy * s)));
    this.redraw();
  }
  zoom(factor, x, y) {
    const before = this.camera.distance, next = Math.max(2, Math.min(20000, before * factor));
    const r = this.ray(x, y), { back } = this.axes(); // towards the cursor
    const t = V3.dot(V3.sub(this.camera.target, r.origin), back) / V3.dot(r.dir, back);
    const at = V3.add(r.origin, V3.mul(r.dir, t));
    this.camera.target = V3.add(at, V3.mul(V3.sub(this.camera.target, at), next / before));
    this.camera.distance = next;
    this.redraw();
  }
  look(yaw, pitch) { Object.assign(this.camera, { yaw, pitch }); this.redraw(); }
  fit() {
    let lo = [1e9, 1e9, 1e9], hi = [-1e9, -1e9, -1e9];
    for (const b of this.bodies) for (let i = 0; i < 3; ++i) { lo[i] = Math.min(lo[i], b.min[i]); hi[i] = Math.max(hi[i], b.max[i]); }
    if (!this.bodies.length) { lo = [-50, -50, 0]; hi = [50, 50, 30]; }
    this.camera.target = V3.mul(V3.add(lo, hi), 0.5);
    this.camera.distance = Math.max(20, V3.len(V3.sub(hi, lo)) * 2.1);
    this.redraw();
  }

  // ---- Picking --------------------------------------------------------------------------------

  // The edge under the cursor, else the face.
  pick(x, y, want = "any") {
    const { origin, dir } = this.ray(x, y);
    let best = Infinity, hit = null;
    for (const b of this.bodies) {
      const { pos, idx } = b;
      for (let i = 0; i < idx.length; i += 3) {
        const a = idx[i] * 3, c = idx[i + 1] * 3, d = idx[i + 2] * 3;
        const ax = pos[a], ay = pos[a + 1], az = pos[a + 2];
        const e1x = pos[c] - ax, e1y = pos[c + 1] - ay, e1z = pos[c + 2] - az, e2x = pos[d] - ax, e2y = pos[d + 1] - ay, e2z = pos[d + 2] - az;
        const px = dir[1] * e2z - dir[2] * e2y, py = dir[2] * e2x - dir[0] * e2z, pz = dir[0] * e2y - dir[1] * e2x;
        const det = e1x * px + e1y * py + e1z * pz;
        if (det > -1e-12 && det < 1e-12) continue;
        const tx = origin[0] - ax, ty = origin[1] - ay, tz = origin[2] - az, u = (tx * px + ty * py + tz * pz) / det;
        if (u < 0 || u > 1) continue;
        const qx = ty * e1z - tz * e1y, qy = tz * e1x - tx * e1z, qz = tx * e1y - ty * e1x, v = (dir[0] * qx + dir[1] * qy + dir[2] * qz) / det;
        if (v < 0 || u + v > 1) continue;
        const t = (e2x * qx + e2y * qy + e2z * qz) / det;
        if (t > 1e-6 && t < best) { best = t; hit = { body: b, face: b.face[i / 3] }; }
      }
    }
    const point = hit && V3.add(origin, V3.mul(dir, best));
    if (want !== "face") {
      const m = this.matrix(), behind = hit ? this.project(point, m)[2] * 1.01 + this.pixel(point) * 8 : Infinity;
      let near = 8, edge = null;
      for (const b of this.bodies)
        for (const e of b.edges) {
          if (e.smooth) continue;
          let p = null;
          for (let i = 0; i < e.pts.length; i += 3) {
            const q = this.project([e.pts[i], e.pts[i + 1], e.pts[i + 2]], m);
            if (p && p[2] > 0 && q[2] > 0) {
              const dx = q[0] - p[0], dy = q[1] - p[1], l = dx * dx + dy * dy;
              const t = l < 1e-9 ? 0 : Math.max(0, Math.min(1, ((x - p[0]) * dx + (y - p[1]) * dy) / l));
              const d = Math.hypot(p[0] + t * dx - x, p[1] + t * dy - y);
              if (d < near && p[2] + t * (q[2] - p[2]) < behind) { near = d; edge = { kind: "edge", body: b.id, ref: e.ref, point }; }
            }
            p = q;
          }
        }
      if (edge) return edge;
      if (want === "edge" && !hit) return null;
    }
    return hit && { kind: "face", body: hit.body.id, ref: hit.body.faces[hit.face].ref, point };
  }

  // ---- Drawing --------------------------------------------------------------------------------

  redraw() {
    if (this.pending || !this.gl) return;
    this.pending = true;
    requestAnimationFrame(() => { this.pending = false; this.draw(); });
  }

  drawStrokes(batch, color, width, bias, mvp) {
    const gl = this.gl, u = this.stroke.u, scale = window.devicePixelRatio || 1;
    if (!batch.count) return;
    gl.useProgram(this.stroke.p);
    gl.uniformMatrix4fv(u.mvp, false, mvp);
    gl.uniform2f(u.view, this.canvas.width, this.canvas.height);
    gl.uniform4f(u.color, ...color, color.length < 4 ? 1 : undefined);
    gl.uniform1f(u.width, width * scale);
    gl.uniform1f(u.bias, bias);
    gl.bindVertexArray(batch.vao);
    gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, batch.count);
  }

  buildGrid() {
    const w = App.bed.w / 2, d = App.bed.d / 2, minor = [], major = [];
    for (const [half, other, swap] of [[w, d, false], [d, w, true]])
      for (let k = 0; k * 10 <= half; ++k)
        for (const s of k ? [k * 10, -k * 10] : [0])
          (k % 5 ? minor : major).push(swap ? [-other, s, 0, other, s, 0] : [s, -other, 0, s, other, 0]);
    major.push([-w, -d, 0, w, -d, 0, w, d, 0, -w, d, 0, -w, -d, 0]);
    if (this.grid) Object.values(this.grid).forEach((b) => this.discard(b));
    const reach = Math.max(w, d);
    this.grid = { minor: this.strokes(minor), major: this.strokes(major), x: this.strokes([[0, 0, 0, reach, 0, 0]]), y: this.strokes([[0, 0, 0, 0, reach, 0]]) };
  }

  draw() {
    const gl = this.gl, scale = window.devicePixelRatio || 1;
    const width = Math.round(this.canvas.clientWidth * scale), height = Math.round(this.canvas.clientHeight * scale);
    if (!width || !height) return;
    if (this.canvas.width !== width || this.canvas.height !== height) { this.canvas.width = width; this.canvas.height = height; }
    const style = getComputedStyle(document.documentElement), css = (name) => rgb(style.getPropertyValue(name));
    const back = css("--view-bg"), accent = css("--main-color-fixed"), ink = css("--view-ink");
    gl.viewport(0, 0, width, height);
    gl.clearColor(...back, 1);
    gl.depthMask(true);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    const mvp = this.matrix();

    gl.useProgram(this.surface.p);
    gl.uniformMatrix4fv(this.surface.u.mvp, false, mvp);
    gl.uniform3f(this.surface.u.accent, ...accent);
    gl.uniform3f(this.surface.u.eye, ...this.axes().back);
    gl.enable(gl.POLYGON_OFFSET_FILL);
    gl.polygonOffset(1, 1);
    this.bodies.forEach((b, i) => {
      gl.uniform3f(this.surface.u.color, ...rgb(BODY_COLORS[i % BODY_COLORS.length]));
      gl.bindVertexArray(b.vao);
      gl.drawElements(gl.TRIANGLES, b.idx.length, gl.UNSIGNED_INT, 0);
    });
    gl.disable(gl.POLYGON_OFFSET_FILL);

    gl.enable(gl.BLEND);
    if (!this.grid) this.buildGrid();
    gl.depthMask(false);
    this.drawStrokes(this.grid.minor, [...ink, 0.10], 1, 0, mvp);
    this.drawStrokes(this.grid.major, [...ink, 0.22], 1, 0, mvp);
    this.drawStrokes(this.grid.x, [0.85, 0.3, 0.28, 0.9], 1.5, 0, mvp);
    this.drawStrokes(this.grid.y, [0.35, 0.65, 0.3, 0.9], 1.5, 0, mvp);
    gl.depthMask(true);
    for (const b of this.bodies) this.drawStrokes(b.outline, [0.1, 0.13, 0.15, 0.75], 1.2, 0.00008, mvp);

    const one = (points, color, w, bias) => { this.fill(this.scratch, [points]); this.drawStrokes(this.scratch, color, w, bias, mvp); };
    const edge = (p, color, w) => {
      const b = p && p.kind === "edge" && this.bodies.find((x) => x.id === p.body);
      if (b) b.edges.forEach((e) => { if (e.ref === p.ref) one(e.pts, color, w, 0.0004); });
    };
    this.marks.forEach((p) => edge(p, [...accent, 1], 4.5));
    edge(this.hover, [...accent, 0.7], 4.5);
    for (const l of this.lines) one(l.points, l.color, l.width || 2, 0.0002);
    gl.disable(gl.DEPTH_TEST);
    for (const l of this.overlay) one(l.points, l.color, l.width || 2, 0);
    gl.enable(gl.DEPTH_TEST);
    gl.disable(gl.BLEND);
    gl.bindVertexArray(null);
  }
}

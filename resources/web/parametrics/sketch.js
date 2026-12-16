// The sketch editor: shapes drawn and edited on a flat page, as in a vector drawing program, each
// with its dimensions as parameters. Free curves can also be constrained.
"use strict";

const rad = (a) => a * Math.PI / 180;
const turn = ([x, y], a) => [x * Math.cos(a) - y * Math.sin(a), x * Math.sin(a) + y * Math.cos(a)];
const KAPPA = 0.5522847498;

class SketchEditor {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext("2d");
    this.tool = "select";
    this.selected = [];   // entity ids
    this.node = null;     // in node editing: {entity, nodes: [ids], segments: [ids of their first node]}
    this.view = { x: 0, y: 0, scale: 5 };
    this.drag = null;
    this.pen = null;      // id of the path being drawn
    this.cursor = [0, 0];
    this.guides = [];
    new ResizeObserver(() => this.redraw()).observe(canvas);
    canvas.addEventListener("pointerdown", (e) => this.down(e));
    canvas.addEventListener("pointermove", (e) => this.move(e));
    canvas.addEventListener("pointerup", (e) => this.up(e));
    canvas.addEventListener("pointercancel", () => { this.drag = null; App.endGesture(); this.redraw(); });
    canvas.addEventListener("dblclick", (e) => this.doubleClick(e));
    canvas.addEventListener("contextmenu", (e) => e.preventDefault());
    canvas.addEventListener("wheel", (e) => {
      e.preventDefault();
      const [x, y] = this.page(e), k = Math.exp(-e.deltaY * 0.0012), s = Math.max(0.2, Math.min(400, this.view.scale * k));
      this.view.x = x + (this.view.x - x) * this.view.scale / s;
      this.view.y = y + (this.view.y - y) * this.view.scale / s;
      this.view.scale = s;
      this.redraw();
    }, { passive: false });
  }

  get sketch() { return App.sketch(); }
  entity(id) { return this.sketch && this.sketch.entities.find((e) => e.id === id); }
  v(e, key) { return App.entityValue(e, key); }

  open() {
    this.selected = [];
    this.node = this.pen = this.drag = null;
    this.setTool("select");
    this.fit();
  }
  setTool(tool) {
    if (this.pen) this.endPen();
    this.tool = tool;
    if (tool !== "select") { this.selected = []; this.node = null; }
    this.canvas.style.cursor = tool === "select" ? "default" : "crosshair";
    this.redraw();
    App.notify("sketch");
  }
  select(ids) {
    this.selected = ids;
    if (this.node && (ids.length !== 1 || ids[0] !== this.node.entity)) this.node = null;
    this.redraw();
    App.notify("sketch");
  }

  // ---- Page and screen ------------------------------------------------------------------------

  screen([x, y]) { return [(x - this.view.x) * this.view.scale + this.canvas.clientWidth / 2, this.canvas.clientHeight / 2 - (y - this.view.y) * this.view.scale]; }
  page(e) {
    const r = this.canvas.getBoundingClientRect();
    return [(e.clientX - r.left - r.width / 2) / this.view.scale + this.view.x, (r.height / 2 - (e.clientY - r.top)) / this.view.scale + this.view.y];
  }
  gridStep() { return [0.1, 0.5, 1, 5, 10, 50, 100].find((s) => s * this.view.scale >= 9) || 100; }
  snap([x, y], e) {
    if (e && e.altKey) return [round(x), round(y)];
    const near = 8 / this.view.scale;
    for (const p of this.snapPoints) if (Math.hypot(p[0] - x, p[1] - y) < near) return [round(p[0]), round(p[1])];
    const g = Math.min(1, this.gridStep());
    return [round(Math.round(x / g) * g), round(Math.round(y / g) * g)];
  }
  fit() {
    const boxes = this.sketch.entities.map((e) => this.bounds(e));
    for (const l of this.reference()) for (const p of l) boxes.push([p[0], p[1], p[0], p[1]]);
    const b = boxes.length ? boxes.reduce((a, c) => [Math.min(a[0], c[0]), Math.min(a[1], c[1]), Math.max(a[2], c[2]), Math.max(a[3], c[3])]) : [-40, -30, 40, 30];
    this.view.x = (b[0] + b[2]) / 2;
    this.view.y = (b[1] + b[3]) / 2;
    this.view.scale = Math.max(0.3, Math.min(60, 0.75 * Math.min((this.canvas.clientWidth || 800) / Math.max(5, b[2] - b[0]), (this.canvas.clientHeight || 600) / Math.max(5, b[3] - b[1]))));
    this.redraw();
  }

  // ---- Outlines -------------------------------------------------------------------------------

  // The outline of an entity about its own origin, as nodes with relative handles.
  nodesOf(e) {
    const n = (x, y, ix = 0, iy = 0, ox = 0, oy = 0) => ({ x, y, ix, iy, ox, oy });
    const w = this.v(e, "w") / 2, h = this.v(e, "h") / 2;
    switch (e.type) {
    case "path": {
      if (this.drag && this.drag.live) return e.nodes;
      const f = App.resolved.features[App.sketchId], r = f && f.entities && f.entities[e.id];
      return r && r.nodes && r.nodes.length === e.nodes.length && (e.constraints || []).length ? r.nodes : e.nodes;
    }
    case "ellipse":
      return [n(w, 0, 0, -h * KAPPA, 0, h * KAPPA), n(0, h, w * KAPPA, 0, -w * KAPPA, 0), n(-w, 0, 0, h * KAPPA, 0, -h * KAPPA), n(0, -h, -w * KAPPA, 0, w * KAPPA, 0)];
    case "rect": case "slot": {
      const r = Math.max(0, Math.min(w, h, e.type === "slot" ? Infinity : this.v(e, "r"))), k = r * KAPPA;
      if (r < 1e-6) return [n(-w, -h), n(w, -h), n(w, h), n(-w, h)];
      const out = [];
      for (const [x, y, dx, dy] of [[w, -h, 1, -1], [w, h, 1, 1], [-w, h, -1, 1], [-w, -h, -1, -1]]) {
        const a = [x - dx * r, y], b = [x, y - dy * r], first = dx * dy < 0 ? [a, [dx * k, 0], b, [0, dy * k]] : [b, [0, dy * k], a, [dx * k, 0]];
        out.push(n(...first[0], 0, 0, ...first[1]), n(...first[2], ...first[3], 0, 0));
      }
      return out;
    }
    case "polygon": case "star": {
      const count = Math.max(3, Math.min(200, Math.round(this.v(e, "n")))), star = e.type === "star", total = star ? count * 2 : count, out = [];
      for (let i = 0; i < total; ++i) {
        const r = (star && i % 2 ? this.v(e, "d2") : this.v(e, "d")) / 2, a = Math.PI / 2 + 2 * Math.PI * i / total;
        out.push(n(r * Math.cos(a), r * Math.sin(a)));
      }
      return out;
    }
    case "gear": { // a sketch of the teeth; the real involutes are built by the kernel
      const z = Math.max(5, Math.min(200, Math.round(this.v(e, "n")))), m = this.v(e, "m"), rp = m * z / 2, out = [];
      for (let i = 0; i < z; ++i)
        for (const [r, a] of [[rp - 1.25 * m, -0.29], [rp, -0.25], [rp + m, -0.12], [rp + m, 0.12], [rp, 0.25], [rp - 1.25 * m, 0.29]]) {
          const t = 2 * Math.PI * (i + a) / z;
          out.push(n(r * Math.cos(t), r * Math.sin(t)));
        }
      return out;
    }
    }
    return [];
  }

  trace(e) {
    const path = new Path2D(), a = rad(this.v(e, "rot")), o = [this.v(e, "x"), this.v(e, "y")];
    const at = (x, y) => { const p = turn([x, y], a); return this.screen([p[0] + o[0], p[1] + o[1]]); };
    if (e.type === "text") {
      const s = this.v(e, "size") / (e.outline_size || 10);
      for (const l of e.outlines || []) { l.forEach((p, i) => path[i ? "lineTo" : "moveTo"](...at(p[0] * s, p[1] * s))); path.closePath(); }
      return path;
    }
    const nodes = this.nodesOf(e), closed = e.type !== "path" || e.closed;
    nodes.forEach((n, i) => {
      if (!i) return path.moveTo(...at(n.x, n.y));
      this.curveTo(path, nodes[i - 1], n, at);
    });
    if (closed && nodes.length > 1) { this.curveTo(path, nodes[nodes.length - 1], nodes[0], at); path.closePath(); }
    return path;
  }
  curveTo(path, p, n, at) {
    if (p.ox || p.oy || n.ix || n.iy)
      path.bezierCurveTo(...at(p.x + (p.ox || 0), p.y + (p.oy || 0)), ...at(n.x + (n.ix || 0), n.y + (n.iy || 0)), ...at(n.x, n.y));
    else path.lineTo(...at(n.x, n.y));
  }

  // Extents about the entity's own origin, not rotated.
  localBox(e) {
    if (e.type === "text") {
      const s = this.v(e, "size") / (e.outline_size || 10), pts = (e.outlines || []).flat();
      if (!pts.length) return [-5, -5, 5, 5];
      return pts.reduce((b, p) => [Math.min(b[0], p[0] * s), Math.min(b[1], p[1] * s), Math.max(b[2], p[0] * s), Math.max(b[3], p[1] * s)], [1e9, 1e9, -1e9, -1e9]);
    }
    if (["rect", "slot", "ellipse"].includes(e.type)) { const w = this.v(e, "w") / 2, h = this.v(e, "h") / 2; return [-w, -h, w, h]; }
    if (["polygon", "star"].includes(e.type)) { const r = this.v(e, "d") / 2; return [-r, -r, r, r]; }
    if (e.type === "gear") { const r = this.v(e, "m") * (this.v(e, "n") / 2 + 1); return [-r, -r, r, r]; }
    const b = [1e9, 1e9, -1e9, -1e9], nodes = this.nodesOf(e);
    nodes.forEach((n, i) => {
      const p = nodes[(i + 1) % nodes.length];
      for (let k = 0; k <= 8; ++k) { // close enough for a frame
        if (k && i === nodes.length - 1 && !e.closed) break;
        const t = k / 8, u = 1 - t, c = [u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t];
        const x = c[0] * n.x + c[1] * (n.x + (n.ox || 0)) + c[2] * (p.x + (p.ix || 0)) + c[3] * p.x, y = c[0] * n.y + c[1] * (n.y + (n.oy || 0)) + c[2] * (p.y + (p.iy || 0)) + c[3] * p.y;
        b[0] = Math.min(b[0], x); b[1] = Math.min(b[1], y); b[2] = Math.max(b[2], x); b[3] = Math.max(b[3], y);
      }
    });
    return b;
  }
  toPage(e, p) { const q = turn(p, rad(this.v(e, "rot"))); return [q[0] + this.v(e, "x"), q[1] + this.v(e, "y")]; }
  toLocal(e, p) { return turn([p[0] - this.v(e, "x"), p[1] - this.v(e, "y")], -rad(this.v(e, "rot"))); }
  corners(e) { const b = this.localBox(e); return [[b[0], b[1]], [b[2], b[1]], [b[2], b[3]], [b[0], b[3]]].map((p) => this.toPage(e, p)); }
  bounds(e) {
    const c = this.corners(e);
    return [Math.min(...c.map((p) => p[0])), Math.min(...c.map((p) => p[1])), Math.max(...c.map((p) => p[0])), Math.max(...c.map((p) => p[1]))];
  }

  // The edges of the bodies that lie in the sketch plane, to draw over.
  reference() {
    const s = App.built.sketches[App.sketchId];
    if (!s) return [];
    if (this.refFor === App.built && this.refId === App.sketchId) return this.refLines;
    const f = s.frame, out = [];
    for (const b of App.view.bodies)
      for (const e of b.edges) {
        const line = [];
        for (let i = 0; i < e.pts.length; i += 3) {
          const d = V3.sub([e.pts[i], e.pts[i + 1], e.pts[i + 2]], f.o);
          if (Math.abs(V3.dot(d, f.n)) > 0.02) { line.length = 0; break; }
          line.push([V3.dot(d, f.x), V3.dot(d, f.y)]);
        }
        if (line.length) out.push(line);
      }
    this.refFor = App.built;
    this.refId = App.sketchId;
    return this.refLines = out;
  }

  get snapPoints() {
    const out = [[0, 0]], moving = this.drag ? this.selected : [];
    for (const l of this.reference()) out.push(l[0], l[l.length - 1]);
    for (const e of this.sketch.entities) {
      if (moving.includes(e.id) && !(this.node && this.node.entity === e.id)) continue;
      if (e.type === "path") this.nodesOf(e).forEach((n) => { if (!(this.drag && this.drag.skip && this.drag.skip.includes(n.id))) out.push(this.toPage(e, [n.x, n.y])); });
      else out.push([this.v(e, "x"), this.v(e, "y")], ...this.corners(e));
    }
    return out;
  }

  // ---- Hit tests ------------------------------------------------------------------------------

  hitEntity(p) {
    const s = this.screen(p), ctx = this.ctx;
    ctx.save();
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.lineWidth = 10;
    let found = null;
    for (const e of [...this.sketch.entities].sort((a, b) => this.area(a) - this.area(b))) {
      const path = this.trace(e);
      if (ctx.isPointInStroke(path, ...s) || ((e.type !== "path" || e.closed) && ctx.isPointInPath(path, ...s, "evenodd"))) { found = e; break; }
    }
    ctx.restore();
    return found;
  }
  area(e) { const b = this.bounds(e); return (b[2] - b[0]) * (b[3] - b[1]); }

  handles(e) {
    const b = this.localBox(e), mx = (b[0] + b[2]) / 2, my = (b[1] + b[3]) / 2;
    const at = (x, y) => this.screen(this.toPage(e, [x, y])), out = [];
    for (const sx of [-1, 0, 1])
      for (const sy of [-1, 0, 1])
        if (sx || sy) out.push({ sx, sy, at: at(sx < 0 ? b[0] : sx > 0 ? b[2] : mx, sy < 0 ? b[1] : sy > 0 ? b[3] : my) });
    const top = at(mx, b[3]), a = rad(this.v(e, "rot"));
    out.push({ rotate: true, at: [top[0] - Math.sin(a) * 26, top[1] - Math.cos(a) * 26] });
    return out;
  }
  segmentAt(e, p) {
    const s = this.screen(p), nodes = this.nodesOf(e), o = (x, y) => this.screen(this.toPage(e, [x, y]));
    const ctx = this.ctx;
    ctx.save();
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.lineWidth = 12;
    let found = null;
    for (let i = 0; i < (e.closed ? nodes.length : nodes.length - 1) && !found; ++i) {
      const path = new Path2D();
      path.moveTo(...o(nodes[i].x, nodes[i].y));
      this.curveTo(path, nodes[i], nodes[(i + 1) % nodes.length], o);
      if (ctx.isPointInStroke(path, ...s)) found = nodes[i].id;
    }
    ctx.restore();
    return found;
  }

  // ---- Pointer --------------------------------------------------------------------------------

  down(e) {
    if (!this.sketch) return;
    this.canvas.focus();
    try { this.canvas.setPointerCapture(e.pointerId); } catch (_) { /* a synthetic pointer */ }
    const p = this.page(e), q = this.screen(p);
    if (e.button !== 0) {
      if (this.pen && e.button === 2) return this.endPen();
      this.drag = { pan: true, from: [e.clientX, e.clientY], view: { ...this.view } };
      return;
    }
    const near = (a) => Math.hypot(a[0] - q[0], a[1] - q[1]) < 8;

    if (this.tool === "pen") return this.penDown(this.snap(p, e));
    if (this.tool !== "select") {
      this.drag = { create: this.tool, from: this.snap(p, e), to: this.snap(p, e) };
      return;
    }

    if (this.node) {
      const entity = this.entity(this.node.entity);
      if (entity) {
        for (const n of this.nodesOf(entity))
          for (const side of ["o", "i"])
            if (this.node.nodes.includes(n.id) && (n[side + "x"] || n[side + "y"]) && near(this.screen(this.toPage(entity, [n.x + n[side + "x"], n.y + n[side + "y"]])))) {
              this.drag = { handle: side, id: n.id, entity: entity.id, live: true };
              return;
            }
        const n = this.nodesOf(entity).find((n) => near(this.screen(this.toPage(entity, [n.x, n.y]))));
        if (n) {
          const add = e.shiftKey || e.ctrlKey;
          this.node.segments = [];
          if (!this.node.nodes.includes(n.id)) this.node.nodes = add ? [...this.node.nodes, n.id] : [n.id];
          else if (add) this.node.nodes = this.node.nodes.filter((x) => x !== n.id);
          this.drag = { nodes: clone(this.nodesOf(entity)), entity: entity.id, from: p, grab: n.id, skip: this.node.nodes, live: true };
          App.notify("sketch");
          return this.redraw();
        }
        const segment = this.segmentAt(entity, p);
        if (segment) {
          this.node.nodes = [];
          this.node.segments = e.shiftKey || e.ctrlKey ? [...new Set([...this.node.segments, segment])] : [segment];
          App.notify("sketch");
          return this.redraw();
        }
      }
    } else if (this.selected.length === 1) {
      const entity = this.entity(this.selected[0]), h = entity && this.handles(entity).find((h) => near(h.at));
      if (h) {
        this.drag = { resize: h, entity: entity.id, start: clone(entity), box: this.localBox(entity), values: this.values(entity) };
        return;
      }
    }

    const hit = this.hitEntity(p);
    if (hit) {
      const add = e.shiftKey || e.ctrlKey;
      if (!this.selected.includes(hit.id)) this.select(add ? [...this.selected, hit.id] : [hit.id]);
      else if (add) return this.select(this.selected.filter((x) => x !== hit.id));
      this.drag = { move: true, from: p, start: Object.fromEntries(this.selected.map((id) => [id, [this.v(this.entity(id), "x"), this.v(this.entity(id), "y")]])), boxes: this.selected.map((id) => this.bounds(this.entity(id))) };
    } else {
      this.node = null;
      if (!e.shiftKey) this.select([]);
      this.drag = { sweep: true, from: p, to: p };
    }
  }

  values(e) { return Object.fromEntries(Object.keys(e.p).map((k) => [k, this.v(e, k)])); }

  // Writes a value a drag changed; one driven by a formula is left alone and said so once.
  put(e, key, value) {
    if (typeof e.p[key] === "string") {
      if (!this.drag || !this.drag.warned) App.toast(T("msg_formula_driven", "\"%s\" is driven by a formula. Change the variable, or type a number here.", [["x", "X"], ["y", "Y"], ["rot", T("p_rotation", "Rotation")], ...ENTITIES[e.type].p].find((p) => p[0] === key)[1]));
      if (this.drag) this.drag.warned = true;
      return;
    }
    e.p[key] = round(value);
  }

  move(e) {
    if (!this.sketch) return;
    const p = this.page(e), d = this.drag;
    this.cursor = this.snap(p, e);
    if (d && d.pan) {
      this.view.x = d.view.x - (e.clientX - d.from[0]) / this.view.scale;
      this.view.y = d.view.y + (e.clientY - d.from[1]) / this.view.scale;
      return this.redraw();
    }
    App.notify("cursor");
    if (!d) return this.redraw();
    this.guides = [];
    if (d.create) {
      d.to = this.snap(p, e);
      d.square = e.ctrlKey;
      d.centred = e.shiftKey;
    } else if (d.sweep) d.to = p;
    else if (d.penNode) {
      App.change(() => {
        const path = this.entity(this.pen), n = path.nodes[path.nodes.length - 1], to = this.cursor;
        Object.assign(n, { ox: round(to[0] - n.x), oy: round(to[1] - n.y), ix: round(n.x - to[0]), iy: round(n.y - to[1]) });
      }, "pen");
    } else if (d.move) this.moveEntities(p, e);
    else if (d.resize) this.resize(p, e);
    else if (d.handle) {
      App.change(() => {
        const entity = this.entity(d.entity), n = entity.nodes.find((n) => n.id === d.id), l = this.toLocal(entity, p);
        const x = round(l[0] - n.x), y = round(l[1] - n.y), other = d.handle === "o" ? "i" : "o";
        n[d.handle + "x"] = x;
        n[d.handle + "y"] = y;
        const length = Math.hypot(n[other + "x"] || 0, n[other + "y"] || 0), now = Math.hypot(x, y);
        if (length && now && !e.altKey) { n[other + "x"] = round(-x / now * length); n[other + "y"] = round(-y / now * length); } // stays smooth
      }, "handle");
    } else if (d.nodes) {
      const entity = this.entity(d.entity), grab = d.nodes.find((n) => n.id === d.grab), to = this.toLocal(entity, this.snap(p, e));
      const dx = to[0] - grab.x, dy = to[1] - grab.y;
      if (!d.moved && Math.hypot(p[0] - d.from[0], p[1] - d.from[1]) * this.view.scale < 3) return;
      d.moved = App.sketchBusy = true;
      App.change(() => d.nodes.forEach((n, i) => {
        if (this.node.nodes.includes(n.id)) Object.assign(entity.nodes[i], { x: round(n.x + dx), y: round(n.y + dy) });
      }), "nodes");
    }
    this.redraw();
  }

  // Moves the selection, its edges and centre catching those of the other shapes.
  moveEntities(p, e) {
    const d = this.drag;
    let dx = p[0] - d.from[0], dy = p[1] - d.from[1];
    if (!d.moved && Math.hypot(dx, dy) * this.view.scale < 3) return;
    d.moved = true;
    if (e.ctrlKey) { if (Math.abs(dx) > Math.abs(dy)) dy = 0; else dx = 0; }
    const b = d.boxes.reduce((a, c) => [Math.min(a[0], c[0]), Math.min(a[1], c[1]), Math.max(a[2], c[2]), Math.max(a[3], c[3])]);
    if (!e.altKey) {
      const points = this.snapPoints, near = 6 / this.view.scale;
      const snapAxis = (axis, delta) => {
        let best = near, out = null;
        for (const own of [(b[axis] + b[axis + 2]) / 2, b[axis], b[axis + 2]])
          for (const q of points) {
            const gap = q[axis] - (own + delta);
            if (Math.abs(gap) < best) { best = Math.abs(gap); out = { delta: delta + gap, at: q[axis] }; }
          }
        return out;
      };
      const sx = snapAxis(0, dx), sy = snapAxis(1, dy), first = Object.values(d.start)[0];
      if (sx) { dx = sx.delta; this.guides.push([0, sx.at]); } else dx = Math.round(first[0] + dx) - first[0];
      if (sy) { dy = sy.delta; this.guides.push([1, sy.at]); } else dy = Math.round(first[1] + dy) - first[1];
    }
    App.change(() => {
      for (const [id, [x, y]] of Object.entries(d.start)) {
        const entity = this.entity(id);
        if (dx) this.put(entity, "x", x + dx);
        if (dy) this.put(entity, "y", y + dy);
      }
    }, "move");
  }

  resize(p, e) {
    const d = this.drag, entity = this.entity(d.entity), s = d.values, { sx, sy } = d.resize;
    const start = { ...d.start, p: s };
    if (d.resize.rotate) {
      const a = Math.atan2(p[1] - s.y, p[0] - s.x) * 180 / Math.PI - 90;
      return App.change(() => this.put(entity, "rot", e.altKey ? a : Math.round(a / (e.ctrlKey ? 15 : 1)) * (e.ctrlKey ? 15 : 1)), "rotate");
    }
    const q = this.snap(p, e), a = rad(s.rot), l = turn([q[0] - s.x, q[1] - s.y], -a), b = d.box;
    const about = e.shiftKey ? [(b[0] + b[2]) / 2, (b[1] + b[3]) / 2] : [sx > 0 ? b[0] : sx < 0 ? b[2] : (b[0] + b[2]) / 2, sy > 0 ? b[1] : sy < 0 ? b[3] : (b[1] + b[3]) / 2];
    const free = ["rect", "ellipse", "slot", "path"].includes(entity.type);
    const grow = (axis, sign) => {
      if (!sign) return null;
      const from = axis ? (sign > 0 ? b[3] : b[1]) : (sign > 0 ? b[2] : b[0]);
      return Math.max(0.02, (l[axis] - about[axis]) / ((from - about[axis]) || 1));
    };
    let kx = grow(0, sx), ky = grow(1, sy);
    if (!free || e.ctrlKey || e.altKey) { const k = Math.max(kx || 0, ky || 0); kx = ky = k; }
    kx = kx || 1; ky = ky || 1;
    const centre = turn([about[0] - about[0] * kx, about[1] - about[1] * ky], a);
    App.change(() => {
      if (entity.type === "path")
        entity.nodes.forEach((n, i) => {
          const o = start.nodes[i];
          Object.assign(n, { x: round(o.x * kx), y: round(o.y * ky), ox: round((o.ox || 0) * kx), oy: round((o.oy || 0) * ky), ix: round((o.ix || 0) * kx), iy: round((o.iy || 0) * ky) });
        });
      else if (free) {
        if (kx !== 1) this.put(entity, "w", s.w * kx);
        if (ky !== 1) this.put(entity, "h", s.h * ky);
      } else
        for (const key of { polygon: ["d"], star: ["d", "d2"], gear: ["m"], text: ["size"] }[entity.type]) this.put(entity, key, s[key] * kx);
      if (!e.shiftKey && Math.hypot(...centre) > 1e-6) { this.put(entity, "x", s.x + centre[0]); this.put(entity, "y", s.y + centre[1]); }
    }, "resize");
  }

  up(e) {
    const d = this.drag;
    this.drag = null;
    this.guides = [];
    App.endGesture();
    if (App.sketchBusy) { App.sketchBusy = false; App.build(); }
    if (d && d.create) this.create(d);
    if (d && d.sweep && Math.hypot(d.to[0] - d.from[0], d.to[1] - d.from[1]) * this.view.scale > 4) {
      const [x0, x1] = [d.from[0], d.to[0]].sort((a, b) => a - b), [y0, y1] = [d.from[1], d.to[1]].sort((a, b) => a - b);
      this.select(this.sketch.entities.filter((e) => { const b = this.bounds(e); return b[0] >= x0 && b[2] <= x1 && b[1] >= y0 && b[3] <= y1; }).map((e) => e.id));
    }
    App.notify("sketch");
    this.redraw();
  }

  doubleClick(e) {
    if (this.tool === "pen") return this.endPen();
    if (this.tool !== "select") return;
    const p = this.page(e), hit = this.hitEntity(p);
    if (!hit) return;
    if (this.node && this.node.entity === hit.id) {
      const segment = this.segmentAt(hit, p);
      return segment && this.addNode(hit, segment, p);
    }
    if (hit.type === "path") { this.select([hit.id]); this.node = { entity: hit.id, nodes: [], segments: [] }; }
    else if (hit.type === "text") App.notify("focus-text");
    App.notify("sketch");
    this.redraw();
  }

  // ---- Creating and changing shapes -----------------------------------------------------------

  // The box a creating drag spans: centre and size.
  span(d) {
    let w = d.to[0] - d.from[0], h = d.to[1] - d.from[1];
    const round_ = ["polygon", "star", "gear"].includes(d.create);
    if (d.square || round_) { const m = Math.max(Math.abs(w), Math.abs(h)); w = Math.sign(w || 1) * m; h = Math.sign(h || 1) * m; }
    return d.centred ? { x: d.from[0], y: d.from[1], w: Math.abs(w) * 2, h: Math.abs(h) * 2 } : { x: d.from[0] + w / 2, y: d.from[1] + h / 2, w: Math.abs(w), h: Math.abs(h) };
  }
  create(d) {
    const s = this.span(d), drawn = s.w > 0.3 || s.h > 0.3, at = drawn ? s : { x: d.from[0], y: d.from[1] };
    const p = Object.fromEntries(ENTITIES[d.create].p.map(([key, , value]) => [key, value]));
    if (drawn) {
      if ("w" in p) { p.w = round(Math.max(0.5, s.w)); p.h = round(Math.max(0.5, s.h)); }
      if ("d2" in p) p.d2 = round(s.w * 0.45);
      if ("d" in p) p.d = round(s.w);
      if ("m" in p) p.n = Math.max(6, Math.min(200, Math.round(s.w / p.m) - 2));
      if ("size" in p && s.h > 1) p.size = round(s.h);
    }
    this.add({ type: d.create, p: { x: round(at.x), y: round(at.y), rot: 0, ...p } });
    this.setToolQuietly("select");
  }
  setToolQuietly(tool) { const keep = this.selected; this.setTool(tool); this.select(keep); }
  add(entity) {
    let id;
    App.change(() => {
      id = App.newId("e");
      this.sketch.entities.push({ id, ...entity });
    });
    this.select([id]);
    if (entity.type === "text") { const e = this.entity(id); e.text = e.text || T("text_sample", "Text"); App.requestText(id); App.notify("focus-text"); }
    return id;
  }

  penDown(p) {
    const path = this.pen && this.entity(this.pen);
    if (!path) {
      this.pen = null;
      let id;
      App.change(() => {
        id = App.newId("e");
        this.sketch.entities.push({ id, type: "path", closed: false, p: { x: 0, y: 0, rot: 0 }, nodes: [{ id: App.newId("n"), x: p[0], y: p[1] }], constraints: [] });
      });
      this.pen = id;
    } else {
      const first = path.nodes[0];
      if (path.nodes.length > 2 && Math.hypot(first.x - p[0], first.y - p[1]) * this.view.scale < 10) {
        App.change(() => { path.closed = true; });
        return this.endPen();
      }
      const last = path.nodes[path.nodes.length - 1];
      if (Math.hypot(last.x - p[0], last.y - p[1]) < 1e-3) return;
      // A side drawn level or upright is meant to stay so.
      App.change(() => {
        path.nodes.push({ id: App.newId("n"), x: p[0], y: p[1] });
        if (last.y === p[1]) path.constraints.push({ type: "h", a: last.id });
        else if (last.x === p[0]) path.constraints.push({ type: "v", a: last.id });
      });
    }
    this.drag = { penNode: true, live: true };
    this.redraw();
  }
  endPen() {
    const id = this.pen, path = id && this.entity(id);
    this.pen = this.drag = null;
    if (path && path.nodes.length < 2) App.change((doc) => { const s = this.sketch; s.entities = s.entities.filter((e) => e.id !== id); });
    this.tool = "select";
    this.canvas.style.cursor = "default";
    this.select(path && path.nodes.length > 1 ? [id] : []);
  }

  removeSelected() {
    if (this.node && this.node.nodes.length) {
      const path = this.entity(this.node.entity), gone = this.node.nodes;
      if (path.nodes.length - gone.length >= 2) {
        App.change(() => {
          path.nodes = path.nodes.filter((n) => !gone.includes(n.id));
          path.constraints = (path.constraints || []).filter((c) => !gone.includes(c.a) && !gone.includes(c.b));
          if (path.nodes.length < 3) path.closed = false;
        });
        this.node.nodes = [];
        App.notify("sketch");
        return;
      }
    }
    if (!this.selected.length) return;
    const gone = this.selected;
    App.change(() => { const s = this.sketch; s.entities = s.entities.filter((e) => !gone.includes(e.id)); });
    this.node = null;
    this.select([]);
  }
  copySelected() { this.clipboard = clone(this.selected.map((id) => this.entity(id)).filter(Boolean)); }
  paste(offset = 5) {
    if (!(this.clipboard || []).length) return;
    const ids = [];
    App.change(() => this.clipboard.forEach((source) => {
      const e = { ...clone(source), id: App.newId("e") };
      for (const key of ["x", "y"]) if (isNumber(e.p[key])) e.p[key] = round(e.p[key] + offset);
      ids.push(e.id);
      this.sketch.entities.push(e);
    }));
    this.select(ids);
  }
  nudge(dx, dy) {
    if (!this.selected.length) return;
    App.change(() => this.selected.forEach((id) => { const e = this.entity(id); if (dx) this.put(e, "x", this.v(e, "x") + dx); if (dy) this.put(e, "y", this.v(e, "y") + dy); }), "nudge");
  }

  // One shape aligns with the origin, several with the last one picked.
  align(how) {
    const last = this.entity(this.selected[this.selected.length - 1]);
    if (!last) return;
    const to = this.selected.length > 1 ? this.bounds(last) : [0, 0, 0, 0];
    App.change(() => this.selected.forEach((id) => {
      const e = this.entity(id), b = this.bounds(e);
      if (e === last && this.selected.length > 1) return;
      const d = { left: [0, to[0] - b[0]], right: [0, to[2] - b[2]], center: [0, (to[0] + to[2] - b[0] - b[2]) / 2], top: [1, to[3] - b[3]], bottom: [1, to[1] - b[1]], middle: [1, (to[1] + to[3] - b[1] - b[3]) / 2] }[how];
      if (Math.abs(d[1]) > 1e-6) this.put(e, d[0] ? "y" : "x", this.v(e, d[0] ? "y" : "x") + d[1]);
    }));
  }

  // Turns shapes into free curves with the same outline.
  toCurves() {
    const ids = this.selected.filter((id) => !["path", "text", "gear"].includes(this.entity(id).type));
    if (!ids.length) return;
    App.change(() => ids.forEach((id) => {
      const e = this.entity(id), nodes = this.nodesOf(e).map((n) => ({ id: App.newId("n"), ...Object.fromEntries(Object.entries(n).map(([k, v]) => [k, round(v)])) }));
      const { x, y, rot } = this.values(e);
      Object.assign(e, { type: "path", closed: true, nodes, constraints: [], p: { x: e.p.x ?? x, y: e.p.y ?? y, rot: e.p.rot ?? rot } });
    }));
    this.node = { entity: ids[0], nodes: [], segments: [] };
    this.select([ids[0]]);
  }

  addNode(e, segment, p) {
    const l = this.toLocal(e, p), i = e.nodes.findIndex((n) => n.id === segment), a = e.nodes[i], b = e.nodes[(i + 1) % e.nodes.length];
    App.change(() => {
      const id = App.newId("n"), node = { id, x: round(l[0]), y: round(l[1]) };
      if (a.ox || a.oy || b.ix || b.iy) { // split the curve where it is nearest to the click
        const P = [[a.x, a.y], [a.x + (a.ox || 0), a.y + (a.oy || 0)], [b.x + (b.ix || 0), b.y + (b.iy || 0)], [b.x, b.y]];
        const mix = (u, v, t) => [u[0] + (v[0] - u[0]) * t, u[1] + (v[1] - u[1]) * t];
        const split = (t) => { const q = [mix(P[0], P[1], t), mix(P[1], P[2], t), mix(P[2], P[3], t)], r = [mix(q[0], q[1], t), mix(q[1], q[2], t)]; return { q, r, s: mix(r[0], r[1], t) }; };
        let best = null;
        for (let t = 0.02; t < 1; t += 0.02) { const c = split(t), gap = Math.hypot(c.s[0] - l[0], c.s[1] - l[1]); if (!best || gap < best.gap) best = { gap, c }; }
        const { q, r, s } = best.c;
        Object.assign(node, { x: round(s[0]), y: round(s[1]), ix: round(r[0][0] - s[0]), iy: round(r[0][1] - s[1]), ox: round(r[1][0] - s[0]), oy: round(r[1][1] - s[1]) });
        Object.assign(a, { ox: round(q[0][0] - a.x), oy: round(q[0][1] - a.y) });
        Object.assign(b, { ix: round(q[2][0] - b.x), iy: round(q[2][1] - b.y) });
      }
      e.nodes.splice(i + 1, 0, node);
      // A length held the whole side; direction still holds for both halves of a straight one.
      e.constraints = (e.constraints || []).filter((c) => !((c.a === segment || c.b === segment) && ["len", "equal", "angle"].includes(c.type)));
      e.constraints.push(...e.constraints.filter((c) => c.a === segment && ["h", "v"].includes(c.type)).map((c) => ({ ...c, a: id })));
      this.node = { entity: e.id, nodes: [id], segments: [] };
    });
    App.notify("sketch");
  }

  // Straight sides become curves and curves straight sides.
  bendSegments(curved) {
    const e = this.entity(this.node.entity);
    App.change(() => this.node.segments.forEach((id) => {
      const i = e.nodes.findIndex((n) => n.id === id), a = e.nodes[i], b = e.nodes[(i + 1) % e.nodes.length], dx = (b.x - a.x) / 3, dy = (b.y - a.y) / 3;
      Object.assign(a, { ox: curved ? round(dx - dy / 2) : 0, oy: curved ? round(dy + dx / 2) : 0 });
      Object.assign(b, { ix: curved ? round(-dx - dy / 2) : 0, iy: curved ? round(-dy + dx / 2) : 0 });
    }));
  }

  segmentLength(e, id) {
    const nodes = this.nodesOf(e), i = nodes.findIndex((n) => n.id === id), a = nodes[i], b = nodes[(i + 1) % nodes.length];
    return Math.hypot(b.x - a.x, b.y - a.y);
  }
  constrain(type) {
    const e = this.entity(this.node.entity), s = this.node.segments, list = e.constraints || (e.constraints = []);
    const targets = type === "fix" ? this.node.nodes : s;
    if (!targets.length) return;
    App.change(() => {
      if (type === "fix") this.node.nodes.forEach((a) => list.push({ type, a }));
      else if (["h", "v"].includes(type)) s.forEach((a) => { e.constraints = e.constraints.filter((c) => !(c.a === a && "hv".includes(c.type))); e.constraints.push({ type, a }); });
      else if (type === "len") s.forEach((a) => { e.constraints = e.constraints.filter((c) => !(c.a === a && c.type === "len")); e.constraints.push({ type, a, v: round(this.segmentLength(e, a)) }); });
      else if (type === "angle") {
        const order = [...s].sort((a, b) => e.nodes.findIndex((n) => n.id === a) - e.nodes.findIndex((n) => n.id === b));
        const dir = (id) => { const i = e.nodes.findIndex((n) => n.id === id), a = e.nodes[i], b = e.nodes[(i + 1) % e.nodes.length]; return Math.atan2(b.y - a.y, b.x - a.x); };
        let turned = Math.abs(dir(order[1]) - dir(order[0])) * 180 / Math.PI % 360;
        if (turned > 180) turned = 360 - turned;
        list.push({ type, a: order[0], b: order[1], v: round(180 - turned, 1) });
      } else s.slice(1).forEach((b) => list.push({ type, a: s[0], b }));
    });
    App.notify("sketch");
  }

  // ---- Drawing --------------------------------------------------------------------------------

  redraw() {
    if (this.pending) return;
    this.pending = true;
    requestAnimationFrame(() => { this.pending = false; if (this.sketch) this.draw(); });
  }

  draw() {
    const { canvas, ctx } = this, scale = window.devicePixelRatio || 1, W = canvas.clientWidth, H = canvas.clientHeight;
    if (!W || !H) return;
    if (canvas.width !== Math.round(W * scale) || canvas.height !== Math.round(H * scale)) { canvas.width = Math.round(W * scale); canvas.height = Math.round(H * scale); }
    const style = getComputedStyle(document.documentElement), css = (n) => style.getPropertyValue(n).trim();
    const accent = css("--main-color-fixed"), ink = css("--fg-color-text"), label = css("--fg-color-label"), back = css("--view-bg");
    ctx.setTransform(scale, 0, 0, scale, 0, 0);
    ctx.fillStyle = back;
    ctx.fillRect(0, 0, W, H);

    const step = this.gridStep(), from = this.page({ clientX: canvas.getBoundingClientRect().left, clientY: canvas.getBoundingClientRect().top });
    const line = (x0, y0, x1, y1) => { ctx.moveTo(Math.round(x0) + 0.5, Math.round(y0) + 0.5); ctx.lineTo(Math.round(x1) + 0.5, Math.round(y1) + 0.5); };
    for (const major of [false, true]) {
      ctx.beginPath();
      for (let i = Math.floor(from[0] / step); ; ++i) { const x = this.screen([i * step, 0])[0]; if (x > W) break; if ((i % 10 === 0) === major) line(x, 0, x, H); }
      for (let i = Math.ceil(from[1] / step); ; --i) { const y = this.screen([0, i * step])[1]; if (y > H) break; if ((i % 10 === 0) === major) line(0, y, W, y); }
      ctx.strokeStyle = ink;
      ctx.lineWidth = 1;
      ctx.globalAlpha = major ? 0.16 : 0.06;
      ctx.stroke();
    }
    const o = this.screen([0, 0]);
    ctx.globalAlpha = 0.8;
    for (const [color, ...l] of [["#d04c47", 0, o[1], W, o[1]], ["#55a04c", o[0], 0, o[0], H]]) { ctx.beginPath(); line(...l); ctx.strokeStyle = color; ctx.stroke(); }

    ctx.globalAlpha = 0.55;
    ctx.strokeStyle = label;
    ctx.setLineDash([5, 4]);
    for (const l of this.reference()) { ctx.beginPath(); l.forEach((p, i) => ctx[i ? "lineTo" : "moveTo"](...this.screen(p))); ctx.stroke(); }
    ctx.setLineDash([]);
    ctx.globalAlpha = 1;

    const all = new Path2D();
    for (const e of this.sketch.entities) if ((e.type !== "path" || e.closed) && e.mode !== "cut") all.addPath(this.trace(e));
    ctx.globalAlpha = 0.16;
    ctx.fillStyle = accent;
    ctx.fill(all, "evenodd");
    ctx.globalAlpha = 1;

    const report = (App.resolved.features[App.sketchId] || {}).entities || {};
    for (const e of this.sketch.entities) {
      const selected = this.selected.includes(e.id), bad = report[e.id] && report[e.id].err;
      ctx.lineWidth = selected ? 2.2 : 1.6;
      ctx.strokeStyle = bad ? css("--alert-color") : selected ? accent : ink;
      ctx.setLineDash(e.mode === "cut" ? [7, 4] : []);
      ctx.stroke(this.trace(e));
    }
    ctx.setLineDash([]);

    const box = (p, filled, size = 4) => { ctx.beginPath(); ctx.rect(p[0] - size, p[1] - size, size * 2, size * 2); ctx.fillStyle = filled ? accent : back; ctx.fill(); ctx.lineWidth = 1.5; ctx.strokeStyle = accent; ctx.stroke(); };
    const dot = (p, size = 4.5) => { ctx.beginPath(); ctx.arc(p[0], p[1], size, 0, 7); ctx.fillStyle = back; ctx.fill(); ctx.lineWidth = 1.5; ctx.strokeStyle = accent; ctx.stroke(); };
    const editing = this.entity((this.node && this.node.entity) || this.pen);
    if (editing) this.drawNodes(editing, accent, box, dot);
    else if (this.tool === "select")
      for (const id of this.selected) {
        const e = this.entity(id);
        if (!e) continue;
        ctx.beginPath();
        this.corners(e).forEach((p, i) => ctx[i ? "lineTo" : "moveTo"](...this.screen(p)));
        ctx.closePath();
        ctx.lineWidth = 1;
        ctx.globalAlpha = 0.6;
        ctx.strokeStyle = accent;
        ctx.stroke();
        ctx.globalAlpha = 1;
        if (this.selected.length === 1) this.handles(e).forEach((h) => h.rotate ? dot(h.at) : box(h.at));
        this.drawSize(e, label, back);
      }

    ctx.strokeStyle = accent;
    ctx.lineWidth = 1;
    for (const [axis, at] of this.guides) { const p = this.screen([at, at]); ctx.beginPath(); if (axis) line(0, p[1], W, p[1]); else line(p[0], 0, p[0], H); ctx.stroke(); }

    const d = this.drag;
    if (d && (d.create || d.sweep)) {
      const s = d.create ? this.span(d) : { x: (d.from[0] + d.to[0]) / 2, y: (d.from[1] + d.to[1]) / 2, w: Math.abs(d.to[0] - d.from[0]), h: Math.abs(d.to[1] - d.from[1]) };
      ctx.setLineDash(d.sweep ? [4, 3] : []);
      ctx.beginPath();
      if (["ellipse", "gear", "polygon", "star"].includes(d.create)) ctx.ellipse(...this.screen([s.x, s.y]), s.w / 2 * this.view.scale, s.h / 2 * this.view.scale, 0, 0, 7);
      else { const p = this.screen([s.x - s.w / 2, s.y + s.h / 2]); ctx.rect(p[0], p[1], s.w * this.view.scale, s.h * this.view.scale); }
      ctx.stroke();
      ctx.setLineDash([]);
      if (d.create) this.tag(this.screen([s.x, s.y - s.h / 2]), App.format(s.w) + " × " + App.format(s.h), label, back, 16);
    }
    if (this.tool === "pen") {
      const c = this.screen(this.cursor);
      if (editing && !d) {
        const last = editing.nodes[editing.nodes.length - 1];
        ctx.beginPath();
        ctx.moveTo(...this.screen([last.x, last.y]));
        ctx.lineTo(...c);
        ctx.setLineDash([4, 3]);
        ctx.stroke();
        ctx.setLineDash([]);
        this.tag(c, App.format(Math.hypot(this.cursor[0] - last.x, this.cursor[1] - last.y)), label, back, -18);
      }
      dot(c, 3);
    }
  }

  drawSize(e, label, back) {
    if (this.drag && this.drag.move) return;
    const b = this.bounds(e), p = this.screen([(b[0] + b[2]) / 2, b[1]]);
    const l = this.localBox(e);
    this.tag(p, App.format(l[2] - l[0]) + " × " + App.format(l[3] - l[1]), label, back, 20);
  }
  tag(p, text, color, back, dy = 0) {
    const ctx = this.ctx;
    ctx.font = "12px system-ui, sans-serif";
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    const w = ctx.measureText(text).width + 8;
    ctx.globalAlpha = 0.85;
    ctx.fillStyle = back;
    ctx.fillRect(p[0] - w / 2, p[1] + dy - 8, w, 16);
    ctx.globalAlpha = 1;
    ctx.fillStyle = color;
    ctx.fillText(text, p[0], p[1] + dy);
  }

  drawNodes(e, accent, box, dot) {
    const { ctx } = this, nodes = this.nodesOf(e), at = (x, y) => this.screen(this.toPage(e, [x, y]));
    const style = getComputedStyle(document.documentElement), label = style.getPropertyValue("--fg-color-label"), back = style.getPropertyValue("--view-bg"), alert = style.getPropertyValue("--alert-color");
    const picked = this.node || { nodes: [nodes[nodes.length - 1].id], segments: [] };
    const report = ((App.resolved.features[App.sketchId] || {}).entities || {})[e.id] || {};
    const middle = (id) => { const i = nodes.findIndex((n) => n.id === id), a = nodes[i], b = nodes[(i + 1) % nodes.length]; return a && b && at((a.x + b.x) / 2, (a.y + b.y) / 2); };
    for (const id of picked.segments) {
      const i = nodes.findIndex((n) => n.id === id);
      if (i < 0) continue;
      const path = new Path2D();
      path.moveTo(...at(nodes[i].x, nodes[i].y));
      this.curveTo(path, nodes[i], nodes[(i + 1) % nodes.length], at);
      ctx.lineWidth = 5;
      ctx.strokeStyle = accent;
      ctx.stroke(path);
    }
    for (const n of nodes) {
      if (picked.nodes.includes(n.id))
        for (const side of ["i", "o"])
          if (n[side + "x"] || n[side + "y"]) {
            const h = at(n.x + n[side + "x"], n.y + n[side + "y"]);
            ctx.beginPath();
            ctx.moveTo(...at(n.x, n.y));
            ctx.lineTo(...h);
            ctx.lineWidth = 1;
            ctx.strokeStyle = accent;
            ctx.stroke();
            dot(h, 3.5);
          }
      box(at(n.x, n.y), picked.nodes.includes(n.id));
    }
    const stacked = {};
    (e.constraints || []).forEach((c, i) => {
      const isNode = c.type === "fix", node = nodes.find((n) => n.id === c.a), bad = (report.bad || []).includes(i);
      for (const id of c.b ? [c.a, c.b] : [c.a]) {
        const p = isNode ? node && at(node.x, node.y) : middle(id);
        if (!p) continue;
        stacked[id + isNode] = (stacked[id + isNode] || 0) + 1;
        const value = report.values && report.values[i], text = { h: "—", v: "|", len: App.format(value ?? c.v), par: "∥", perp: "⊥", equal: "=", fix: "⚓", angle: App.format(value ?? c.v) + "°" }[c.type];
        this.tag([p[0], p[1]], text, bad ? alert : label, back, (isNode ? 16 : 14) * stacked[id + isNode]);
      }
    });
  }
}

// ---- SVG -------------------------------------------------------------------------------------

// The outlines of an SVG drawing as paths of the sketch, in mm, centred on the origin.
function pathsFromSvg(text) {
  const doc = new DOMParser().parseFromString(text, "image/svg+xml"), svg = doc.documentElement;
  if (svg.nodeName.toLowerCase() !== "svg") return [];
  // Only laid out, never shown: a transform is known once the element is in a page. Scripts and
  // links of the file are dropped with everything else that is not a shape or a group.
  const holder = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  holder.style.cssText = "position:absolute;left:-9999px;width:1000px;height:1000px;visibility:hidden";
  const SHAPES = ["path", "rect", "circle", "ellipse", "line", "polyline", "polygon"];
  const KEEP = ["d", "x", "y", "width", "height", "rx", "ry", "cx", "cy", "r", "x1", "y1", "x2", "y2", "points", "transform"];
  const copy = (from, to) => {
    for (const child of from.children) {
      const name = child.nodeName.toLowerCase();
      if (!SHAPES.includes(name) && !["g", "svg", "a"].includes(name)) continue;
      const twin = document.createElementNS("http://www.w3.org/2000/svg", SHAPES.includes(name) ? name : "g");
      for (const a of KEEP) if (child.hasAttribute(a)) twin.setAttribute(a, child.getAttribute(a));
      to.appendChild(twin);
      copy(child, twin);
    }
  };
  copy(svg, holder);
  document.body.appendChild(holder);
  const box = (svg.getAttribute("viewBox") || "").split(/[\s,]+/).map(Number), width = svg.getAttribute("width") || "";
  const size = parseFloat(width), unit = { mm: 1, cm: 10, in: 25.4, pt: 25.4 / 72, pc: 25.4 / 6 }[(width.match(/[a-z%]+$/i) || [""])[0]] || 25.4 / 96;
  const scale = box.length === 4 && box[2] > 0 && size > 0 && !width.endsWith("%") ? size * unit / box[2] : unit;
  const out = [];
  for (const shape of holder.querySelectorAll(SHAPES.join(","))) {
    const m = shape.getCTM() || { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0 };
    const at = (x, y) => [(m.a * x + m.c * y + m.e) * scale, -(m.b * x + m.d * y + m.f) * scale];
    for (const p of curvesOf(svgPathData(shape))) {
      const nodes = p.points.map(([x, y]) => { const q = at(x, y); return { x: q[0], y: q[1] }; });
      p.curves.forEach((c, i) => {
        if (!c) return;
        const a = nodes[i], b = nodes[(i + 1) % nodes.length], h1 = at(c[0], c[1]), h2 = at(c[2], c[3]);
        Object.assign(a, { ox: h1[0] - a.x, oy: h1[1] - a.y });
        Object.assign(b, { ix: h2[0] - b.x, iy: h2[1] - b.y });
      });
      if (nodes.length > 1) out.push({ closed: p.closed, nodes });
    }
  }
  holder.remove();
  const all = out.flatMap((p) => p.nodes);
  if (!all.length) return [];
  const mid = (k) => (Math.min(...all.map((n) => n[k])) + Math.max(...all.map((n) => n[k]))) / 2, cx = mid("x"), cy = mid("y");
  all.forEach((n) => { n.x -= cx; n.y -= cy; for (const k in n) n[k] = round(n[k]); });
  return out;
}

function svgPathData(s) {
  const v = (n) => parseFloat(s.getAttribute(n)) || 0;
  switch (s.nodeName.toLowerCase()) {
  case "path": return s.getAttribute("d") || "";
  case "rect": {
    const x = v("x"), y = v("y"), w = v("width"), h = v("height"), rx = Math.min(w / 2, v("rx") || v("ry")), ry = Math.min(h / 2, v("ry") || v("rx"));
    return rx && ry ? `M${x + rx} ${y}H${x + w - rx}A${rx} ${ry} 0 0 1 ${x + w} ${y + ry}V${y + h - ry}A${rx} ${ry} 0 0 1 ${x + w - rx} ${y + h}H${x + rx}A${rx} ${ry} 0 0 1 ${x} ${y + h - ry}V${y + ry}A${rx} ${ry} 0 0 1 ${x + rx} ${y}Z`
                    : `M${x} ${y}H${x + w}V${y + h}H${x}Z`;
  }
  case "circle": case "ellipse": {
    const rx = v("rx") || v("r"), ry = v("ry") || v("r"), x = v("cx"), y = v("cy");
    return rx && ry ? `M${x + rx} ${y}A${rx} ${ry} 0 0 1 ${x - rx} ${y}A${rx} ${ry} 0 0 1 ${x + rx} ${y}Z` : "";
  }
  case "line": return `M${v("x1")} ${v("y1")}L${v("x2")} ${v("y2")}`;
  default: return "M" + (s.getAttribute("points") || "").trim() + (s.nodeName.toLowerCase() === "polygon" ? "Z" : "");
  }
}

// Path data as points joined by lines (null) or cubic curves ([x1, y1, x2, y2]).
function curvesOf(d) {
  const tokens = d.match(/[a-zA-Z]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?/g) || [], out = [];
  let i = 0, cmd = "", x = 0, y = 0, sx = 0, sy = 0, hx = 0, hy = 0, last = "", path = null;
  const n = () => parseFloat(tokens[i++]) || 0;
  // Arc flags may be written without separators ("a1 1 0 011 1").
  const flagToken = () => { const t = tokens[i] || "0"; if (t.length > 1 && /^[01]/.test(t)) { tokens[i] = t.slice(1); return +t[0]; } ++i; return +t; };
  const finish = () => {
    if (path && path.points.length > 1) {
      const a = path.points[0], b = path.points[path.points.length - 1];
      if (Math.hypot(a[0] - b[0], a[1] - b[1]) < 1e-6 && path.points.length > 2) { path.points.pop(); path.closed = true; }
      out.push(path);
    }
    path = null;
  };
  const to = (nx, ny, curve = null) => {
    if (!path) path = { points: [[x, y]], curves: [], closed: false };
    if (curve || Math.hypot(nx - x, ny - y) > 1e-9) { path.curves.push(curve); path.points.push([nx, ny]); }
    x = nx; y = ny;
  };
  while (i < tokens.length) {
    if (/[a-zA-Z]/.test(tokens[i])) cmd = tokens[i++];
    else if (cmd === "M") cmd = "L";
    else if (cmd === "m") cmd = "l";
    else if (!cmd || /z/i.test(cmd)) break;
    const rel = cmd === cmd.toLowerCase(), C = cmd.toUpperCase(), bx = rel ? x : 0, by = rel ? y : 0;
    if (C === "M") { finish(); x = sx = bx + n(); y = sy = by + n(); }
    else if (C === "L") to(bx + n(), by + n());
    else if (C === "H") to(bx + n(), y);
    else if (C === "V") to(x, by + n());
    else if (C === "C" || C === "S") {
      const c1 = C === "C" ? [bx + n(), by + n()] : /[CS]/.test(last) ? [2 * x - hx, 2 * y - hy] : [x, y];
      hx = bx + n(); hy = by + n();
      to(bx + n(), by + n(), [...c1, hx, hy]);
    } else if (C === "Q" || C === "T") {
      const q = C === "Q" ? [bx + n(), by + n()] : /[QT]/.test(last) ? [2 * x - hx, 2 * y - hy] : [x, y], e = [bx + n(), by + n()];
      [hx, hy] = q;
      to(...e, [x + (q[0] - x) * 2 / 3, y + (q[1] - y) * 2 / 3, e[0] + (q[0] - e[0]) * 2 / 3, e[1] + (q[1] - e[1]) * 2 / 3]);
    } else if (C === "A") {
      const rx = n(), ry = n(), turned = n(), large = flagToken(), sweep = flagToken(), ex = bx + n(), ey = by + n();
      for (const c of arcCurves(x, y, rx, ry, turned, large, sweep, ex, ey)) to(c[4], c[5], c.slice(0, 4));
    } else if (C === "Z") { if (path) { to(sx, sy); path.closed = true; finish(); } x = sx; y = sy; }
    else break;
    last = C;
  }
  finish();
  return out;
}

function arcCurves(x1, y1, rx, ry, turned, large, sweep, x2, y2) {
  rx = Math.abs(rx); ry = Math.abs(ry);
  if (!rx || !ry) return [[x1, y1, x2, y2, x2, y2]];
  const a = rad(turned), [px, py] = turn([(x1 - x2) / 2, (y1 - y2) / 2], -a), over = px * px / (rx * rx) + py * py / (ry * ry);
  if (over > 1) { rx *= Math.sqrt(over); ry *= Math.sqrt(over); }
  const k = Math.sqrt(Math.max(0, (rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px) / (rx * rx * py * py + ry * ry * px * px || 1))) * (large === sweep ? -1 : 1);
  const c = [k * rx * py / ry, -k * ry * px / rx], [ox, oy] = turn(c, a), cx = ox + (x1 + x2) / 2, cy = oy + (y1 + y2) / 2;
  const t1 = Math.atan2((py - c[1]) / ry, (px - c[0]) / rx);
  let dt = Math.atan2((-py - c[1]) / ry, (-px - c[0]) / rx) - t1;
  if (sweep && dt < 0) dt += 2 * Math.PI;
  if (!sweep && dt > 0) dt -= 2 * Math.PI;
  const parts = Math.max(1, Math.ceil(Math.abs(dt) / (Math.PI / 2) - 1e-6)), s = dt / parts, h = 4 / 3 * Math.tan(s / 4), out = [];
  const at = (ux, uy) => { const p = turn([ux * rx, uy * ry], a); return [p[0] + cx, p[1] + cy]; };
  for (let i = 0; i < parts; ++i) {
    const t = t1 + i * s, u = t + s;
    out.push([...at(Math.cos(t) - h * Math.sin(t), Math.sin(t) + h * Math.cos(t)), ...at(Math.cos(u) + h * Math.sin(u), Math.sin(u) - h * Math.cos(u)), ...at(Math.cos(u), Math.sin(u))]);
  }
  return out;
}

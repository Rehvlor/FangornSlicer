// What the toolbar does and how the viewport answers the mouse: drawing primitives, picking faces
// and edges, and the handles of the selected feature.
"use strict";

// ---- Starting a tool -------------------------------------------------------------------------

const Tools = {
  draw: null,   // the primitive being drawn: {stage, from, to, z, height}
  handle: null, // the handle being dragged

  start(type) {
    Tools.cancel();
    App.closeSketch();
    const spec = FEATURES[type] || {}, selected = App.feature(App.selected), picks = App.picks;
    if (spec.place) return Tools.arm({ type, pick: "draw", hint: ["sphere", "torus"].includes(type) ? T("hint_draw_round", "Press on the bed or on a flat top and drag the size. A single click uses the usual size.") : T("hint_draw", "Press on the bed or on a flat top, drag the base, release, then click the height. A single click uses the usual size.") });

    switch (type) {
    case "sketch": {
      const face = picks.length === 1 && picks[0].kind === "face" && Tools.face(picks[0]);
      if (face && face.frame) return Tools.newSketch({ body: picks[0].body, face: face.ref });
      return Tools.arm({ type, pick: "plane", hint: T("hint_plane", "Click a flat face, or choose a plane:") });
    }
    case "extrude": case "revolve": {
      const sketch = selected && selected.type === "sketch" ? selected : Tools.freeSketches().pop();
      if (!sketch) return Tools.needSketch(1);
      return Tools.fromSketch(type, sketch);
    }
    case "sweep": case "loft": {
      const free = Tools.freeSketches();
      if (free.length < 2) return Tools.needSketch(2);
      if (type === "loft") return Tools.add(type, { sketches: free.slice(-2).map((s) => s.id), ruled: false, op: "new" });
      const open = [...free].reverse().find((s) => s.entities.some((e) => e.type === "path" && !e.closed)) || free[free.length - 1];
      return Tools.add(type, { sketch: free.filter((s) => s !== open).pop().id, path: open.id, op: "new" });
    }
    case "fillet": case "chamfer": {
      const edges = Tools.edgesOf(picks);
      if (edges.length) return Tools.dress(type, edges);
      return Tools.arm({ type, pick: "edge", hint: T("hint_edges", "Click the edges, or a face for all of its edges"), done: (p) => Tools.dress(type, Tools.edgesOf(p)) });
    }
    case "shell": {
      const faces = picks.filter((p) => p.kind === "face");
      if (faces.length) return Tools.dress(type, faces);
      return Tools.arm({ type, pick: "face", hint: T("hint_shell", "Click the faces to open"), done: (p) => Tools.dress(type, p) });
    }
    case "hole":
      return Tools.arm({ type, pick: "face", single: true, flat: true, shaped: true, hint: T("hint_hole_shape", "Click the flat face for the hole, then draw its shape"), done: ([p]) => Tools.holeSketch(p) });
    case "pull": {
      const face = picks.length === 1 && picks[0].kind === "face" && Tools.face(picks[0]);
      if (face && face.frame) return Tools.pull(picks[0]);
      return Tools.arm({ type, pick: "face", single: true, flat: true, hint: T("hint_pull", "Click the flat face or wall to move"), done: ([p]) => Tools.pull(p) });
    }
    case "tap": {
      const face = picks.length === 1 && picks[0].kind === "face" && Tools.face(picks[0]);
      if (face && !face.frame) return Tools.tap(picks[0]);
      return Tools.arm({ type, pick: "face", single: true, hint: T("hint_tap", "Click a wall of the hole to thread"), done: ([p]) => Tools.tap(p) });
    }
    case "combine":
      return Tools.arm({ type, pick: "body", min: 2, hint: T("hint_combine", "Click the body to keep, then the ones to combine with it"), done: (p) =>
        Tools.add("combine", { target: p[0].body, tools: p.slice(1).map((x) => x.body), op: "add", keep: false, unify: true }) });
    }

    // The rest works on a body, or for the repeating tools on a feature that cut or joined one.
    const repeats = ["lpattern", "cpattern", "mirror"].includes(type);
    const make = (body) => {
      // A clone is a copy that moves, beside the original.
      if (type === "clone") {
        const b = App.built.bodies.find((x) => x.id === body), width = b ? b.max[0] - b.min[0] : 0;
        return Tools.add("move", { target: body, copy: true, name: App.uniqueName(T("n_clone", "Clone")), p: { x: round(width + 5, 1) } });
      }
      const extra = repeats ? { source: body } : { target: body };
      if (type === "cpattern") extra.axis = "z";
      if (type === "mirror") extra.plane = "YZ";
      if (type === "move") extra.copy = false;
      Tools.add(type, extra);
    };
    if (repeats && selected && (FEATURES[selected.type].solid || selected.type === "hole") && !makesBody(selected)) return make(selected.id);
    const body = (picks[0] && picks[0].body) || App.bodyOf(selected) || (App.built.bodies.length === 1 && App.built.bodies[0].id);
    if (body && App.built.bodies.some((b) => b.id === body)) return make(body);
    if (!App.built.bodies.length) return App.toast(T("msg_need_body", "Create a solid first"));
    Tools.arm({ type, pick: "body", single: true, hint: T("hint_body", "Click a body"), done: ([p]) => make(p.body) });
  },

  arm(armed) {
    App.armed = armed;
    App.picks = [];
    if (armed.pick === "draw") Tools.draw = { stage: 0 };
    App.notify("armed");
  },
  cancel() {
    const rollback = App.rollback;
    App.armed = App.rollback = null;
    Tools.draw = null;
    App.view.overlay = [];
    if (rollback) App.build();
    App.notify("armed");
  },
  confirm() {
    const armed = App.armed;
    if (!armed) return;
    if (armed.pick === "draw") return Tools.createDrawn(true);
    if (!armed.done || App.picks.length < (armed.min || 1)) return App.toast(armed.hint);
    const picks = App.picks;
    App.picks = [];
    Tools.cancel();
    armed.done(picks);
  },

  add(type, extra) {
    const f = App.makeFeature(type, extra);
    App.picks = [];
    App.selected = f.id;
    App.change((doc) => doc.features.push(f));
    return f;
  },

  // A hole drawn as a sketch on the face, cut through the body when the sketch is done.
  holeSketch(pick) {
    Tools.newSketch({ body: pick.body, face: pick.ref });
    App.holeSketch = App.sketchId;
    App.editor.setTool("ellipse");
  },
  makeHole() {
    const s = App.sketch();
    if (!s.entities.length) return App.toast(T("msg_hole_empty", "Draw the shape of the hole first"));
    App.holeSketch = null;
    App.closeSketch();
    Tools.add("extrude", { name: App.uniqueName(FEATURES.hole.label), sketch: s.id, op: "cut", target: s.plane.body, dir: "down", through: true });
  },
  // The round hole with the head of a screw, placed where the face is clicked.
  roundHole() {
    Tools.cancel();
    Tools.arm({ type: "hole", pick: "face", single: true, flat: true, hint: T("hint_hole", "Click where the hole goes, on a flat face"), done: ([p]) => {
      const body = Position.box(p.body), [x, y, z] = AXES.map((_, i) => Math.round(p.point[i] - (body.min[i] + body.max[i]) / 2));
      Tools.add("hole", { target: p.body, face: p.ref, style: "simple", through: true, from: { ref: p.body, x: "c", y: "c", z: "c" }, p: { x, y, z } });
    } });
  },

  // In a round hole the measures start from its diameter, as the nominal one of the screw that goes in it.
  // In any other the thread starts at its walls.
  tap(pick) {
    const radius = Tools.face(pick).radius;
    Tools.add("tap", { target: pick.body, face: pick.ref, start: radius ? "screw" : "wall", p: { ...threadMeasures(radius ? round(2 * radius, 1) : 8), c: 0.2 } });
  },

  pull(pick) {
    Tools.add("pull", { target: pick.body, face: pick.ref });
    App.toast(T("msg_pull", "Drag the arrow on the face, or type the distance"));
  },

  face(pick) {
    const body = App.built.bodies.find((b) => b.id === pick.body);
    return body && body.faces.find((f) => f.ref === pick.ref);
  },
  // A picked face stands for the edges around it.
  edgesOf(picks) {
    const out = [];
    const add = (e) => { if (!out.some((o) => o.body === e.body && o.ref === e.ref)) out.push(e); };
    for (const p of picks) {
      if (p.kind === "edge") add(p);
      const body = p.kind === "face" && App.built.bodies.find((b) => b.id === p.body);
      if (body) body.edges.filter((e) => !e.smooth && e.ref.replace(/#\d+$/, "").split("|").includes(p.ref.replace(/#\d+$/, ""))).forEach((e) => add({ kind: "edge", body: p.body, ref: e.ref }));
    }
    return out;
  },
  dress(type, picks) {
    const body = picks[0].body, own = picks.filter((p) => p.body === body).map((p) => p.ref);
    if (own.length < picks.length) App.toast(T("msg_one_body", "One feature works on one body: the picks on the others were left out"));
    Tools.add(type, { target: body, [FEATURES[type].refs]: own });
  },
  // Picks the faces or edges of an existing feature again, on the body as it was before it.
  repick(feature) {
    App.closeSketch();
    App.rollback = feature.id;
    const refs = FEATURES[feature.type].refs;
    const pick = refs === "edges" ? "edge" : "face";
    const any = feature.type === "tap";
    Tools.arm({ type: feature.type, pick, single: refs === "face", flat: refs === "face" && !any, min: feature.type === "shell" ? 0 : 1, hint: pick === "edge" ? T("hint_edges", "Click the edges, or a face for all of its edges") : T("hint_faces", "Click the faces"), done: (picks) => {
      const chosen = pick === "edge" ? Tools.edgesOf(picks) : picks;
      App.selected = feature.id;
      App.change(() => {
        const f = App.feature(feature.id);
        if (chosen.length) f.target = chosen[0].body;
        if (refs === "face") f.face = chosen[0].ref;
        else { f[refs] = chosen.filter((p) => p.body === f.target).map((p) => p.ref); delete f.all; }
      });
    } });
    App.picks = (feature[refs] || []).map((ref) => ({ kind: pick, body: feature.target, ref }));
    App.build();
    App.notify("armed");
  },

  // ---- Sketches -------------------------------------------------------------------------------

  freeSketches() {
    const all = App.doc.features.filter((f) => f.type === "sketch" && f.entities.length), free = all.filter((s) => !App.users(s.id).length);
    return free.length ? free : all;
  },
  needSketch(n) {
    App.toast(n > 1 ? T("msg_need_sketches", "This needs two sketches. Draw them first.") : T("msg_need_sketch", "Draw a sketch first, then use this tool"));
    if (n === 1) Tools.start("sketch");
  },
  newSketch(plane) {
    const f = App.makeFeature("sketch", { plane, entities: [] });
    App.armed = null;
    App.picks = [];
    App.selected = f.id;
    App.change((doc) => doc.features.push(f));
    App.editSketch(f.id);
  },
  // A sketch on a face grows from its body, or is cut into it.
  fromSketch(type, sketch) {
    const body = sketch.plane && sketch.plane.body, revolve = type === "revolve";
    const extra = { sketch: sketch.id, op: body && !revolve ? "add" : "new" };
    if (body) extra.target = body;
    if (revolve) extra.axis = "y"; else { extra.dir = "up"; extra.through = false; }
    return Tools.add(type, extra);
  },

  // ---- Drawing primitives ---------------------------------------------------------------------

  // Where the cursor meets the level the primitive stands on.
  onLevel(x, y, z) {
    const r = App.view.ray(x, y), t = (z - r.origin[2]) / r.dir[2];
    return t > 0 && t < 1e5 ? V3.add(r.origin, V3.mul(r.dir, t)) : null;
  },
  snap: (v, e) => e.altKey ? round(v, 2) : Math.round(v),

  drawDown(x, y, e) {
    const d = Tools.draw;
    if (d.stage === 1) return Tools.createDrawn(); // the click that sets the height
    const hit = App.view.pick(x, y, "face"), face = hit && Tools.face(hit);
    d.z = face && face.frame && face.frame.n[2] > 0.999 ? round(face.center[2]) : 0;
    const p = Tools.onLevel(x, y, d.z);
    if (!p) return;
    d.from = d.to = [Tools.snap(p[0], e), Tools.snap(p[1], e)];
    d.pressed = true;
  },
  drawMove(x, y, e) {
    const d = Tools.draw;
    if (d.pressed) {
      const p = Tools.onLevel(x, y, d.z);
      if (p) d.to = [Tools.snap(p[0], e), Tools.snap(p[1], e)];
      d.square = e.ctrlKey;
    } else if (d.stage === 1) {
      const s = Tools.drawnParameters(), at = [s.x, s.y, d.z];
      d.height = Math.max(0.2, Tools.snap(Tools.along(x, y, at, [0, 0, 1]), e));
    } else return;
    Tools.previewDrawn();
  },
  drawUp() {
    const d = Tools.draw;
    if (!d.pressed) return;
    d.pressed = false;
    const size = Math.hypot(d.to[0] - d.from[0], d.to[1] - d.from[1]);
    if (size < 1) return Tools.createDrawn(true);
    if (["sphere", "torus"].includes(App.armed.type)) return Tools.createDrawn();
    d.stage = 1;
    d.height = 1;
    Tools.previewDrawn();
    App.notify("status");
  },
  drawnParameters(usual = false) {
    const type = App.armed.type, d = Tools.draw, defaults = Object.fromEntries(FEATURES[type].p.map(([k, , v]) => [k, v]));
    const at = d.from || [0, 0], z = d.z || 0;
    if (usual) return { ...defaults, x: at[0], y: at[1], z };
    let dx = d.to[0] - at[0], dy = d.to[1] - at[1];
    const height = "h" in defaults ? { h: d.height || 1 } : {};
    if (["box", "wedge"].includes(type)) {
      if (d.square) { const m = Math.max(Math.abs(dx), Math.abs(dy)); dx = Math.sign(dx || 1) * m; dy = Math.sign(dy || 1) * m; }
      return { ...defaults, ...height, l: Math.max(1, Math.abs(dx)), w: Math.max(1, Math.abs(dy)), x: at[0] + dx / 2, y: at[1] + dy / 2, z };
    }
    const diameter = Math.max(1, Math.round(2 * Math.hypot(dx, dy)));
    const own = { cone: { d1: diameter }, tube: { d: diameter, di: round(diameter * 0.7, 1) }, torus: { d: diameter, t: round(diameter / 4, 1) },
      thread: { ...threadMeasures(diameter), hd: round(diameter * 1.6, 1), hh: round(diameter * 0.65, 1) } }[type] || { d: diameter };
    return { ...defaults, ...height, ...own, x: at[0], y: at[1], z };
  },
  previewDrawn() {
    const s = Tools.drawnParameters(), h = s.h && Tools.draw.stage === 1 ? s.h : 0, rings = [], color = [0, 0.59, 0.53, 1];
    const square = s.l !== undefined, n = square ? 4 : s.n || 48, r = (s.d || s.d1) / 2;
    const corner = (i, z) => square ? [s.x + [-1, 1, 1, -1][i % 4] * s.l / 2, s.y + [-1, -1, 1, 1][i % 4] * s.w / 2, z]
      : [s.x + r * Math.cos(Math.PI / 2 + 2 * Math.PI * i / n), s.y + r * Math.sin(Math.PI / 2 + 2 * Math.PI * i / n), z];
    for (const z of h ? [s.z, s.z + h] : [s.z]) rings.push(Array.from({ length: n + 1 }, (_, i) => corner(i, z)).flat());
    if (h) for (let i = 0; i < n; i += square || s.n ? 1 : 12) rings.push([...corner(i, s.z), ...corner(i, s.z + h)]);
    App.view.overlay = rings.map((points) => ({ points, color }));
    App.view.redraw();
    const text = square ? App.format(s.l) + " × " + App.format(s.w) : "⌀ " + App.format(s.d || s.d1);
    App.status(text + (h ? " × " + App.format(h) : "") + " mm");
  },
  createDrawn(usual = false) {
    const type = App.armed.type, p = Tools.drawnParameters(usual);
    Tools.cancel();
    Tools.add(type, { op: "new", p });
  },

  // ---- Handles of the selected feature --------------------------------------------------------

  // Distance along an axis of the point nearest to the cursor.
  along(x, y, origin, axis) {
    const r = App.view.ray(x, y), w = V3.sub(origin, r.origin), b = V3.dot(axis, r.dir), k = 1 - b * b;
    return k < 1e-6 ? 0 : (b * V3.dot(r.dir, w) - V3.dot(axis, w)) / k;
  },

  handles() {
    const f = App.feature(App.selected);
    if (!f || App.armed || App.sketchId || f.enabled === false) return [];
    const v = (k) => App.value(f, k), out = [], COLORS = [[0.85, 0.3, 0.28], [0.35, 0.65, 0.3], [0.27, 0.48, 0.85]];
    const arrows = (origin, axes) => axes.forEach(([key, dir, i]) => out.push({ key, origin, dir, arrow: true, color: COLORS[i], factor: Position.sign(f, key) }));
    const placed = f.from && Position.placed(f), world = AXES.map((key, i) => [key, [0, 1, 2].map((k) => k === i ? 1 : 0), i]).filter(([key]) => Position.axes(f).includes(key));
    if (FEATURES[f.type].place) {
      const o = placed ? placed.at : [v("x"), v("y"), v("z")], turnAll = (p) => {
        let [x, y, z] = p;
        for (const [a, i] of [[v("rx"), 0], [v("ry"), 1], [v("rz"), 2]]) {
          const c = Math.cos(a * Math.PI / 180), s = Math.sin(a * Math.PI / 180);
          [x, y, z] = i === 0 ? [x, y * c - z * s, y * s + z * c] : i === 1 ? [x * c + z * s, y, z * c - x * s] : [x * c - y * s, x * s + y * c, z];
        }
        return [x, y, z];
      };
      arrows(o, world);
      const grip = (key, p, dir, factor) => out.push({ key, origin: V3.add(o, turnAll(p)), dir: turnAll(dir), factor, color: [0, 0.59, 0.53] });
      const h = v("h");
      if ("h" in f.p) grip("h", [f.type === "wedge" ? -v("l") / 2 : 0, 0, h], [0, 0, 1], 1);
      if ("l" in f.p) grip("l", [v("l") / 2, 0, f.type === "wedge" ? 0 : h / 2], [1, 0, 0], 2);
      if ("w" in f.p) grip("w", [0, -v("w") / 2, h / 2], [0, -1, 0], 2);
      if (f.type === "torus") { grip("d", [v("d") / 2, 0, v("t") / 2], [1, 0, 0], 2); grip("t", [0, -v("d") / 2, v("t")], [0, 0, 1], 1); }
      else if ("d" in f.p) grip("d", [v("d") / 2, 0, f.type === "sphere" ? v("d") / 2 : h / 2], [1, 0, 0], 2);
      if ("d1" in f.p) { grip("d1", [v("d1") / 2, 0, 0], [1, 0, 0], 2); grip("d2", [v("d2") / 2, 0, h], [1, 0, 0], 2); }
      if ("di" in f.p) grip("di", [0, -v("di") / 2, h], [0, -1, 0], 2);
    } else if (f.type === "pull") {
      const now = (App.built.pulled || {})[f.id];
      if (now) out.push({ key: "d", origin: V3.add(now.at, V3.mul(now.way, v("d") - now.distance)), dir: now.way, arrow: true, factor: 1, color: [0, 0.59, 0.53] });
    } else if (f.type === "move") {
      const body = App.built.bodies.find((b) => b.id === App.bodyOf(f));
      if (body) arrows(V3.mul(V3.add(body.min, body.max), 0.5), world);
    } else if (f.type === "hole" && f.from) {
      if (placed) arrows(placed.at, world);
    } else if (f.type === "hole") {
      const face = Tools.face({ body: f.target, ref: f.face });
      if (face && face.frame) arrows(V3.add(face.frame.o, V3.add(V3.mul(face.frame.x, v("x")), V3.mul(face.frame.y, v("y")))), [["x", face.frame.x, 0], ["y", face.frame.y, 1]]);
    } else if (placed) {
      arrows(V3.mul(V3.add(placed.min, placed.max), 0.5), world);
    } else if (f.type === "extrude" && !f.through) {
      const s = App.built.sketches[f.sketch];
      if (s) {
        const dir = f.dir === "down" ? V3.mul(s.frame.n, -1) : s.frame.n;
        const pts = s.curves.length ? decode(s.curves[0], Float32Array) : [...s.frame.o];
        let c = [0, 0, 0];
        for (let i = 0; i < pts.length; i += 3) c = V3.add(c, [pts[i], pts[i + 1], pts[i + 2]]);
        c = V3.mul(c, 3 / pts.length);
        out.push({ key: "h", origin: V3.add(c, V3.mul(dir, v("h") / (f.dir === "both" ? 2 : 1))), dir, arrow: true, factor: f.dir === "both" ? 2 : 1, color: [0, 0.59, 0.53] });
      }
    }
    return out;
  },
  drawHandles() {
    const view = App.view;
    view.overlay = [];
    for (const h of Tools.handles()) {
      const px = view.pixel(h.origin), color = [...h.color, 1];
      if (h.arrow) {
        const tip = V3.add(h.origin, V3.mul(h.dir, 62 * px)), side = V3.norm(V3.cross(h.dir, view.axes().back));
        view.overlay.push({ points: [...h.origin, ...tip], color, width: 3 });
        for (const s of [1, -1]) view.overlay.push({ points: [...V3.add(V3.add(tip, V3.mul(h.dir, -11 * px)), V3.mul(side, 6 * s * px)), ...tip], color, width: 3 });
      } else {
        const r = V3.mul(view.axes().right, 4 * px);
        view.overlay.push({ points: [...V3.sub(h.origin, V3.mul(r, 1.4)), ...V3.add(h.origin, V3.mul(r, 1.4))], color: [1, 1, 1, 1], width: 12 }, { points: [...V3.sub(h.origin, r), ...V3.add(h.origin, r)], color, width: 8 });
      }
    }
    view.redraw();
  },
  handleAt(x, y) {
    let best = 11, found = null;
    for (const h of Tools.handles()) {
      const a = App.view.project(h.origin), b = h.arrow ? App.view.project(V3.add(h.origin, V3.mul(h.dir, 62 * App.view.pixel(h.origin)))) : a;
      const dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy;
      // The root of an arrow is shared by all three, so it picks none.
      const t = l < 1 ? 1 : Math.max(0.25, Math.min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / l));
      const d = Math.hypot(a[0] + t * dx - x, a[1] + t * dy - y);
      if (d < best) { best = d; found = h; }
    }
    return found;
  },
  grab(h, x, y) {
    const f = App.feature(App.selected);
    if (typeof f.p[h.key] === "string")
      return App.toast(T("msg_formula_driven", "\"%s\" is driven by a formula. Change the variable, or type a number here.", paramLabel(f, h.key)));
    Tools.handle = { ...h, feature: f.id, start: Tools.along(x, y, h.origin, h.dir), value: App.value(f, h.key) };
  },
  dragHandle(x, y, e) {
    const h = Tools.handle, f = App.feature(h.feature);
    let v = Tools.snap(h.value + (Tools.along(x, y, h.origin, h.dir) - h.start) * h.factor, e);
    if (!h.arrow || h.key === "h") v = Math.max(h.key === "d2" ? 0 : 0.2, v);
    if (v === f.p[h.key]) return;
    App.change(() => { f.p[h.key] = v; }, "handle");
    App.status(paramLabel(f, h.key) + ": " + App.format(v) + " mm");
  },
};

// ---- Viewport mouse --------------------------------------------------------------------------

function bindViewport(canvas, view) {
  let press = null;
  const at = (e) => { const r = canvas.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
  const wanted = () => !App.armed ? "any" : ["face", "plane", "body", "object"].includes(App.armed.pick) ? "face" : "any";

  canvas.addEventListener("contextmenu", (e) => e.preventDefault());
  canvas.addEventListener("wheel", (e) => { e.preventDefault(); view.zoom(Math.exp(e.deltaY * 0.0012), ...at(e)); Tools.refreshOverlay(); }, { passive: false });
  canvas.addEventListener("pointerdown", (e) => {
    canvas.focus();
    try { canvas.setPointerCapture(e.pointerId); } catch (_) { /* a synthetic pointer */ }
    const [x, y] = at(e);
    press = { x, y, button: e.button, moved: false };
    if (e.button !== 0) return;
    if (App.armed && App.armed.pick === "draw") { press.drawing = true; return Tools.drawDown(x, y, e); }
    const h = Tools.handleAt(x, y);
    if (h) { press.handle = true; Tools.grab(h, x, y); }
  });
  canvas.addEventListener("pointermove", (e) => {
    const [x, y] = at(e);
    if (App.armed && App.armed.pick === "draw" && (!press || press.drawing)) return Tools.drawMove(x, y, e);
    if (!press) {
      const h = Tools.handleAt(x, y);
      canvas.style.cursor = h ? "grab" : App.armed ? "crosshair" : "default";
      let hover = h ? null : view.pick(x, y, wanted());
      if (hover && App.armed && App.armed.pick === "body") hover.kind = "body";
      if (hover && App.armed && App.armed.pick === "object") hover = Position.objectAt(hover);
      if (JSON.stringify([hover && hover.ref, hover && hover.body]) !== JSON.stringify([view.hover && view.hover.ref, view.hover && view.hover.body])) { view.setMarks(view.marks, hover); App.notify("hover"); }
      return;
    }
    if (Tools.handle) return Tools.dragHandle(x, y, e);
    if (press.handle) return;
    const dx = x - press.x, dy = y - press.y;
    if (!press.moved && Math.hypot(dx, dy) < 4) return;
    press.moved = true;
    if (press.button === 0) view.orbit(dx, dy); else view.pan(dx, dy);
    press.x = x;
    press.y = y;
    Tools.refreshOverlay();
  });
  const release = (e) => {
    const was = press, [x, y] = at(e);
    press = null;
    if (Tools.handle) { Tools.handle = null; App.endGesture(); App.status(""); return; }
    if (!was || was.handle) return;
    if (was.drawing) return App.armed && Tools.drawUp();
    if (was.moved || was.button !== 0) return;
    let hit = view.pick(x, y, wanted());
    const armed = App.armed, add = e.ctrlKey || e.shiftKey || (armed && !armed.single);
    if (armed && armed.pick === "plane") {
      const face = hit && Tools.face(hit);
      if (hit && !(face && face.frame)) return App.toast(ERRORS.face_not_flat);
      return hit && Tools.newSketch({ body: hit.body, face: hit.ref });
    }
    if (armed && !hit) return;
    if (armed && armed.flat && !(Tools.face(hit) || {}).frame) return App.toast(ERRORS.face_not_flat);
    if (armed && armed.pick === "body") hit.kind = "body";
    if (armed && armed.pick === "object") hit = Position.objectAt(hit);
    const same = (p) => p.kind === hit.kind && p.body === hit.body && (p.kind === "body" || p.ref === hit.ref);
    if (!hit) App.picks = [];
    else if (App.picks.some(same)) App.picks = add ? App.picks.filter((p) => !same(p)) : [hit];
    else App.picks = add ? [...App.picks, hit] : [hit];
    if (armed && ((armed.single && App.picks.length) || App.picks.length === armed.max)) return Tools.confirm();
    if (!armed) {
      // The feature that made the face is what its dimensions are edited on.
      const made = hit && Position.madeBy(hit.ref);
      App.selected = hit && !add ? (made || App.feature(hit.body.split(".")[0]) || {}).id || null : hit ? App.selected : null;
    }
    App.notify("selection");
  };
  canvas.addEventListener("pointerup", release);
  canvas.addEventListener("pointercancel", () => { press = null; Tools.handle = null; App.endGesture(); });
  canvas.addEventListener("pointerleave", () => { if (!press && view.hover) { view.setMarks(view.marks, null); App.notify("hover"); } });
}
Tools.refreshOverlay = () => { if (!Tools.draw) Tools.drawHandles(); };

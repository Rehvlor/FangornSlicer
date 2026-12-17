// Positions measured from another object of the drawing: from its middle, from one of its six sides,
// or as the gap between the two. A feature keeps them in `from`: {ref, x, y, z}, where each axis
// names how it is measured, and p.x, p.y and p.z are then the distances. The kernel applies them and
// reports in `placed` where each feature ended up and the axes it can move along.
"use strict";

const AXES = ["x", "y", "z"];

// [how, label] for each axis. In and out are the sides of the object measured from.
const SIDES = {
  x: [["c", T("side_center", "Center to center")],
      ["min", T("side_x_min", "Left edge to center")], ["max", T("side_x_max", "Right edge to center")],
      ["inmin", T("side_x_inmin", "Left edge to left edge")], ["inmax", T("side_x_inmax", "Right edge to right edge")],
      ["before", T("side_x_before", "Gap on the left")], ["after", T("side_x_after", "Gap on the right")]],
  y: [["c", T("side_center", "Center to center")],
      ["min", T("side_y_min", "Front edge to center")], ["max", T("side_y_max", "Back edge to center")],
      ["inmin", T("side_y_inmin", "Front edge to front edge")], ["inmax", T("side_y_inmax", "Back edge to back edge")],
      ["before", T("side_y_before", "Gap in front")], ["after", T("side_y_after", "Gap behind")]],
  z: [["c", T("side_center", "Center to center")],
      ["min", T("side_z_min", "Bottom edge to center")], ["max", T("side_z_max", "Top edge to center")],
      ["inmin", T("side_z_inmin", "Bottom edge to bottom edge")], ["inmax", T("side_z_inmax", "Top edge to top edge")],
      ["before", T("side_z_before", "Gap below")], ["after", T("side_z_after", "Gap above")]],
};

const Position = {
  settling: null, // {id, min, max}: where a feature has to stay while how it is measured changes

  // Whether the feature has a place of its own: it is, cuts or joins a solid, or moves one.
  has: (f) => { const spec = FEATURES[f.type] || {}; return !!(spec.solid || f.type === "hole" || f.type === "move"); },
  // What the feature can be measured from: the solids, cuts and holes made before it.
  references(f) {
    const out = [], own = f.type === "move" ? f.target : null;
    for (const o of App.doc.features) {
      if (o.id === f.id) break;
      if (o.enabled === false || (own && App.bodyOf(o) === own)) continue;
      if (makesBody(o) || (FEATURES[o.type] || {}).solid || o.type === "hole") out.push(o);
    }
    return out;
  },
  placed: (f) => (App.built.placed || {})[f.id],
  // The box around a body, or around what a feature added or cut.
  box: (id) => App.built.bodies.find((b) => b.id === id) || (App.built.placed || {})[id],
  // The box its position is measured from: of the object, or of the solid that step made alone.
  refBox: (f) => (f.from.step && (App.built.placed || {})[f.from.ref]) || Position.box(f.from.ref),
  // The axes it can move along. A hole stays on its face.
  axes(f) { const at = Position.placed(f); return at ? at.axes.map((i) => AXES[i]) : AXES; },
  side: (f, axis) => (f.from && f.from[axis]) || "c",
  // Whether a larger distance goes along the axis or against it.
  sign: (f, axis) => f.from && ["max", "inmax", "before"].includes(Position.side(f, axis)) ? -1 : 1,

  // The distance that stands for where `own` is now.
  distance(side, own, ref, i) {
    const a = own.min[i], b = own.max[i], lo = ref.min[i], hi = ref.max[i], middle = (a + b) / 2;
    return round({ min: middle - lo, max: hi - middle, inmin: a - lo, inmax: hi - b, before: lo - b, after: a - hi }[side] ?? middle - (lo + hi) / 2);
  },

  // The rest change the document, inside App.change(). The feature stays where it is.
  setSide(f, axis, side) {
    const own = Position.placed(f), ref = Position.refBox(f);
    f.from[axis] = side;
    if (own) Position.settling = { id: f.id, min: own.min, max: own.max };
    if (own && ref) f.p[axis] = Position.distance(side, own, ref, AXES.indexOf(axis));
  },
  setReference(f, ref, sides = null, own = Position.placed(f)) {
    if (!ref) return Position.release(f);
    const box = Position.box(ref), usual = f.from || { x: "c", y: "c", z: f.type === "hole" || f.type === "move" ? "c" : "inmin" };
    f.from = { x: usual.x, y: usual.y, z: usual.z, ...sides, ref };
    if (own) Position.settling = { id: f.id, min: own.min, max: own.max };
    AXES.forEach((axis, i) => { f.p[axis] = own && box ? Position.distance(f.from[axis], own, box, i) : 0; });
  },
  // Back to the bed, to the middle of the face, or to where the sketch is.
  release(f) {
    const placed = Position.placed(f), at = placed ? placed.at.map((v) => round(v)) : [0, 0, 0];
    delete f.from;
    Position.settling = null;
    if (f.type === "hole") {
      const face = Tools.face({ body: f.target, ref: f.face }), d = face && face.frame && V3.sub(at, face.frame.o);
      f.p.x = d ? round(V3.dot(d, face.frame.x)) : 0;
      f.p.y = d ? round(V3.dot(d, face.frame.y)) : 0;
      delete f.p.z;
    } else if (FEATURES[f.type].place || f.type === "move") [f.p.x, f.p.y, f.p.z] = at;
    else AXES.forEach((axis) => { delete f.p[axis]; });
  },
  // A solid that starts to cut or join a body is from then on measured from it.
  attach(f, before) {
    if (FEATURES[f.type].place && f.target && (!f.from || f.from.ref === before)) Position.setReference(f, f.target);
  },

  // The page only knows the boxes of the finished part, and a later step may have changed the one
  // measured from. What that was off by is put right once the kernel has answered.
  settle() {
    const was = Position.settling, f = was && App.feature(was.id), now = f && Position.placed(f);
    Position.settling = null;
    if (!now || !f.from) return;
    const off = now.axes.map((i) => [AXES[i], round((was.min[i] + was.max[i] - now.min[i] - now.max[i]) / 2)]).filter(([axis, v]) => Math.abs(v) > 2e-3 && isNumber(f.p[axis]));
    if (off.length) App.amend(() => off.forEach(([axis, v]) => { f.p[axis] = round(f.p[axis] + Position.sign(f, axis) * v); }));
  },

  // ---- The distance between two objects -------------------------------------------------------

  // What was clicked: the hole, cut or joined solid that made the face, or else the body.
  // The feature that made a face. An edge is of the later of its two: the rim of a hole is of the hole.
  madeBy(ref) {
    const ids = (ref || "").split("|").map((name) => name.split(/[.#(]/)[0]);
    return App.doc.features.filter((f) => ids.includes(f.id)).pop();
  },
  objectAt(hit) {
    const made = Position.madeBy(hit.ref);
    const attached = made && !makesBody(made) && (FEATURES[made.type].solid || made.type === "hole");
    return { kind: "object", body: hit.body, ref: attached ? made.id : hit.body };
  },
  start() {
    Tools.cancel();
    App.closeSketch();
    Tools.arm({ type: "distance", pick: "object", min: 2, max: 2, hint: T("hint_distance", "Click the object to move, then the one to measure from"), done: Position.between });
  },
  between([a, b]) {
    // A whole body cannot move away from what is part of it, but the part can.
    if (a.ref === a.body && b.body === a.body) [a, b] = [b, a];
    const index = (id) => App.doc.features.findIndex((f) => f.id === String(id).split(".")[0]);
    const own = Position.box(a.ref), ref = Position.box(b.ref);
    if (!own || !ref) return App.toast(ERRORS.no_reference, true);

    // The gap is measured where they are apart, the rest from center to center.
    const apart = AXES.map((_, i) => Math.max(own.min[i] - ref.max[i], ref.min[i] - own.max[i]));
    const widest = apart.indexOf(Math.max(...apart)), sides = { x: "c", y: "c", z: "c" };
    if (apart[widest] > -1e-3) sides[AXES[widest]] = own.min[widest] - ref.max[widest] >= ref.min[widest] - own.max[widest] ? "after" : "before";

    let f = App.feature(a.ref);
    if (a.ref === a.body) {
      // Moving the step that made the body would leave behind what was cut from or joined to it.
      const alone = f && FEATURES[f.type].solid && !App.users(f.id).length && index(b.ref) < index(f.id);
      const moved = App.doc.features.find((m) => m.type === "move" && m.target === a.ref && m.from && m.from.ref === b.ref);
      if (moved) {
        App.selected = moved.id;
        return App.notify("selection");
      }
      if (!alone) {
        f = App.makeFeature("move", { target: a.ref, copy: false });
        App.selected = f.id;
        return App.change((doc) => { doc.features.push(f); Position.setReference(f, b.ref, sides, own); });
      }
    }
    const from = index(f.id), to = index(b.ref);
    if (to > from && App.doc.features.slice(from + 1, to + 1).some((x) => new RegExp("\\b" + f.id + "\\b").test(JSON.stringify(x))))
      return App.toast(T("msg_distance_order", "\"%s\" is used by later steps, so it cannot be measured from an object made after them", f.name));
    App.selected = f.id;
    App.change((doc) => {
      if (to > from) doc.features.splice(to, 0, ...doc.features.splice(from, 1));
      Position.setReference(f, b.ref, sides);
    });
  },
};

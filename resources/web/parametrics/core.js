// The Parametrics document and everything that changes it: history, the link to the application and
// the catalogue of features. Geometry is never computed here: the page sends the document and gets
// back numbers ("resolved") and meshes ("built"). See docs/HLSD/parametrics-tab.md.
"use strict";

const App = {
  doc: null,
  resolved: { vars: {}, features: {} },
  built: { bodies: [], sketches: {}, errors: {}, placed: {}, pulled: {}, threads: {} },
  selected: null,        // id of the feature shown in the properties
  picks: [],             // faces and edges picked in the viewport: {kind, body, ref}
  armed: null,           // a tool waiting for picks or for a drawing gesture
  sketchId: null,        // the sketch being edited
  rollback: null,        // id of the feature whose inputs are being picked again: built up to it
  bed: { w: 220, d: 220 },
  listeners: [],
};

// ---- Catalogue -------------------------------------------------------------------------------

const LEN = { unit: "mm" }, DEG = { unit: "°" }, QTY = { unit: "", step: 1 }, PCT = { unit: "%" };
const PLACE = [
  ["x", "X", 0, LEN], ["y", "Y", 0, LEN], ["z", "Z", 0, LEN],
  ["rx", T("p_rx", "Rotate X"), 0, DEG], ["ry", T("p_ry", "Rotate Y"), 0, DEG], ["rz", T("p_rz", "Rotate Z"), 0, DEG],
];
const P = {
  l: T("p_length", "Length"), w: T("p_width", "Width"), h: T("p_height", "Height"), d: T("p_diameter", "Diameter"),
};

// The measures of a thread, shared by the screw and the internal thread it fits.
const THREAD = [["d", T("p_thread_d", "Nominal diameter"), 8, LEN], ["pitch", T("p_pitch", "Pitch"), 1.25, LEN], ["depth", T("p_thread_depth", "Thread depth"), 0.75, LEN],
  ["w", T("p_thread_width", "Thread thickness"), 1.1, LEN], ["crest", T("p_thread_crest", "Tip width"), 0.25, LEN], ["c", T("p_clearance", "Clearance"), 0.2, LEN]];
// The usual measures for a diameter: the coarse ISO pitch nearest to it, and a profile that prints well.
const ISO_PITCH = [[1, 0.25], [1.2, 0.25], [1.6, 0.35], [2, 0.4], [2.5, 0.45], [3, 0.5], [4, 0.7], [5, 0.8], [6, 1], [8, 1.25], [10, 1.5], [12, 1.75],
  [14, 2], [16, 2], [20, 2.5], [24, 3], [30, 3.5], [36, 4], [42, 4.5], [48, 5], [56, 5.5], [64, 6]];
function threadMeasures(d) {
  const pitch = ISO_PITCH.reduce((best, x) => (Math.abs(x[0] - d) < Math.abs(best[0] - d) ? x : best))[1];
  return { d, pitch, depth: round(0.6 * pitch, 2), w: round(0.88 * pitch, 2), crest: round(0.2 * pitch, 2) };
}

// p: [key, label, default, unit]. solid: makes material, so it can also cut or join another body.
const FEATURES = {
  box:      { label: T("f_box", "Box"), solid: true, place: true, p: [["l", P.l, 40, LEN], ["w", P.w, 30, LEN], ["h", P.h, 20, LEN]] },
  cylinder: { label: T("f_cylinder", "Cylinder"), solid: true, place: true, p: [["d", P.d, 30, LEN], ["h", P.h, 20, LEN]] },
  cone:     { label: T("f_cone", "Cone"), solid: true, place: true, p: [["d1", T("p_base_diameter", "Base diameter"), 30, LEN], ["d2", T("p_top_diameter", "Top diameter"), 0, LEN], ["h", P.h, 30, LEN]] },
  sphere:   { label: T("f_sphere", "Sphere"), solid: true, place: true, p: [["d", P.d, 30, LEN]] },
  torus:    { label: T("f_torus", "Torus"), solid: true, place: true, p: [["d", T("p_ring_diameter", "Ring diameter"), 40, LEN], ["t", T("p_tube_diameter", "Tube diameter"), 10, LEN]] },
  tube:     { label: T("f_tube", "Tube"), solid: true, place: true, p: [["d", P.d, 30, LEN], ["di", T("p_inner_diameter", "Inner diameter"), 22, LEN], ["h", P.h, 30, LEN]] },
  prism:    { label: T("f_prism", "Prism"), solid: true, place: true, p: [["n", T("p_sides", "Sides"), 6, QTY], ["d", P.d, 30, LEN], ["h", P.h, 20, LEN]] },
  // A screw, with a head. The internal thread is cut into a hole by `tap`; `kind` internal is only read
  // from documents that made the inside of a nut with it, which also uses the clearance `c`.
  thread:   { label: T("f_thread", "Thread"), solid: true, place: true, p: [["d", P.d, 8, LEN], ["h", P.l, 20, LEN], ...THREAD.slice(1, 5), THREAD[5],
              ["hd", T("p_head_d", "Head diameter"), 13, LEN], ["hh", T("p_head_h", "Head height"), 5, LEN]] },
  wedge:    { label: T("f_wedge", "Wedge"), solid: true, place: true, p: [["l", P.l, 40, LEN], ["w", P.w, 30, LEN], ["h", P.h, 20, LEN], ["t", T("p_top_length", "Top length"), 0, LEN]] },

  mesh:     { label: T("f_mesh", "Object"), solid: true, place: true, p: [["s", T("p_scale", "Scale"), 100, PCT]] }, // taken from the plate

  sketch:   { label: T("f_sketch", "Sketch"), p: [["offset", T("p_offset", "Offset"), 0, LEN]] },
  extrude:  { label: T("f_extrude", "Extrude"), solid: true, p: [["h", T("p_distance", "Distance"), 10, LEN], ["taper", T("p_taper_angle", "Taper angle"), 0, DEG]] },
  revolve:  { label: T("f_revolve", "Revolve"), solid: true, p: [["angle", T("p_angle", "Angle"), 360, DEG], ["offset", T("p_axis_offset", "Axis offset"), 0, LEN]] },
  sweep:    { label: T("f_sweep", "Sweep"), solid: true, p: [] },
  loft:     { label: T("f_loft", "Loft"), solid: true, p: [] },

  fillet:   { label: T("f_fillet", "Fillet"), refs: "edges", p: [["r", T("p_radius", "Radius"), 2, LEN]] },
  chamfer:  { label: T("f_chamfer", "Chamfer"), refs: "edges", p: [["d", T("p_distance", "Distance"), 2, LEN]] },
  shell:    { label: T("f_shell", "Shell"), refs: "faces", p: [["t", T("p_wall", "Wall thickness"), 2, LEN]] },
  pull:     { label: T("f_pull", "Pull face"), refs: "face", p: [["d", T("p_distance", "Distance"), 0, LEN]] },
  tap:      { label: T("f_tap", "Internal thread"), refs: "face", p: THREAD },
  hole:     { label: T("f_hole", "Hole"), refs: "face", p: [["d", P.d, 5, LEN], ["depth", T("p_depth", "Depth"), 10, LEN], ["d2", T("p_head_diameter", "Head diameter"), 10, LEN], ["depth2", T("p_head_depth", "Head depth"), 4, LEN], ["x", "X", 0, LEN], ["y", "Y", 0, LEN]] },

  lpattern: { label: T("f_lpattern", "Linear pattern"), p: [["n", T("p_copies", "Copies"), 3, QTY], ["dx", T("p_step_x", "Step X"), 20, LEN], ["dy", T("p_step_y", "Step Y"), 0, LEN], ["dz", T("p_step_z", "Step Z"), 0, LEN],
               ["n2", T("p_rows", "Rows"), 1, QTY], ["dx2", T("p_row_step_x", "Row step X"), 0, LEN], ["dy2", T("p_row_step_y", "Row step Y"), 20, LEN], ["dz2", T("p_row_step_z", "Row step Z"), 0, LEN]] },
  cpattern: { label: T("f_cpattern", "Circular pattern"), p: [["n", T("p_copies", "Copies"), 6, QTY], ["angle", T("p_angle", "Angle"), 360, DEG], ["cx", T("p_center_x", "Center X"), 0, LEN], ["cy", T("p_center_y", "Center Y"), 0, LEN], ["cz", T("p_center_z", "Center Z"), 0, LEN]] },
  mirror:   { label: T("f_mirror", "Mirror"), p: [["offset", T("p_plane_offset", "Plane offset"), 0, LEN]] },
  move:     { label: T("f_move", "Move"), p: [...PLACE, ["s", T("p_scale", "Scale"), 100, PCT]] },
  combine:  { label: T("f_combine", "Combine"), p: [] },
  // Merges the faces of a body that lie on one surface, so that a joint or weld leaves no seam.
  consolidate: { label: T("f_consolidate", "Consolidate"), p: [] },

  twist:    { label: T("f_twist", "Twist"), modifier: true, p: [["angle", T("p_angle", "Angle"), 90, DEG]] },
  bend:     { label: T("f_bend", "Bend"), modifier: true, p: [["angle", T("p_angle", "Angle"), 45, DEG], ["dir", T("p_direction", "Direction"), 0, DEG]] },
  taper:    { label: T("f_taper", "Taper"), modifier: true, p: [["scale", T("p_top_size", "Top size"), 60, PCT]] },
};

const ENTITIES = {
  rect:    { label: T("e_rect", "Rectangle"), p: [["w", P.w, 20, LEN], ["h", P.h, 20, LEN], ["r", T("p_corner_radius", "Corner radius"), 0, LEN]] },
  ellipse: { label: T("e_ellipse", "Ellipse"), p: [["w", P.w, 20, LEN], ["h", P.h, 20, LEN]] },
  slot:    { label: T("e_slot", "Slot"), p: [["w", P.w, 30, LEN], ["h", P.h, 10, LEN]] },
  polygon: { label: T("e_polygon", "Polygon"), p: [["n", T("p_sides", "Sides"), 6, QTY], ["d", P.d, 20, LEN]] },
  star:    { label: T("e_star", "Star"), p: [["n", T("p_points", "Points"), 5, QTY], ["d", P.d, 30, LEN], ["d2", T("p_inner_diameter", "Inner diameter"), 14, LEN]] },
  gear:    { label: T("e_gear", "Gear"), p: [["m", T("p_module", "Module"), 2, LEN], ["n", T("p_teeth", "Teeth"), 16, QTY], ["pa", T("p_pressure_angle", "Pressure angle"), 20, DEG], ["bl", T("p_backlash", "Backlash"), 0.1, LEN]] },
  text:    { label: T("e_text", "Text"), p: [["size", T("p_text_height", "Text height"), 10, LEN]] },
  path:    { label: T("e_path", "Curve"), p: [] },
};

const ERRORS = {
  expr_empty: T("err_expr_empty", "A value is missing"),
  expr_syntax: T("err_expr_syntax", "This formula cannot be read: %s"),
  expr_unknown: T("err_expr_unknown", "There is no variable named \"%s\""),
  expr_cycle: T("err_expr_cycle", "The variable \"%s\" depends on itself"),
  expr_function: T("err_expr_function", "There is no function \"%s\" with that many values"),
  expr_div_zero: T("err_expr_div_zero", "Division by zero: %s"),
  expr_not_finite: T("err_expr_not_finite", "This formula has no result: %s"),
  must_be_positive: T("err_must_be_positive", "\"%s\" must be greater than zero"),
  too_large: T("err_too_large", "\"%s\" is too large"),
  out_of_range: T("err_out_of_range", "\"%s\" is outside the allowed range"),
  unknown_type: T("err_unknown_type", "This feature was made by a newer version: %s"),
  kernel: T("err_kernel", "The geometry could not be computed with these values"),
  boolean_failed: T("err_boolean_failed", "The two solids could not be combined"),
  empty_result: T("err_empty_result", "Nothing is left of the body"),
  invalid_result: T("err_invalid_result", "These values make an invalid solid"),
  ref_lost: T("err_ref_lost", "A face or edge it uses no longer exists. Pick it again."),
  nothing_selected: T("err_nothing_selected", "Nothing is picked"),
  no_body: T("err_no_body", "The body it works on no longer exists"),
  no_reference: T("err_no_reference", "The object it is positioned from no longer exists"),
  no_sketch: T("err_no_sketch", "The sketch it uses no longer exists"),
  body_modified: T("err_body_modified", "A twisted, bent or tapered body cannot be changed by this feature. Move it above the modifier in the history."),
  sketch_empty: T("err_sketch_empty", "The sketch has no filled area"),
  sketch_open: T("err_sketch_open", "The sketch has no closed outline"),
  sketch_outline: T("err_sketch_outline", "An outline of the sketch is not valid"),
  sketch_conflict: T("err_sketch_conflict", "The constraints contradict each other"),
  sketch_constraint: T("err_sketch_constraint", "A constraint cannot be applied"),
  text_empty: T("err_text_empty", "This font has no outlines for the text"),
  gear_shape: T("err_gear_shape", "These values do not make a gear"),
  torus_shape: T("err_torus_shape", "The tube must be thinner than the ring"),
  tube_shape: T("err_tube_shape", "The inner diameter must be smaller than the diameter"),
  face_not_flat: T("err_face_not_flat", "The face is not flat"),
  not_a_hole: T("err_not_a_hole", "This face is not the wall of a hole"),
  hole_not_flat: T("err_hole_not_flat", "This hole does not open on a flat face, and it is not round"),
  taper_failed: T("err_taper_failed", "The sides cannot be tapered by this angle"),
  revolve_axis: T("err_revolve_axis", "The sketch crosses the axis it turns around"),
  loft_sections: T("err_loft_sections", "Pick at least two sketches"),
  loft_outline: T("err_loft_outline", "Each section must be a single outline"),
  loft_failed: T("err_loft_failed", "The sections cannot be joined"),
  sweep_failed: T("err_sweep_failed", "The profile does not fit along this path"),
  fillet_failed: T("err_fillet_failed", "The radius does not fit these edges"),
  chamfer_failed: T("err_chamfer_failed", "The chamfer does not fit these edges"),
  shell_failed: T("err_shell_failed", "The wall does not fit this body"),
  pull_room: T("err_pull_room", "There is no room to move it that far without changing what is behind it"),
  pull_failed: T("err_pull_failed", "The body cannot be lengthened here. Choose something else under What moves."),
  hole_head: T("err_hole_head", "The head must be wider than the hole"),
  pattern_step: T("err_pattern_step", "The step between copies is zero"),
  mesh_open: T("err_mesh_open", "The surface of this object is not closed. Repair it with Fix Model and bring it again."),
  mesh_invalid: T("err_mesh_invalid", "The surface of this object is closed, but it does not make a valid solid. It may cross itself."),
  bend_too_tight: T("err_bend_too_tight", "The body is too wide for this bend"),
};

// A parameter key as the user knows it, for an error about it.
function paramLabel(feature, key) {
  for (const spec of [FEATURES[feature && feature.type], ...Object.values(ENTITIES)])
    for (const p of (spec && spec.p) || []) if (p[0] === key) return p[1];
  return key;
}
function errorText(e, feature) {
  const about = ["must_be_positive", "too_large", "out_of_range"].includes(e.err) ? paramLabel(feature, e.detail) : e.detail;
  return (ERRORS[e.err] || ERRORS.kernel).replace("%s", () => about || "");
}

// ---- Document --------------------------------------------------------------------------------

const round = (v, d = 3) => { const k = 10 ** d; return Math.round(v * k) / k || 0; };
const clone = (v) => JSON.parse(JSON.stringify(v));
const isNumber = (v) => typeof v === "number" && isFinite(v);

// `uid` tells one drawing from another and `plate` names the object each body was sent to.
const newUid = () => Array.from(crypto.getRandomValues(new Uint8Array(8)), (b) => b.toString(16).padStart(2, "0")).join("");
App.emptyDoc = () => ({ version: 1, uid: newUid(), next: 1, vars: [], features: [] });
App.feature = (id) => App.doc.features.find((f) => f.id === id);
App.newId = (prefix = "f") => prefix + App.doc.next++;
App.sketch = () => App.feature(App.sketchId);

// The number a parameter currently has, whether typed or computed.
App.value = (feature, key) => {
  const raw = feature.p && feature.p[key];
  if (isNumber(raw)) return raw;
  const r = App.resolved.features[feature.id];
  return (r && r.p && isNumber(r.p[key]) && r.p[key]) || 0;
};
App.entityValue = (entity, key) => {
  const raw = entity.p && entity.p[key];
  if (isNumber(raw)) return raw;
  const f = App.resolved.features[App.sketchId], r = f && f.entities && f.entities[entity.id];
  return (r && r.p && isNumber(r.p[key]) && r.p[key]) || 0;
};

App.uniqueName = (label) => {
  for (let n = 1; ; ++n) {
    const name = label + " " + n;
    if (!App.doc.features.some((f) => f.name === name)) return name;
  }
};

App.makeFeature = (type, extra = {}) => {
  const spec = FEATURES[type], p = {};
  for (const [key, , value] of [...spec.p, ...(spec.place ? PLACE : [])]) p[key] = value;
  return { id: App.newId(), type, name: App.uniqueName(spec.label), enabled: true, ...extra, p: { ...p, ...(extra.p || {}) } };
};

const undoStack = [], redoStack = [];
let gesture = null; // the key of a running drag: one step of history for all of it

// Every change of the document goes through here. Changes with the same `key` in a row, such as the
// steps of one drag, undo together; App.endGesture() closes the group.
App.change = (change, key = null) => {
  if (key === null || key !== gesture) {
    undoStack.push(JSON.stringify(App.doc));
    // Fewer steps when the drawing holds large objects.
    const size = undoStack[undoStack.length - 1].length;
    while (undoStack.length > 100 || (undoStack.length > 10 && undoStack.length * size > 5e7)) undoStack.shift();
    redoStack.length = 0;
  }
  gesture = key;
  change(App.doc);
  App.changed();
};
App.endGesture = () => { gesture = null; };
// Completes the last change: undone together with it.
App.amend = (change) => { change(App.doc); App.changed(); };

App.store = () => App.send({ command: "param_store", generation: App.generation, doc: App.doc.features.length || App.doc.vars.length ? App.doc : null });

App.changed = () => {
  if (App.selected && !App.feature(App.selected)) App.selected = null;
  if (App.sketchId && !App.feature(App.sketchId)) App.sketchId = null;
  App.store();
  App.build();
  App.notify("doc");
};

const step = (from, to) => {
  if (!from.length) return;
  to.push(JSON.stringify(App.doc));
  App.doc = JSON.parse(from.pop());
  gesture = null;
  App.picks = [];
  App.rollback = null;
  Position.settling = null;
  App.changed();
};
App.undo = () => step(undoStack, redoStack);
App.redo = () => step(redoStack, undoStack);
App.canUndo = () => undoStack.length > 0;
App.canRedo = () => redoStack.length > 0;

// Shows another document. Undoable when the user did it, not when a project was opened. `fill` completes it.
App.load = (doc, undoable, fill = null) => {
  const valid = doc && Array.isArray(doc.features) && Array.isArray(doc.vars);
  const next = valid ? doc : App.emptyDoc();
  next.uid = next.uid || newUid();
  next.next = Math.max(next.next || 1, 1 + next.features.reduce((m, f) => Math.max(m, parseInt(String(f.id).slice(1), 10) || 0), 0));
  App.selected = App.sketchId = App.holeSketch = App.armed = App.rollback = apart = null;
  App.picks = [];
  if (undoable)
    App.change(() => { App.doc = next; if (fill) fill(next); });
  else {
    undoStack.length = redoStack.length = 0;
    gesture = null;
    App.doc = next;
    App.build();
    App.notify("doc");
  }
  App.fitNext = true;
};

App.listen = (fn) => App.listeners.push(fn);
App.notify = (what) => App.listeners.forEach((fn) => fn(what));

// The bodies a feature may work on: those started before it.
App.bodiesBefore = (id) => {
  const out = [];
  for (const f of App.doc.features) {
    if (f.id === id) break;
    if (makesBody(f)) out.push(f);
  }
  return out;
};
function makesBody(f) {
  const spec = FEATURES[f.type] || {};
  return (spec.solid && (f.op || "new") === "new") || (f.type === "mirror" && f.separate) || (f.type === "move" && f.copy);
}
// The body a feature made or changed.
App.bodyOf = (f) => !f ? null : makesBody(f) ? f.id : f.target || (f.source && (App.bodyOf(App.feature(f.source)) || f.source)) || null;
App.bodyName = (id) => {
  const [base, copy] = String(id).split("."), f = App.feature(base);
  return (f ? f.name : base) + (copy ? " " + copy : "");
};
App.users = (id) => App.doc.features.filter((f) => f.id !== id &&
  (f.target === id || f.source === id || f.sketch === id || f.path === id || (f.sketches || []).includes(id) || (f.tools || []).includes(id) || (f.plane && f.plane.body === id) || (f.from && f.from.ref === id)));

App.removeFeature = (id) => {
  const orphans = App.users(id).length, name = App.feature(id).name;
  App.change((doc) => { doc.features = doc.features.filter((f) => f.id !== id); });
  if (orphans)
    App.toast(T("msg_orphans", "\"%s\" was used by other features, now marked in the history. Ctrl+Z brings it back.", name));
};

// ---- Link to the application -----------------------------------------------------------------

App.send = (message) => { if (window.wx) window.wx.postMessage(JSON.stringify(message)); };

// One build runs at a time; while it does, only the latest document waits. `serial` tells the
// answers that still matter from those to an older document.
let serial = 0, running = false, waiting = false;
App.build = () => {
  if (running) { waiting = true; return; }
  running = true;
  waiting = false;
  const doc = App.rollback ? { ...App.doc, features: App.doc.features.slice(0, App.doc.features.findIndex((f) => f.id === App.rollback)) } : App.doc;
  App.send({ command: "param_build", serial: ++serial, doc });
  App.notify("busy");
};
App.busy = () => running;

// Adds what an object was taken apart into: the body, then each hole and part as a step of its own, placed
// from the body as it came so that they move with it and not with each other.
App.addParts = (doc, base, parts) => {
  const [body, ...rest] = parts, names = { cylinder: FEATURES.hole.label, cut: T("n_cutout", "Cutout"), add: T("n_part", "Attached part") };
  Object.assign(base, { mesh: body.mesh, op: "new" });
  Object.assign(base.p, { x: body.p.x, y: body.p.y, z: body.p.z, rx: 0, ry: 0, rz: 0, s: 100 });
  let at = doc.features.indexOf(base);
  if (at < 0) at = doc.features.push(base) - 1;
  return rest.map((part) => {
    const p = { ...part.p };
    AXES.forEach((axis, i) => { p[axis] = round(part.center[i] - body.center[i], 5); });
    const f = App.makeFeature(part.type, { op: part.op, target: base.id, from: { ref: base.id, step: true, x: "c", y: "c", z: "c" }, p });
    if (part.mesh) f.mesh = part.mesh;
    if (part.open) f.open = part.open;
    f.name = part.name || App.uniqueName(part.type === "cylinder" && part.op === "cut" ? names.cylinder : names[part.op]);
    doc.features.splice(++at, 0, f);
    return f.id;
  });
};
// What came apart has to make the same object again. If not, it stays one solid.
let apart = null; // [{base, was, volume, ids}]
function checkParts() {
  const all = apart;
  apart = null;
  const failed = all.filter((a) => {
    const base = App.feature(a.base), body = base && App.built.bodies.find((b) => b.id === a.base);
    if (!base) return false;
    const same = body && (!a.volume || Math.abs(body.volume - a.volume) <= 0.02 * a.volume);
    return !(same && ![a.base, ...a.ids].some((id) => App.built.errors[id]));
  });
  if (!failed.length) return;
  App.amend((doc) => {
    for (const a of failed) {
      doc.features = doc.features.filter((f) => !a.ids.includes(f.id));
      Object.assign(App.feature(a.base), a.was);
    }
  });
  App.toast(T("msg_not_apart", "The holes and parts of this object could not be separated, so it stays one solid."));
}
App.separate = (f) => App.send({ command: "param_separate", generation: App.generation, id: f.id, mesh: f.mesh, p: Object.fromEntries(Object.keys(f.p).map((k) => [k, App.value(f, k)])), at: (Position.placed(f) || {}).at });
App.separated = (message) => {
  const f = App.feature(message.id);
  if (!f) return;
  if (!message.parts) return App.toast(T("msg_no_parts", "No holes or attached parts were found. They are found where they start on a flat face."));
  const was = clone({ mesh: f.mesh, p: f.p, from: f.from });
  App.change((doc) => {
    delete f.from;
    apart = [{ base: f.id, was, volume: message.volume, ids: App.addParts(doc, f, message.parts) }];
  });
};

// Objects from the plate start a drawing of their own; imported ones are added to the drawing. Each is a
// body of its own, kept where it was from the others. Undo brings the drawing before back.
App.take = (message) => {
  Tools.cancel();
  App.closeSketch();
  const objects = message.objects || [];
  if (!objects.length) return;
  // Kept as they were from each other, around the middle, or for imported ones to the right of what is in the drawing.
  const lo = [0, 1].map((i) => Math.min(...objects.map((o) => o.at[i] - o.size[i] / 2))), hi = [0, 1].map((i) => Math.max(...objects.map((o) => o.at[i] + o.size[i] / 2)));
  const shift = [-(lo[0] + hi[0]) / 2, -(lo[1] + hi[1]) / 2], bodies = App.built.bodies;
  if (message.append && bodies.length) shift[0] = Math.max(...bodies.map((b) => b.max[0])) + 10 - lo[0];
  const made = [];
  const fill = (doc) => {
    for (const o of objects) {
      const f = App.makeFeature("mesh", { mesh: o.mesh, op: "new" });
      f.name = o.name || f.name;
      const at = { x: round(o.at[0] + shift[0], 3), y: round(o.at[1] + shift[1], 3), z: round(o.at[2], 3) };
      if (o.parts) {
        const was = clone({ mesh: f.mesh, p: { ...f.p, ...at } }), ids = App.addParts(doc, f, o.parts);
        f.p.x += at.x; f.p.y += at.y; f.p.z += at.z;
        (apart = apart || []).push({ base: f.id, was, volume: o.volume, ids });
      } else {
        Object.assign(f.p, at);
        doc.features.push(f);
      }
      made.push([f.id, o.object]);
    }
    App.selected = made[0][0];
  };
  if (message.append) App.change(fill);
  else App.load(null, true, fill);
  for (const [body, object] of made) if (object) App.send({ command: "param_taken", drawing: App.doc.uid, body, object });
  if (message.notice) App.toast(message.notice);
};

// Called by the application.
window.ParametricsHost = (message) => {
  switch (message.command) {
  case "project": // a project was opened or started, or the page has just loaded
    App.generation = message.generation;
    if (message.bed) App.bed = message.bed;
    App.load(message.doc, false);
    App.notify("bed");
    break;
  case "resolved":
    if (message.serial !== serial) return;
    App.resolved = message.data;
    adoptSolvedPaths();
    App.notify("resolved");
    break;
  case "built":
    if (message.serial !== serial) return;
    running = false;
    App.built = message.data;
    App.notify("built");
    if (waiting) App.build();
    else if (apart) checkParts();
    else if (!App.rollback) Position.settle();
    break;
  case "fonts":
    App.fonts = message.fonts;
    App.notify("fonts");
    break;
  case "text":
    if (App.onText) App.onText(message);
    break;
  case "opened":
    delete message.doc.plate; // the objects of another project
    App.load(message.doc, true);
    break;
  case "committed":
    if (message.generation !== App.generation) return;
    App.doc.plate = { ...App.doc.plate, ...message.plate };
    App.store();
    break;
  case "take":
    App.take(message);
    break;
  case "restore": // objects of the plate sent from this drawing, to edit again
    Tools.cancel();
    App.closeSketch();
    App.load(message.doc, true);
    App.selected = App.feature(message.feature) ? message.feature : null;
    App.notify("selection");
    App.toast(T("msg_restored", "The drawing this object was made in is open again, with all its steps. Ctrl+Z brings back the one before."));
    break;
  case "separated":
    if (message.generation === App.generation) App.separated(message);
    break;
  case "select":
    Tools.cancel();
    App.closeSketch();
    App.selected = message.feature;
    App.picks = [];
    App.notify("selection");
    break;
  case "message":
    App.toast(message.text, message.error);
    break;
  }
};

// The solver starts from where the nodes are, so a solved sketch becomes its next start: without it
// a large change could jump to a mirrored solution.
function adoptSolvedPaths() {
  if (App.sketchBusy) return;
  for (const f of App.doc.features)
    for (const e of f.entities || []) {
      if (e.type !== "path" || !(e.constraints || []).length) continue;
      const r = App.resolved.features[f.id], solved = r && r.entities && r.entities[e.id];
      if (!solved || !solved.nodes || solved.nodes.length !== e.nodes.length) continue;
      solved.nodes.forEach((n, i) => { if (n.id === e.nodes[i].id) { e.nodes[i].x = n.x; e.nodes[i].y = n.y; } });
    }
}

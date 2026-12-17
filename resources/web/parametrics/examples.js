// Ready-made parts driven by variables, to start from and to learn from.
"use strict";

// A translated variable name as the formulas accept it.
const varName = (text) => text.trim().toLowerCase().replace(/[^\p{L}\p{N}_]+/gu, "_").replace(/^(?=\p{N})/u, "_");

const EXAMPLES = [
  { label: T("x_box", "Box with lid"), make() {
    const L = varName(T("v_length", "length")), W = varName(T("v_width", "width")), H = varName(T("v_height", "height")), t = varName(T("v_wall", "wall")), gap = varName(T("v_gap", "gap")), r = varName(T("v_corner", "corner"));
    const at = { rx: 0, ry: 0, rz: 0 };
    return {
      vars: [[L, 80], [W, 50], [H, 30], [t, 2], [gap, 0.2], [r, 5]],
      features: [
        { type: "box", name: T("x_box_body", "Box"), op: "new", p: { l: L, w: W, h: H, x: 0, y: 0, z: 0, ...at } },
        { type: "fillet", name: T("x_corners", "Corners"), target: "f1", edges: ["f1.front|f1.right", "f1.front|f1.left", "f1.back|f1.right", "f1.back|f1.left"], p: { r } },
        { type: "shell", name: T("x_cavity", "Cavity"), target: "f1", faces: ["f1.top"], p: { t } },
        { type: "box", name: T("x_lid", "Lid"), op: "new", p: { l: L, w: W, h: t, x: 0, y: `${W} + 10`, z: 0, ...at } },
        { type: "fillet", name: T("x_lid_corners", "Lid corners"), target: "f4", edges: ["f4.front|f4.right", "f4.front|f4.left", "f4.back|f4.right", "f4.back|f4.left"], p: { r } },
        { type: "box", name: T("x_lid_rim", "Lid rim"), op: "add", target: "f4", p: { l: `${L} - 2 * (${t} + ${gap}) - ${r}`, w: `${W} - 2 * (${t} + ${gap}) - ${r}`, h: 3, x: 0, y: `${W} + 10`, z: t, ...at } },
      ],
    };
  } },
  { label: T("x_bracket", "Bracket"), make() {
    const L = varName(T("v_side", "side")), W = varName(T("v_width", "width")), t = varName(T("v_thickness", "thickness")), d = varName(T("v_screw", "screw"));
    const corner = (id, x, y) => ({ id, x, y });
    return {
      vars: [[L, 50], [W, 30], [t, 5], [d, 4.5]],
      features: [
        { type: "sketch", name: T("x_profile", "Profile"), plane: { base: "XZ" }, p: { offset: 0 }, entities: [{
          id: "e20", type: "path", closed: true, mode: "auto", p: { x: 0, y: 0, rot: 0 },
          nodes: [corner("n1", 0, 0), corner("n2", 50, 0), corner("n3", 50, 5), corner("n4", 5, 5), corner("n5", 5, 50), corner("n6", 0, 50)],
          constraints: [{ type: "fix", a: "n1" }, { type: "h", a: "n1" }, { type: "v", a: "n2" }, { type: "h", a: "n3" }, { type: "v", a: "n4" }, { type: "h", a: "n5" }, { type: "v", a: "n6" },
            { type: "len", a: "n1", v: L }, { type: "equal", a: "n1", b: "n6" }, { type: "len", a: "n2", v: t }, { type: "equal", a: "n2", b: "n5" }] }] },
        { type: "extrude", sketch: "f1", dir: "both", through: false, op: "new", p: { h: W, taper: 0 } },
        { type: "fillet", name: T("x_inner_corner", "Inner corner"), target: "f2", edges: ["f2.s.e20.n3|f2.s.e20.n4"], p: { r: t } },
        { type: "cylinder", name: T("x_screw_hole", "Screw hole"), op: "cut", target: "f2", p: { d, h: `${t} + 2`, x: `${L} * 0.65`, y: 0, z: -1, rx: 0, ry: 0, rz: 0 } },
        { type: "cylinder", name: T("x_wall_hole", "Wall hole"), op: "cut", target: "f2", p: { d, h: `${t} + 2`, x: -1, y: 0, z: `${L} * 0.65`, rx: 0, ry: 90, rz: 0 } },
      ],
    };
  } },
  { label: T("x_gear", "Gear"), make() {
    const n = varName(T("v_teeth", "teeth")), m = varName(T("v_module", "module")), h = varName(T("v_height", "height")), d = varName(T("v_shaft", "shaft"));
    const centre = { x: 0, y: 0, rot: 0 };
    return {
      vars: [[n, 24], [m, 2], [h, 8], [d, 6]],
      features: [
        { type: "sketch", name: T("x_profile", "Profile"), plane: { base: "XY" }, p: { offset: 0 }, entities: [
          { id: "e20", type: "gear", mode: "add", p: { ...centre, m, n, pa: 20, bl: 0.1 } }, { id: "e21", type: "ellipse", mode: "cut", p: { ...centre, w: d, h: d } }] },
        { type: "extrude", sketch: "f1", dir: "up", through: false, op: "new", p: { h, taper: 0 } },
      ],
    };
  } },
  { label: T("x_vase", "Twisted vase"), make() {
    const d = varName(T("v_diameter", "diameter")), h = varName(T("v_height", "height")), n = varName(T("v_sides", "sides")), a = varName(T("v_twist", "twist"));
    return {
      vars: [[d, 70], [h, 110], [n, 8], [a, 60]],
      features: [
        { type: "prism", name: T("x_vase_body", "Vase"), op: "new", p: { n, d, h, x: 0, y: 0, z: 0, rx: 0, ry: 0, rz: 0 } },
        { type: "shell", name: T("x_cavity", "Cavity"), target: "f1", faces: ["f1.end"], p: { t: 2 } },
        { type: "taper", target: "f1", p: { scale: 130 } },
        { type: "twist", target: "f1", p: { angle: a } },
      ],
    };
  } },
];

App.example = (example) => {
  const made = example.make();
  App.load({
    version: 1,
    vars: made.vars.map(([name, expr]) => ({ name, expr: String(expr), note: "" })),
    features: made.features.map((f, i) => ({ id: "f" + (i + 1), name: FEATURES[f.type].label, enabled: true, ...f })),
    next: 100,
  }, true);
};

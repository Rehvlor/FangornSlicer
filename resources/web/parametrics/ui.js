// The panels around the viewport: toolbar, history, variables, properties, and the keyboard.
"use strict";

const $ = (id) => document.getElementById(id);

// An element: h("div", { class: "x", onclick: f }, children...). Text is always set as text.
function h(tag, props = {}, ...children) {
  const el = document.createElement(tag);
  for (const [key, value] of Object.entries(props)) {
    if (key.startsWith("on")) el.addEventListener(key.slice(2), value);
    else if (key in el && typeof value !== "string") el[key] = value;
    else if (value !== null && value !== undefined) el.setAttribute(key, value);
  }
  el.append(...children.flat().filter((c) => c !== null && c !== undefined && c !== false));
  return el;
}

// 20x20 drawings; class "a" marks the part in the accent colour.
const ICONS = {
  mesh: '<path d="M10 2l7 4.500v7L10 18l-7-4.500v-7z"/><path class="a" d="M3 6.500L10 10l7-3.500M10 10v8M3 13.500L10 10l7 3.500"/>',
  box: '<path d="M3 6l7-3 7 3v8l-7 3-7-3zM3 6l7 3 7-3M10 9v8"/>',
  cylinder: '<ellipse cx="10" cy="5" rx="6" ry="2.3"/><path d="M4 5v10c0 1.300 2.700 2.300 6 2.300s6-1 6-2.300V5"/>',
  cone: '<path d="M10 2.500L4 15c0 1.300 2.700 2.300 6 2.300s6-1 6-2.300z"/>',
  sphere: '<circle cx="10" cy="10" r="7"/><path d="M3 10c0 1.600 3.100 2.800 7 2.800s7-1.200 7-2.800"/>',
  torus: '<ellipse cx="10" cy="10" rx="8" ry="5"/><ellipse cx="10" cy="9.500" rx="3.200" ry="1.500"/>',
  tube: '<ellipse cx="10" cy="5" rx="6" ry="2.300"/><ellipse cx="10" cy="5" rx="3" ry="1"/><path d="M4 5v10c0 1.300 2.700 2.300 6 2.300s6-1 6-2.300V5"/>',
  prism: '<path d="M6 3h8l3 3-3 3H6L3 6zM3 6v8l3 3h8l3-3V6M6 9v8M14 9v8"/>',
  wedge: '<path d="M3 16V5l14 11zM3 5l3-2 12 11-1 2"/>',
  thread: '<path d="M6 2h8l1.500 3-1.500 2H6L4.500 5z"/><path d="M8 7v11h4V7"/><path class="a" d="M8 9.500l4 1.500M8 12.500l4 1.500M8 15.500l4 1.500"/>',
  sketch: '<path d="M3 15l8-11 6 11z"/><path class="a" d="M11 16.500l5.500-5.500 1.500 1.500-5.500 5.500H11z"/>',
  extrude: '<path d="M3 13l7-3 7 3-7 4z"/><path class="a" d="M10 12V2M7 5l3-3 3 3"/>',
  revolve: '<path d="M10 2v16" stroke-dasharray="2 2"/><path class="a" d="M14 5a7 3 0 1 1-8 0M6 5v3.500M6 5H2.800"/><path d="M12 9h4v6h-4"/>',
  sweep: '<circle cx="5" cy="14.500" r="2.700"/><path class="a" d="M5 11C5 5 9 4 17 4M14 1.500L17 4l-3 2.500"/>',
  loft: '<path d="M2.500 17h15M7 3h6"/><path class="a" d="M2.500 17C6 13 7 8 7 3M17.500 17C14 13 13 8 13 3"/>',
  fillet: '<path d="M3 17V3h5M17 17V12M3 17h14"/><path class="a" d="M8 3c5 0 9 4 9 9"/>',
  chamfer: '<path d="M3 17V3h6M17 17v-6M3 17h14"/><path class="a" d="M9 3l8 8"/>',
  shell: '<path d="M3 4v13h14V4"/><path class="a" d="M6 4v10h8V4"/>',
  pull: '<path d="M3 4h7v12H3z"/><path class="a" d="M10 4v12M12 10h6M15 7l3 3-3 3"/>',
  tap: '<path d="M2 8l8-4 8 4-8 4zM2 8v5l8 4 8-4V8"/><path class="a" d="M7 8.500l6-1.500M7 11l6-1.500M7 13.500l6-1.500"/>',
  hole: '<path d="M2 8l8-4 8 4-8 4zM2 8v5l8 4 8-4V8"/><ellipse class="a" cx="10" cy="8" rx="3" ry="1.500"/>',
  lpattern: '<rect x="2" y="7" width="4.500" height="6"/><rect class="a" x="8" y="7" width="4.500" height="6"/><rect class="a" x="14" y="7" width="4.500" height="6"/>',
  cpattern: '<circle cx="10" cy="4" r="2"/><circle class="a" cx="15.500" cy="8" r="2"/><circle class="a" cx="13.500" cy="14.500" r="2"/><circle class="a" cx="6.500" cy="14.500" r="2"/><circle class="a" cx="4.500" cy="8" r="2"/>',
  mirror: '<path d="M10 2v16" stroke-dasharray="2 2"/><path d="M8 5v10H2z"/><path class="a" d="M12 5v10h6z"/>',
  clone: '<rect x="2" y="7" width="9" height="9" rx="1"/><path class="a" d="M7 4V3a1 1 0 0 1 1-1h8a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1h-1"/>',
  move: '<path d="M10 2v16M2 10h16M8 4l2-2 2 2M8 16l2 2 2-2M4 8l-2 2 2 2M16 8l2 2-2 2"/>',
  distance: '<path d="M2 3v14M18 3v14"/><path class="a" d="M4.500 10h11M7 7.500L4.500 10 7 12.500M13 7.500l2.500 2.500-2.500 2.500"/>',
  combine: '<circle cx="7.500" cy="10" r="5"/><circle class="a" cx="12.500" cy="10" r="5"/>',
  consolidate: '<path d="M2 6h7v8H2zM11 6h7v8h-7z"/><path class="a" d="M10 4v12" stroke-dasharray="2 2"/>',
  twist: '<path d="M6 2c0 5 8 5 8 8s-8 4-8 8M14 2c0 5-8 5-8 8s8 4 8 8"/>',
  bend: '<path d="M5 18V9c0-4 3-6 7-6h5"/><path class="a" d="M10 18V10c0-1.500 1-2 2-2h5"/>',
  taper: '<path d="M2.500 17h15L13 3H7z"/>',
  select: '<path d="M5 2.500l10.500 8-5 1 2.800 5-2 1.100-2.800-5L5 16z"/>',
  rect: '<rect x="3" y="5" width="14" height="10"/>', ellipse: '<ellipse cx="10" cy="10" rx="7.500" ry="5.500"/>',
  slot: '<rect x="2.500" y="6.500" width="15" height="7" rx="3.500"/>', polygon: '<path d="M6 3h8l4 7-4 7H6l-4-7z"/>',
  star: '<path d="M10 2l2.300 5.500 5.900.400-4.500 3.900 1.400 5.800L10 14.500 4.900 17.600l1.400-5.800L1.800 7.900l5.900-.400z"/>',
  gear: '<circle cx="10" cy="10" r="2.500"/><path d="M8.600 2h2.800l.500 2.300 1.600.700 2-1.300 2 2-1.300 2 .700 1.600 2.300.500v1.400M8.600 2l-.500 2.300-1.600.700-2-1.300-2 2 1.300 2-.700 1.600-2.300.500v1.400l2.300.500.700 1.600-1.300 2 2 2 2-1.300 1.600.700.500 2.300h2.800l.500-2.300 1.600-.700 2 1.300 2-2-1.300-2 .700-1.600 2.300-.500"/>',
  text: '<path d="M4 5V3h12v2M10 3v14M7.500 17h5"/>', pen: '<path d="M3 17c2-9 5-12 9-9s4 4 5-4"/><rect class="a" x="1.500" y="15.500" width="3" height="3"/><rect class="a" x="15.500" y="2" width="3" height="3"/>', path: '<path d="M3 17c2-9 5-12 9-9s4 4 5-4"/>',
  svg: '<path d="M4 2h8l4 4v12H4zM12 2v4h4"/><path class="a" d="M7 12l3 3 3-3M10 15V8"/>',
  undo: '<path d="M4 8h8a4.500 4.500 0 0 1 0 9H8M4 8l4-4M4 8l4 4"/>', redo: '<path d="M16 8H8a4.500 4.500 0 0 0 0 9h4M16 8l-4-4M16 8l-4 4"/>',
  eye: '<path d="M1.500 10S4.500 4.500 10 4.500 18.500 10 18.500 10 15.500 15.500 10 15.500 1.500 10 1.500 10z"/><circle cx="10" cy="10" r="2.500"/>', hidden: '<path d="M1.500 9s3 4.500 8.500 4.500S18.500 9 18.500 9M4 12l-1.500 2.500M10 13.500v3M16 12l1.500 2.500"/>',
  trash: '<path d="M3.500 5.500h13M8 5.500v-3h4v3M5 5.500l1 12h8l1-12"/>', close: '<path d="M5 5l10 10M15 5L5 15"/>', check: '<path d="M4 10.500l4 4 8-9"/>',
};
function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "0 0 20 20");
  svg.innerHTML = ICONS[name] || ICONS.box; // only ever one of the drawings above
  return svg;
}

const LANG = (new URLSearchParams(location.search).get("lang") || navigator.language || "en").replace("_", "-");
App.format = (v) => {
  if (!isNumber(v)) return "";
  const options = { maximumFractionDigits: 3, useGrouping: false };
  try { return v.toLocaleString(LANG, options); } catch (_) { return v.toLocaleString("en", options); }
};
App.status = (text) => { $("status").textContent = text || ""; };
let toastTimer = 0;
App.toast = (text, bad = false) => {
  const el = $("toast");
  el.textContent = text;
  el.className = bad ? "bad" : "";
  el.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { el.hidden = true; }, 3000 + text.length * 45);
};

// ---- Sketch mode -----------------------------------------------------------------------------

App.editSketch = (id) => {
  Tools.cancel();
  App.sketchId = App.selected = id;
  App.picks = [];
  $("sketch").hidden = false;
  $("views").hidden = true;
  App.editor.open();
  $("sketch").focus();
  App.notify("mode");
};
App.closeSketch = () => {
  if (!App.sketchId) return;
  const id = App.sketchId, hole = App.holeSketch === id;
  App.holeSketch = null;
  App.editor.setTool("select");
  App.selected = App.sketchId;
  App.sketchId = null;
  $("sketch").hidden = true;
  $("views").hidden = false;
  App.notify("mode");
  // A hole left without a shape is not kept; one with a shape stays a sketch.
  if (hole && App.feature(id) && !App.feature(id).entities.length) App.removeFeature(id);
};

// The application turns text into outlines with its own font engine. The page keeps them, so that
// a project opens the same on a machine without the font.
const textTimers = {};
App.requestText = (id) => {
  clearTimeout(textTimers[id]);
  textTimers[id] = setTimeout(() => {
    const e = App.sketchId && App.editor.entity(id);
    if (e) App.send({ command: "param_text", sketch: App.sketchId, entity: id, text: e.text, font: e.font || "", bold: !!e.bold, italic: !!e.italic });
  }, 150);
};
App.onText = (m) => {
  const f = App.feature(m.sketch), e = f && (f.entities || []).find((x) => x.id === m.entity);
  if (!e || e.text !== m.text) return;
  App.change(() => { e.outlines = m.outlines; e.outline_size = m.size; if (!e.font) e.font = m.font; }, "text:" + m.entity);
  App.editor.redraw();
};

// ---- Toolbar ---------------------------------------------------------------------------------

const tool = (key, label, run, on, title) => h("button", { class: "tool" + (on ? " on" : ""), title: title || label, onclick: run }, icon(key), h("span", {}, label));
const featureTool = (type) => tool(type, FEATURES[type].label, () => Tools.start(type), App.armed && App.armed.type === type);

function showMenu(anchor, items) {
  closeMenu();
  const r = anchor.getBoundingClientRect();
  const menu = h("div", { class: "menu", id: "menu", role: "menu" }, items.map((i) => i ? h("button", { role: "menuitem", onclick: () => { closeMenu(); i[1](); } }, i[0]) : h("hr")));
  document.body.append(menu);
  menu.style.top = r.bottom + 4 + "px";
  menu.style.left = Math.max(4, Math.min(r.left, innerWidth - menu.offsetWidth - 6)) + "px";
}
function closeMenu() { const m = $("menu"); if (m) m.remove(); }
document.addEventListener("pointerdown", (e) => { if (!e.target.closest(".menu")) closeMenu(); }, true);

function drawToolbar() {
  const bar = $("toolbar");
  const history = h("div", { class: "group" },
    Object.assign(tool("undo", T("undo", "Undo"), App.undo, false, T("undo", "Undo") + " (Ctrl+Z)"), { disabled: !App.canUndo() }),
    Object.assign(tool("redo", T("redo", "Redo"), App.redo, false, T("redo", "Redo") + " (Ctrl+Y)"), { disabled: !App.canRedo() }));
  if (App.sketchId) {
    const ed = App.editor, shape = (key, label) => tool(key, label, () => ed.setTool(key), ed.tool === key);
    const fromSketch = (type) => tool(type, FEATURES[type].label, () => { const s = App.sketch(); App.closeSketch(); Tools.fromSketch(type, s); });
    bar.replaceChildren(history,
      h("div", { class: "group" }, shape("select", T("t_select", "Select"))),
      h("div", { class: "group" }, ["rect", "ellipse", "polygon", "star", "slot", "gear"].map((t) => shape(t, ENTITIES[t].label)), shape("pen", T("t_pen", "Pen")), shape("text", ENTITIES.text.label), tool("svg", T("t_svg", "Import SVG"), () => $("file").click())),
      h("div", { class: "group" }, fromSketch("extrude"), fromSketch("revolve")),
      h("div", { class: "group end" }, App.holeSketch === App.sketchId ?
        [h("button", { class: "button", onclick: App.closeSketch }, T("cancel", "Cancel")), h("button", { class: "button main", onclick: Tools.makeHole }, T("make_hole", "Make the hole"))] :
        h("button", { class: "button main", onclick: App.closeSketch }, T("finish_sketch", "Finish sketch"))));
    return;
  }
  const has = App.built.bodies.length > 0;
  bar.replaceChildren(history,
    h("div", { class: "group" }, ["box", "cylinder", "cone", "sphere", "torus", "tube", "prism", "wedge", "thread"].map(featureTool)),
    h("div", { class: "group" }, ["sketch", "extrude", "revolve", "sweep", "loft"].map(featureTool)),
    h("div", { class: "group" }, ["pull", "hole", "tap", "fillet", "chamfer", "shell"].map(featureTool)),
    h("div", { class: "group" }, featureTool("move"), tool("clone", T("t_clone", "Clone"), () => Tools.start("clone"), App.armed && App.armed.type === "clone", T("clone_tip", "A copy of the object beside it, a body of its own that follows the changes of the original")), tool("distance", T("t_distance", "Distance"), Position.start, App.armed && App.armed.type === "distance", T("distance_tip", "Sets the distance between two objects, loose or attached to another one")), ["lpattern", "cpattern", "mirror", "combine", "consolidate"].map(featureTool)),
    h("div", { class: "group" }, ["twist", "bend", "taper"].map(featureTool)),
    h("div", { class: "group end" },
      h("button", { class: "button", onclick: (e) => showMenu(e.currentTarget, EXAMPLES.map((x) => [x.label, () => App.example(x)])) }, T("examples", "Examples")),
      h("button", { class: "button", onclick: (e) => showMenu(e.currentTarget, [
        [T("new_drawing", "New drawing"), () => App.load(null, true)],
        [T("open_drawing", "Open drawing…"), () => App.send({ command: "param_open" })],
        [T("save_drawing", "Save drawing…"), () => App.send({ command: "param_save", doc: App.doc })], null,
        [T("import_files", "Import objects…"), () => App.send({ command: "param_import" })], null,
        [T("export_step", "Export STEP…"), () => App.send({ command: "param_export", format: "step", doc: App.doc })],
        [T("export_stl", "Export STL…"), () => App.send({ command: "param_export", format: "stl", doc: App.doc })]]) }, T("file", "File")),
      h("button", { class: "button main", disabled: !has, title: T("to_plate_tip", "Puts the solids on the plate. Sending again updates the same objects."), onclick: () => App.send({ command: "param_commit", doc: App.doc }) }, T("to_plate", "Send to plate"))));
}

// ---- History ---------------------------------------------------------------------------------

// The features one is built on, which must stay above it.
function inputsOf(f) {
  return [f.target, f.source, f.sketch, f.path, ...(f.sketches || []), ...(f.tools || []), f.plane && f.plane.body, f.from && f.from.ref].filter(Boolean).map((id) => id.split(".")[0]);
}
function moveFeature(id, before) {
  const list = App.doc.features, from = list.findIndex((f) => f.id === id);
  let to = before ? list.findIndex((f) => f.id === before) : list.length;
  if (to > from) --to;
  if (to === from) return;
  const next = list.filter((f) => f.id !== id);
  next.splice(to, 0, list[from]);
  const place = Object.fromEntries(next.map((f, i) => [f.id, i]));
  if (next.some((f) => inputsOf(f).some((i) => place[i] > place[f.id]))) return App.toast(T("msg_order", "A feature must stay below the ones it is built on"));
  App.change((doc) => { doc.features = next; });
}
App.error = (f) => {
  const r = App.resolved.features[f.id];
  return (r && r.err && r) || App.built.errors[f.id] || null;
};
App.rename = (id) => {
  const row = document.querySelector(`.feature[data-id="${id}"] .name`), f = App.feature(id);
  if (!row) return;
  renaming = true;
  const finish = (keep) => {
    if (!renaming) return;
    renaming = false;
    const name = input.value.trim();
    if (keep && name && name !== f.name) App.change(() => { f.name = name; }); else drawHistory();
  };
  const input = h("input", { type: "text", value: f.name, onblur: () => finish(true), onkeydown: (e) => { e.stopPropagation(); if (e.key === "Enter") finish(true); if (e.key === "Escape") finish(false); } });
  row.replaceWith(input);
  input.focus();
  input.select();
};

let dragged = null, renaming = false;
function drawHistory() {
  if (renaming) return;
  const list = App.doc.features, stop = App.rollback ? list.findIndex((f) => f.id === App.rollback) : list.length;
  $("history").replaceChildren(h("h2", {}, T("history", "History")),
    ...list.length ? [] : [h("p", { class: "hint" }, T("history_empty", "Every step you draw is listed here and can be changed at any time."))],
    ...list.map((f, i) => {
      const error = App.error(f), name = FEATURES[f.type] ? f.name : String(f.name || f.type);
      return h("div", {
        class: "feature" + (f.id === App.selected ? " selected" : "") + (f.enabled === false ? " off" : "") + (i >= stop ? " after" : ""), "data-id": f.id, draggable: true, title: error ? errorText(error, f) : name,
        onclick: () => { if (App.sketchId) App.closeSketch(); App.selected = f.id; App.picks = []; App.notify("selection"); },
        ondblclick: (e) => { if (e.target.closest("button")) return; if (f.type === "sketch") App.editSketch(f.id); else App.rename(f.id); },
        ondragstart: (e) => { dragged = f.id; e.dataTransfer.effectAllowed = "move"; e.dataTransfer.setData("text/plain", f.id); },
        ondragover: (e) => { if (!dragged) return; e.preventDefault(); e.currentTarget.classList.add("drop"); },
        ondragleave: (e) => e.currentTarget.classList.remove("drop"),
        ondragend: () => { dragged = null; drawHistory(); },
        ondrop: (e) => { e.preventDefault(); const id = dragged; dragged = null; if (id && id !== f.id) moveFeature(id, f.id); drawHistory(); },
      }, icon(f.type), h("span", { class: "name" }, name), error && h("span", { class: "bad" }, "!"),
        h("button", { class: "icon", title: f.enabled === false ? T("turn_on", "Turn on") : T("turn_off", "Turn off"), onclick: (e) => { e.stopPropagation(); App.change(() => { f.enabled = f.enabled === false; }); } }, icon(f.enabled === false ? "hidden" : "eye")),
        h("button", { class: "icon", title: T("delete", "Delete"), onclick: (e) => { e.stopPropagation(); App.removeFeature(f.id); } }, icon("trash")));
    }));
}
// Below the last row: to the end.
$("history").addEventListener("dragover", (e) => { if (dragged && !e.target.closest(".feature")) e.preventDefault(); });
$("history").addEventListener("drop", (e) => { if (dragged && !e.target.closest(".feature")) { moveFeature(dragged, null); dragged = null; } });

// ---- Fields ----------------------------------------------------------------------------------

// What was typed: a number, or a formula kept as text. Accepts a decimal comma.
function parseValue(text) {
  const t = text.trim().replace(/^=\s*/, "");
  return /^[-+]?(\d+([.,]\d*)?|[.,]\d+)$/.test(t) ? parseFloat(t.replace(",", ".")) : t;
}
const shown = (v) => typeof v === "string" ? v : App.format(v);

// A number or a formula. Drag its label sideways, or use the arrow keys, to change the number.
function numberField({ label, unit = {}, get, set, value, error, key }) {
  const raw = get();
  const commit = (v, gesture = null) => { if (v === "" || v === get()) return; App.change(() => set(v), gesture); };
  const step = unit.step || 1;
  const input = h("input", {
    type: "text", value: shown(raw), class: error ? "bad" : "", "aria-label": label, spellcheck: "false", "data-key": key,
    onfocus: (e) => e.target.select(),
    onchange: (e) => { commit(parseValue(e.target.value)); App.endGesture(); },
    onkeydown: (e) => {
      if (e.key === "Enter") e.target.blur();
      if (e.key === "Escape") { e.target.value = shown(get()); e.target.blur(); }
      if (e.key !== "ArrowUp" && e.key !== "ArrowDown") return;
      const v = parseValue(e.target.value);
      if (!isNumber(v)) return;
      e.preventDefault();
      const next = round(v + (e.key === "ArrowUp" ? 1 : -1) * (e.shiftKey ? 10 : e.altKey && step !== 1 ? 0.1 : step));
      commit(next, "field:" + key);
      e.target.value = shown(next);
    },
  });
  let from = null;
  const name = h("label", {
    class: typeof raw === "number" ? "scrub" : "",
    onpointerdown: (e) => { if (typeof get() !== "number") return; from = { x: e.clientX, v: get() }; e.currentTarget.setPointerCapture(e.pointerId); },
    onpointermove: (e) => { if (!from) return; const v = round(from.v + Math.round((e.clientX - from.x) / 4) * step); commit(v, "field:" + key); input.value = shown(v); },
    onpointerup: () => { from = null; App.endGesture(); }, onpointercancel: () => { from = null; App.endGesture(); },
  }, label);
  const result = error ? h("span", { class: "result bad" }, errorText(error)) : typeof raw === "string" && isNumber(value) ? h("span", { class: "result" }, "= " + App.format(value)) : null;
  return h("div", { class: "field" }, name, input, h("span", { class: "unit" }, unit.unit || ""), result);
}
const choice = (label, options, value, set) => h("div", { class: "field" }, h("label", {}, label),
  h("select", { "aria-label": label, onchange: (e) => App.change(() => set(e.target.value)) },
    options.some((o) => o[0] === value) ? null : h("option", { value: value || "", selected: true }, "—"),
    options.map(([v, text]) => h("option", { value: v, selected: v === value }, text))));
const check = (label, value, set) => h("label", { class: "check" }, h("input", { type: "checkbox", checked: !!value, onchange: (e) => App.change(() => set(e.target.checked)) }), label);
const part = (...c) => h("div", { class: "part" }, ...c);

// ---- Variables -------------------------------------------------------------------------------

// Changes a name in every formula that uses it.
function renameVariable(doc, from, to) {
  const word = new RegExp("(?<![\\p{L}\\p{N}_])" + from.replace(/[.*+?^${}()|[\]\\]/g, "\\$&") + "(?![\\p{L}\\p{N}_])", "gu");
  const fix = (o, k) => { if (typeof o[k] === "string") o[k] = o[k].replace(word, () => to); };
  doc.vars.forEach((v) => fix(v, "expr"));
  const inParameters = (o) => Object.keys(o.p || {}).forEach((k) => fix(o.p, k));
  doc.features.forEach((f) => { inParameters(f); (f.entities || []).forEach((e) => { inParameters(e); (e.constraints || []).forEach((c) => fix(c, "v")); }); });
}

function drawVariables() {
  const doc = App.doc;
  $("variables").replaceChildren(h("h2", {}, T("variables", "Variables")),
    ...doc.vars.length ? [] : [h("p", { class: "hint" }, T("variables_empty", "Name a measure once and use it in any field, for example width / 2 + 5."))],
    ...doc.vars.map((v, i) => {
      const r = App.resolved.vars[v.name] || {};
      return h("div", { class: "var" },
        h("input", { type: "text", value: v.name, "aria-label": T("variable_name", "Variable name"), "data-key": "var-name" + i, spellcheck: "false", onchange: (e) => {
          const name = e.target.value.trim();
          if (!/^[\p{L}_][\p{L}\p{N}_]*$/u.test(name)) { e.target.value = v.name; return App.toast(T("msg_variable_name", "A name starts with a letter and has only letters, digits and _")); }
          if (doc.vars.some((o) => o !== v && o.name === name)) { e.target.value = v.name; return App.toast(T("msg_variable_taken", "There is already a variable named \"%s\"", name)); }
          App.change((d) => { renameVariable(d, v.name, name); v.name = name; });
        } }),
        h("input", { type: "text", value: shown(parseValue(String(v.expr))), class: r.err ? "bad" : "", "aria-label": v.name, "data-key": "var" + i, spellcheck: "false", onfocus: (e) => e.target.select(),
          onkeydown: (e) => {
            if (e.key === "Enter") e.target.blur();
            const n = parseValue(e.target.value);
            if ((e.key !== "ArrowUp" && e.key !== "ArrowDown") || !isNumber(n)) return;
            e.preventDefault();
            const next = round(n + (e.key === "ArrowUp" ? 1 : -1) * (e.shiftKey ? 10 : e.altKey ? 0.1 : 1));
            App.change(() => { v.expr = String(next); }, "var:" + i);
            e.target.value = shown(next);
          },
          onchange: (e) => { const expr = String(parseValue(e.target.value)); if (expr && expr !== v.expr) App.change(() => { v.expr = expr; }, "var:" + i); App.endGesture(); } }),
        h("button", { class: "icon", title: T("delete", "Delete"), onclick: () => App.change((d) => { d.vars.splice(i, 1); }) }, icon("trash")),
        r.err ? h("span", { class: "result bad" }, errorText(r)) : isNumber(parseValue(String(v.expr))) ? null : h("span", { class: "result" }, "= " + App.format(r.v)));
    }),
    h("div", { class: "row" }, h("button", { class: "button", onclick: () => {
      let n = 1;
      const base = varName(T("variable_base", "measure"));
      while (doc.vars.some((v) => v.name === base + n)) ++n;
      App.change((d) => d.vars.push({ name: base + n, expr: "10", note: "" }));
      const input = document.querySelector(`[data-key="var-name${doc.vars.length - 1}"]`);
      if (input) { input.focus(); input.select(); }
    } }, T("add_variable", "Add variable"))));
}

// ---- Properties ------------------------------------------------------------------------------

const PLANES = () => [["XY", T("plane_xy", "Top (XY)")], ["XZ", T("plane_xz", "Front (XZ)")], ["YZ", T("plane_yz", "Side (YZ)")]];
const sketches = (before) => { const i = App.doc.features.indexOf(before); return App.doc.features.slice(0, i).filter((f) => f.type === "sketch").map((f) => [f.id, f.name]); };

// Drawn once the current event is over, so the field that is getting the focus keeps it. A field being
// dragged or typed in is left alone until it is done.
let propertiesTimer = 0, focusText = false, drawingProperties = false;
function drawProperties() {
  clearTimeout(propertiesTimer);
  propertiesTimer = setTimeout(drawPropertiesNow);
}
function drawPropertiesNow() {
  const right = $("right"), active = document.activeElement;
  if (listOpen || right.querySelector(".scrub:active") || (right.contains(active) && /^(INPUT|TEXTAREA)$/.test(active.tagName) && active.type !== "checkbox" && active.value !== active.defaultValue)) return;
  const focus = document.activeElement && right.contains(document.activeElement) ? document.activeElement.dataset.key : null;
  const range = focus && "selectionStart" in active ? [active.selectionStart, active.selectionEnd] : null;
  drawingProperties = true;
  right.replaceChildren(...(App.sketchId ? sketchProperties() : featureProperties()).flat().filter(Boolean));
  const again = focus && right.querySelector(`[data-key="${focus}"]`);
  if (again) again.focus();
  if (again && range && range[0] !== null) again.setSelectionRange(...range);
  const text = focusText && $("text");
  focusText = false;
  if (text) { text.focus(); text.select(); }
  drawingProperties = false;
}
// Redrawing would take an open list away from under the mouse. There is no event for closing one
// without a choice, so it counts as open until something else happens in the panel.
let listOpen = false;
$("right").addEventListener("pointerdown", (e) => { listOpen = !!e.target.closest("select"); }, true);
for (const type of ["change", "keydown", "focusout"]) $("right").addEventListener(type, () => { listOpen = false; }, true);
$("right").addEventListener("focusout", () => { if (!drawingProperties) drawProperties(); });
$("right").addEventListener("pointerup", drawProperties);

function featureProperties() {
  const f = App.feature(App.selected);
  if (!f) return bodiesSummary();
  const spec = FEATURES[f.type], error = App.error(f);
  if (!spec) return [h("div", { class: "title" }, f.name), h("div", { class: "error" }, errorText({ err: "unknown_type", detail: f.type }))];
  const report = App.resolved.features[f.id] || {};
  const field = ([key, label, , unit]) => numberField({ label, unit, key, get: () => f.p[key] ?? 0, set: (v) => { f.p[key] = v; }, value: App.value(f, key), error: report.field === key ? report : null });
  const bodies = App.bodiesBefore(f.id).map((b) => [b.id, b.name]);
  const hide = (key) =>
    (f.type === "hole" && ((["d2", "depth2"].includes(key) && (f.style || "simple") === "simple") || (key === "depth2" && f.style === "csink") || (key === "depth" && f.through !== false))) ||
    (f.type === "extrude" && key === "h" && f.through && f.op !== "new") ||
    (f.type === "tap" && key === "d" && f.start === "wall") ||
    (f.type === "thread" && ((key === "c" && f.kind !== "internal") || (["hd", "hh"].includes(key) && (f.kind === "internal" || f.head === "none")) || (key === "crest" && f.kind === "internal" && f.p.crest === undefined)));
  const out = [h("div", { class: "title" }, icon(f.type), h("input", { type: "text", value: f.name, "aria-label": T("name", "Name"), "data-key": "name", onchange: (e) => { const v = e.target.value.trim(); if (v) App.change(() => { f.name = v; }); } }))];
  if (error && !report.field) out.push(h("div", { class: "error", role: "alert" }, errorText(error, f)));

  if (f.type === "sketch") {
    out.push(h("div", { class: "row" }, h("button", { class: "button main", onclick: () => App.editSketch(f.id) }, T("edit_sketch", "Edit sketch")), ["extrude", "revolve"].map((t) => h("button", { class: "button", onclick: () => Tools.fromSketch(t, f) }, FEATURES[t].label))));
    if (f.plane.body) out.push(h("p", { class: "hint" }, T("sketch_on", "On a face of \"%s\"", App.bodyName(f.plane.body))));
    else out.push(choice(T("plane", "Plane"), PLANES(), f.plane.base, (v) => { f.plane = { base: v }; }));
  }
  if (["extrude", "revolve", "sweep"].includes(f.type)) out.push(choice(FEATURES.sketch.label, sketches(f), f.sketch, (v) => { f.sketch = v; }));
  if (f.type === "extrude") {
    out.push(choice(T("direction", "Direction"), [["up", T("dir_up", "Forward")], ["down", T("dir_down", "Backward")], ["both", T("dir_both", "Both sides")]], f.dir, (v) => { f.dir = v; }));
    if (f.op !== "new") out.push(check(T("through_all", "Through everything"), f.through, (v) => { f.through = v; }));
  }
  if (f.type === "revolve") out.push(choice(T("axis", "Axis"), [["x", T("axis_x", "X of the sketch")], ["y", T("axis_y", "Y of the sketch")]], f.axis, (v) => { f.axis = v; }));
  if (f.type === "sweep") out.push(choice(T("along", "Along"), sketches(f), f.path, (v) => { f.path = v; }));
  if (f.type === "loft") {
    const list = f.sketches || [];
    out.push(h("p", { class: "hint" }, T("loft_hint", "Sections, joined in the order they are ticked")), sketches(f).map(([id, name]) => check((list.includes(id) ? list.indexOf(id) + 1 + ". " : "") + name, list.includes(id), (on) => { f.sketches = on ? [...list, id] : list.filter((x) => x !== id); })));
    out.push(check(T("straight_sides", "Straight sides"), f.ruled, (v) => { f.ruled = v; }));
  }
  if (f.type === "hole") {
    out.push(choice(T("style", "Style"), [["simple", T("hole_simple", "Simple")], ["cbore", T("hole_cbore", "Counterbore")], ["csink", T("hole_csink", "Countersink")]], f.style || "simple", (v) => {
      f.style = v;
      const d = App.value(f, "d");
      if (v !== "simple" && App.value(f, "d2") <= d) f.p.d2 = isNumber(f.p.d) ? round(2 * d) : `2 * (${f.p.d})`;
    }));
    out.push(check(T("through_all", "Through everything"), f.through !== false, (v) => { f.through = v; }));
  }
  if (f.type === "thread" && f.kind !== "internal") out.push(choice(T("head", "Head"), [["hex", T("head_hex", "Hexagonal")], ["round", T("head_round", "Round")], ["none", T("head_none", "No head")]], f.head || "hex", (v) => { f.head = v; }));
  if (f.type === "tap") {
    const fits = (App.built.threads || {})[f.id];
    out.push(choice(T("tap_start", "Thread"), [["screw", T("tap_screw", "For a screw of this diameter (round holes)")], ["wall", T("tap_wall", "From the walls of the hole")]], f.start || "screw", (v) => { f.start = v; }));
    out.push(h("p", { class: "hint" }, T("tap_hint", "Cut along the whole hole, with the clearance to leave room for the screw. From the walls, it starts where they come nearest to the middle, such as the teeth of a gear, and the depth cuts into them.")));
    if (fits) out.push(h("p", { class: "hint" }, T("tap_fits", "A screw of %s mm fits it", App.format(round(fits, 2)))));
    out.push(h("div", { class: "row" }, h("button", { class: "button", title: T("usual_measures_tip", "The coarse ISO pitch for the diameter, and a profile that prints well"),
      onclick: () => App.change(() => { const m = threadMeasures(fits || App.value(f, "d")); if (f.start === "wall") delete m.d; Object.assign(f.p, m); }) }, T("usual_measures", "Usual measures"))));
  }
  if (f.type === "thread" || f.type === "tap") out.push(h("p", { class: "hint" }, T("thread_hint", "The pitch is the distance from one thread to the next. The thickness is measured at the root of the thread and the tip width at its edge: a wider tip keeps a deep thread from coming to an edge.")));
  if (["lpattern", "cpattern", "mirror"].includes(f.type)) {
    const i = App.doc.features.indexOf(f), options = App.doc.features.slice(0, i).filter((x) => (FEATURES[x.type] || {}).solid || x.type === "hole" || makesBody(x)).map((x) => [x.id, x.name]);
    out.push(choice(T("repeat_what", "Repeat"), options, f.source, (v) => { f.source = v; }));
  }
  if (f.type === "cpattern") out.push(choice(T("axis", "Axis"), [["x", "X"], ["y", "Y"], ["z", "Z"]], f.axis, (v) => { f.axis = v; }));
  if (f.type === "mirror") out.push(choice(T("plane", "Plane"), PLANES(), f.plane, (v) => { f.plane = v; }));
  if (f.type === "move" || f.type === "consolidate" || spec.modifier) out.push(choice(T("body", "Body"), bodies, f.target, (v) => { f.target = v; }));
  if (f.type === "consolidate") out.push(h("p", { class: "hint" }, T("consolidate_hint", "Faces that lie on one plane or surface become one, and so do edges on one line: a joint or weld leaves no seam, and a wall pulled later moves whole.")));
  if (f.type === "combine") {
    out.push(choice(T("keep_body", "Keep"), bodies, f.target, (v) => { f.target = v; f.tools = f.tools.filter((t) => t !== v); }));
    out.push(choice(T("operation", "Operation"), [["add", T("op_join", "Join")], ["cut", T("op_subtract", "Subtract")], ["intersect", T("op_common", "Common part")]], f.op, (v) => { f.op = v; }));
    out.push(h("p", { class: "hint" }, T("combine_with", "With")), bodies.filter(([id]) => id !== f.target).map(([id, name]) => check(name, f.tools.includes(id), (on) => { f.tools = on ? [...f.tools, id] : f.tools.filter((t) => t !== id); })));
    out.push(check(T("keep_tools", "Keep the other bodies too"), f.keep, (v) => { f.keep = v; }));
    if (f.op === "add") out.push(unifyCheck(f));
  }
  if (spec.refs) {
    const n = spec.refs === "face" ? 1 : (f[spec.refs] || []).length;
    if (spec.refs === "edges") out.push(check(T("all_edges", "All edges"), f.all, (v) => { f.all = v; }));
    if (!f.all) out.push(h("div", { class: "row" }, h("button", { class: "button", onclick: () => Tools.repick(f) }, spec.refs === "edges" ? T("pick_edges", "Pick edges (%s)", n) : spec.refs === "faces" ? T("pick_faces", "Pick faces (%s)", n) : T("pick_face", "Pick another face"))));
  }

  if (f.type === "pull") out.push(pullPart(f));
  if (f.type === "mesh" && (f.op || "new") === "new" && !App.users(f.id).length)
    out.push(h("div", { class: "row" }, h("button", { class: "button", title: T("separate_tip", "Each hole and each part on a flat face becomes a step of its own, to select, move or change"), onclick: () => App.separate(f) }, T("separate_parts", "Separate holes and parts"))));

  const placing = PLACE.map(([key]) => key);
  out.push(...spec.p.filter(([key]) => !hide(key) && !placing.includes(key)).map(field));
  if (["lpattern", "cpattern", "mirror"].includes(f.type)) out.push(check(T("separate", "Copies are separate bodies"), f.separate, (v) => { f.separate = v; }));
  if (f.type === "move") out.push(check(T("make_copy", "Move a copy"), f.copy, (v) => { f.copy = v; }));
  out.push(sizePart(f));
  if (Position.has(f)) out.push(positionPart(f, field));
  if (spec.solid) {
    const op = choice(T("operation", "Operation"), [["new", T("op_new", "New body")], ["add", T("op_join", "Join")], ["cut", T("op_subtract", "Subtract")], ["intersect", T("op_common", "Common part")]], f.op || "new", (v) => {
      const before = f.target;
      f.op = v;
      if (v === "add" && f.unify === undefined) f.unify = true;
      if (v === "new") delete f.target;
      else if (!bodies.some(([id]) => id === f.target)) f.target = (bodies[bodies.length - 1] || [])[0];
      if (f.target !== before) Position.attach(f, before);
    });
    out.push(part(op, (f.op || "new") !== "new" && choice(T("body", "Body"), bodies, f.target, (v) => { const before = f.target; f.target = v; Position.attach(f, before); }), f.op === "add" && unifyCheck(f)));
  }
  if (spec.modifier) out.push(h("p", { class: "hint" }, T("modifier_hint", "Reshapes the finished body. Keep it below the solid features in the history.")));
  return out;
}

const unifyCheck = (f) => h("div", { title: T("unify_tip", "Merges the faces that end up on one plane, so that the joint leaves no seam") }, check(T("unify", "Consolidate the joint"), f.unify, (v) => { f.unify = v; }));

// The measure along each axis of the bed that makes each side of a primitive, when it is not turned.
const NATIVE_SIZE = { box: ["l", "w", "h"], wedge: ["l", "w", "h"], cylinder: ["d", "d", "h"], tube: ["d", "d", "h"], sphere: ["d", "d", "d"], cone: [null, null, "h"], prism: [null, null, "h"] };

// The size of what the feature made, along the axes of the bed, and its scale. A size typed in changes the
// measure that makes that side, or else scales: a mesh along that axis alone, anything else as a whole.
function sizePart(f) {
  const spec = FEATURES[f.type], at = Position.placed(f);
  if (!at || !(spec.solid || f.type === "move") || (f.through && f.op !== "new")) return null;
  const size = AXES.map((_, i) => round(at.max[i] - at.min[i], 3));
  const number = (key, usual) => (f.p[key] === undefined ? usual : App.value(f, key));
  const scale = number("s", 100), turned = ["rx", "ry", "rz"].some((k) => round(App.value(f, k)) % 360 !== 0);
  const own = { s: scale, sx: number("sx", 100), sy: number("sy", 100), sz: number("sz", 100) }; // as it is drawn now, for a drag
  const native = !turned && (f.op || "new") !== "intersect" ? NATIVE_SIZE[f.type] || [] : [];
  const set = (i, v) => {
    if (!isNumber(v) || v <= 0 || size[i] <= 0) return;
    const key = native[i];
    if (key) f.p[key] = round(v * 100 / scale, 3);
    else if (f.type === "mesh" && !turned) f.p["s" + AXES[i]] = round(own["s" + AXES[i]] * v / size[i], 4);
    else f.p.s = round(own.s * v / size[i], 4);
  };
  const labels = [T("p_size_x", "Width (X)"), T("p_size_y", "Depth (Y)"), T("p_size_z", "Height (Z)")];
  const out = [h("h2", {}, T("size", "Size")), ...labels.map((label, i) => numberField({ label, unit: LEN, key: "size" + i, get: () => size[i], set: (v) => set(i, v), value: size[i] }))];
  if (f.type !== "mesh" && f.type !== "move")
    out.push(numberField({ label: T("p_scale", "Scale"), unit: PCT, key: "s", get: () => f.p.s ?? 100, set: (v) => { f.p.s = v; }, value: scale }));
  if (f.type === "mesh" && ["sx", "sy", "sz"].some((k) => f.p[k] !== undefined && f.p[k] !== 100))
    out.push(h("div", { class: "row" }, h("button", { class: "button", onclick: () => App.change(() => { delete f.p.sx; delete f.p.sy; delete f.p.sz; }) }, T("keep_proportions", "Same scale on every axis"))));
  if (!native.some(Boolean)) out.push(h("p", { class: "hint" }, f.type === "mesh" && !turned ? T("size_mesh_hint", "Each size stretches the object along that axis alone.") : T("size_hint", "A size scales the whole object, keeping its proportions.")));
  return part(...out);
}

// What goes along with a pulled face: up to each depth where the body can be made longer.
function pullPart(f) {
  const now = (App.built.pulled || {})[f.id], depths = now ? now.straight.filter(([from]) => from >= 0.2).slice(0, 20) : [];
  const moves = (from) => T("pull_depth", "The face and what is up to %s mm behind it", App.format(round(from, 2)));
  const chosen = f.moves === "depth" ? depths.findIndex(([from]) => Math.abs(from - (now || {}).depth) < 1e-3) : -1;
  return h("div", {}, choice(T("pull_moves", "What moves"), [["auto", T("pull_auto", "Automatic")], ["face", T("pull_face", "Only the face")], ...depths.map(([from], i) => [String(i), moves(from)])],
    f.moves === "depth" ? String(chosen) : f.moves || "auto", (v) => {
      delete f.p.depth;
      if (v === "auto") delete f.moves;
      else if (v === "face") f.moves = v;
      else { f.moves = "depth"; f.p.depth = round((depths[v][0] + depths[v][1]) / 2); }
    }),
    !f.moves && now ? h("p", { class: "hint" }, now.depth > 1e-3 ? moves(now.depth) : T("pull_face", "Only the face")) : null);
}

// Only what can change is shown: the axes it can move along and the turns that make a difference.
function positionPart(f, field) {
  const spec = FEATURES[f.type], turns = spec.place || f.type === "move", own = { hole: T("ref_face", "Middle of the face"), move: T("ref_still", "Where it was") }[f.type] || (spec.place ? T("ref_bed", "Bed") : T("ref_sketch", "Where it was drawn"));
  const options = [["", own], ...Position.references(f).map((o) => [o.id, o.name])];
  if (f.from && !options.some(([id]) => id === f.from.ref) && Position.box(f.from.ref)) options.push([f.from.ref, App.bodyName(f.from.ref)]); // a copy of a pattern
  const out = [h("h2", {}, T("placement", "Position")), choice(T("position_from", "Measured from"), options, f.from ? f.from.ref : "", (v) => Position.setReference(f, v))];
  const at = Position.placed(f);
  if (f.from && at) out.push(h("p", { class: "hint" }, T("at_on_bed", "On the bed at %s", AXES.map((axis, i) => axis.toUpperCase() + " " + App.format(round(at.at[i], 2))).join("  ·  ") + " mm")));
  if (f.from)
    for (const axis of Position.axes(f)) out.push(h("div", { class: "side" }, choice(axis.toUpperCase(), SIDES[axis], Position.side(f, axis), (v) => Position.setSide(f, axis, v))), field([axis, T("p_distance", "Distance"), 0, LEN]));
  else if (f.type === "hole") out.push(...spec.p.filter(([key]) => AXES.includes(key)).map(field));
  else if (turns) out.push(...PLACE.filter(([key]) => AXES.includes(key)).map(field));
  if (turns) {
    const still = { sphere: ["rx", "ry", "rz"], cylinder: ["rz"], cone: ["rz"], torus: ["rz"], tube: ["rz"], thread: f.head === "round" || f.kind === "internal" ? ["rz"] : [] }[f.type] || [];
    const upright = !App.value(f, "rx") && !App.value(f, "ry");
    out.push(...PLACE.filter(([key]) => !AXES.includes(key) && (f.p[key] || !still.includes(key) || (key === "rz" && !upright))).map(field));
  }
  return part(...out);
}

function bodiesSummary() {
  const bodies = App.built.bodies;
  if (!bodies.length) return [h("p", { class: "hint" }, T("nothing_selected", "Select something to see its measures."))];
  return [h("h2", {}, T("bodies", "Bodies")), h("table", {}, bodies.map((b) => h("tr", {}, h("td", {}, App.bodyName(b.id)),
    h("td", {}, [0, 1, 2].map((i) => App.format(round(b.max[i] - b.min[i], 2))).join(" × ") + " mm", h("br"), App.format(round(b.volume / 1000, 2)) + " cm³")))),
    h("p", { class: "hint" }, T("select_hint", "Click a face to edit the feature that made it. Ctrl+click picks several faces or edges."))];
}

function sketchProperties() {
  const ed = App.editor, ids = ed.selected, e = ids.length === 1 && ed.entity(ids[0]);
  const report = ((App.resolved.features[App.sketchId] || {}).entities || {});
  const tip = (text) => h("p", { class: "hint" }, text);
  if (!ids.length) {
    const error = App.error(App.sketch());
    return [h("h2", {}, App.sketch().name), error && error.err !== "sketch_empty" && h("div", { class: "error" }, errorText(error)),
      tip(ed.tool === "pen" ? T("tip_pen", "Click for corners, drag for curves. Click the first point to close, double-click to end an open line.") : ed.tool === "select" ? T("tip_select", "Choose a shape above and drag on the page. Overlapping shapes cut holes in each other.") : T("tip_shape", "Drag to draw. Ctrl keeps the proportions, Shift draws from the centre, Alt ignores snapping.")),
      tip(T("tip_nav", "Wheel zooms, right button pans."))];
  }
  const align = part(h("h2", {}, ids.length > 1 ? T("align_last", "Align with the last one selected") : T("align_origin", "Align with the origin")), h("div", { class: "row" },
    [["left", T("align_left", "Left")], ["center", T("align_center", "Center")], ["right", T("align_right", "Right")], ["top", T("align_top", "Top")], ["middle", T("align_middle", "Middle")], ["bottom", T("align_bottom", "Bottom")]].map(([how, label]) => h("button", { class: "button", onclick: () => ed.align(how) }, label))));
  const remove = h("div", { class: "row" }, h("button", { class: "button", onclick: () => { ed.copySelected(); ed.paste(); } }, T("duplicate", "Duplicate")), h("button", { class: "button", onclick: () => ed.removeSelected() }, T("delete", "Delete")));
  if (!e) return [h("h2", {}, T("shapes_selected", "Shapes selected: %s", ids.length)), align, remove];

  const r = report[e.id] || {};
  const field = ([key, label, , unit]) => numberField({ label, unit, key: e.id + key, get: () => e.p[key] ?? 0, set: (v) => { e.p[key] = v; }, value: ed.v(e, key), error: r.field === key ? r : null });
  const out = [h("div", { class: "title" }, icon(e.type), h("h2", {}, ENTITIES[e.type].label))];
  if (r.err && !r.field) out.push(h("div", { class: "error", role: "alert" }, errorText(r)));
  if (e.type === "text") {
    const ask = (change) => { App.change(change, "text:" + e.id); App.requestText(e.id); };
    out.push(h("textarea", { id: "text", "aria-label": ENTITIES.text.label, "data-key": "text", oninput: (ev) => ask(() => { e.text = ev.target.value; }), onblur: App.endGesture }, e.text || ""));
    out.push(h("div", { class: "field" }, h("label", {}, T("font", "Font")), h("select", { "aria-label": T("font", "Font"), onchange: (ev) => ask(() => { e.font = ev.target.value; }) },
      [...new Set([e.font || "", ...(App.fonts || [])])].filter(Boolean).map((name) => h("option", { value: name, selected: name === e.font }, name)))));
    out.push(h("div", { class: "row" }, [["bold", T("bold", "Bold")], ["italic", T("italic", "Italic")]].map(([k, label]) => h("label", { class: "check" }, h("input", { type: "checkbox", checked: !!e[k], onchange: (ev) => ask(() => { e[k] = ev.target.checked; }) }), label))));
  }
  out.push(...ENTITIES[e.type].p.map(field));
  if (e.type === "path") out.push(...pathProperties(ed, e, r));
  out.push(part([["x", "X", 0, LEN], ["y", "Y", 0, LEN], ["rot", T("p_rotation", "Rotation"), 0, DEG]].map(field)));
  if (e.type !== "path" || e.closed)
    out.push(choice(T("area", "Area"), [["auto", T("mode_auto", "Automatic")], ["add", T("mode_add", "Always filled")], ["cut", T("mode_cut", "Always a hole")]], e.mode || "auto", (v) => { e.mode = v; }));
  if (!["path", "text", "gear"].includes(e.type)) out.push(h("div", { class: "row" }, h("button", { class: "button", onclick: () => ed.toCurves() }, T("to_curves", "Convert to curve"))));
  out.push(align, remove);
  return out;
}

function pathProperties(ed, e, report) {
  const out = [], editing = ed.node && ed.node.entity === e.id;
  out.push(h("div", { class: "row" }, h("button", { class: "button" + (editing ? " on" : ""), onclick: () => { ed.node = editing ? null : { entity: e.id, nodes: [], segments: [] }; ed.redraw(); App.notify("sketch"); } }, T("edit_nodes", "Edit nodes"))));
  if (e.nodes.length > 2) out.push(check(T("closed", "Closed"), e.closed, (v) => { e.closed = v; }));
  if (editing) {
    const s = ed.node.segments, n = ed.node.nodes;
    const b = (type, label, on) => h("button", { class: "button", disabled: !on, onclick: () => ed.constrain(type) }, label);
    out.push(h("p", { class: "hint" }, T("tip_nodes", "Drag the nodes. Click a side to fix its measure or direction; double-click it to add a node. Shift selects several.")),
      h("div", { class: "row" }, b("len", T("c_len", "Length"), s.length), b("h", T("c_h", "Horizontal"), s.length), b("v", T("c_v", "Vertical"), s.length), b("equal", T("c_equal", "Equal"), s.length > 1), b("par", T("c_par", "Parallel"), s.length > 1), b("perp", T("c_perp", "Perpendicular"), s.length > 1), b("angle", T("c_angle", "Angle"), s.length === 2), b("fix", T("c_fix", "Fix node"), n.length)),
      h("div", { class: "row" }, h("button", { class: "button", disabled: !s.length, onclick: () => ed.bendSegments(true) }, T("make_curve", "Curve side")), h("button", { class: "button", disabled: !s.length, onclick: () => ed.bendSegments(false) }, T("make_line", "Straighten side"))));
  }
  const list = e.constraints || [];
  if (list.length) {
    const names = { len: T("c_len", "Length"), h: T("c_h", "Horizontal"), v: T("c_v", "Vertical"), equal: T("c_equal", "Equal"), par: T("c_par", "Parallel"), perp: T("c_perp", "Perpendicular"), angle: T("c_angle", "Angle"), fix: T("c_fix", "Fix node") };
    const side = (id) => e.nodes.findIndex((n) => n.id === id) + 1;
    out.push(part(h("h2", {}, T("constraints", "Constraints")),
      isNumber(report.dof) && !report.err && h("p", { class: "hint" }, report.dof ? T("dof", "Free movements left: %s", report.dof) : T("fully_defined", "Fully defined")),
      list.map((c, i) => h("div", { class: "constraint" + ((report.bad || []).includes(i) ? " bad" : "") }, h("span", {}, names[c.type] + " " + [c.a, c.b].filter(Boolean).map(side).join("–")),
        "v" in c && h("input", { type: "text", value: shown(c.v), "data-key": e.id + "c" + i, "aria-label": names[c.type], onfocus: (ev) => ev.target.select(), onkeydown: (ev) => { if (ev.key === "Enter") ev.target.blur(); }, onchange: (ev) => { const v = parseValue(ev.target.value); if (v !== "") App.change(() => { c.v = v; }); } }),
        h("button", { class: "icon", title: T("delete", "Delete"), onclick: () => App.change(() => { e.constraints.splice(i, 1); }) }, icon("close"))))));
  }
  return out;
}

// ---- Over the viewport -----------------------------------------------------------------------

function drawBanner() {
  const a = App.armed, banner = $("banner");
  banner.hidden = !a;
  if (!a) return;
  const n = App.picks.length;
  banner.replaceChildren(h("span", {}, a.hint),
    ...(a.shaped ? [h("button", { class: "button", title: T("screw_hole_tip", "A round hole, also with a counterbore or countersink for the head of a screw"), onclick: Tools.roundHole }, T("screw_hole", "Hole for a screw"))] : []),
    ...(a.pick === "plane" ? PLANES().map(([base, label]) => h("button", { class: "button", onclick: () => Tools.newSketch({ base }) }, label)) : []),
    ...(a.done && !a.single ? [h("button", { class: "button main", disabled: n < (a.min ?? 1), onclick: Tools.confirm }, n ? T("apply_n", "Apply (%s)", n) : T("apply", "Apply"))] : []),
    h("button", { class: "button", onclick: Tools.cancel }, T("cancel", "Cancel")));
}

function drawWelcome() {
  const el = $("welcome");
  el.hidden = App.doc.features.length > 0 || !!App.armed || !!App.sketchId;
  if (el.hidden) return;
  el.replaceChildren(h("h2", {}, T("welcome", "Draw your first part")), h("p", {}, T("welcome_text", "Start from a solid, from a sketch, or from a ready-made part whose measures you can change.")),
    h("div", { class: "row" }, ["box", "cylinder", "sketch"].map((t) => h("button", { class: "button main", onclick: () => Tools.start(t) }, FEATURES[t].label)), EXAMPLES.map((x) => h("button", { class: "button", onclick: () => App.example(x) }, x.label))));
}

function refreshView() {
  const view = App.view, f = App.feature(App.selected);
  const marks = [...App.picks];
  if (f && !App.armed && (!marks.length || (f.target && f.target === marks[0].body)))
    for (const b of view.bodies) b.faces.forEach((face) => { if (face.ref.startsWith(f.id + ".")) marks.push({ kind: "face", body: b.id, ref: face.ref, soft: true }); });
  view.lines = [];
  for (const [id, s] of Object.entries(App.built.sketches)) {
    const own = App.feature(id);
    if (!own || (id !== App.selected && App.users(id).length)) continue;
    for (const c of s.curves) view.lines.push({ points: decode(c, Float32Array), color: id === App.selected ? [0, 0.59, 0.53, 1] : [0.45, 0.5, 0.52, 1], width: 2.4 });
  }
  view.setMarks(marks);
  Tools.refreshOverlay();
}

// ---- Keyboard --------------------------------------------------------------------------------

document.addEventListener("keydown", (e) => {
  const typing = /^(INPUT|TEXTAREA|SELECT)$/.test(e.target.tagName) && e.target.type !== "checkbox", ctrl = e.ctrlKey || e.metaKey, key = e.key.toLowerCase();
  if (ctrl && key === "s") { e.preventDefault(); if (typing) e.target.blur(); return App.send({ command: "param_save_project" }); }
  if (typing) return;
  const ed = App.editor, sketching = !!App.sketchId;
  const run = (f) => { e.preventDefault(); f(); };
  if (ctrl && key === "z") return run(e.shiftKey ? App.redo : App.undo);
  if (ctrl && key === "y") return run(App.redo);
  if (key === "escape") return run(() => {
    if ($("menu")) return closeMenu();
    if (App.armed) return Tools.cancel();
    if (sketching) { if (ed.pen) ed.endPen(); else if (ed.tool !== "select") ed.setTool("select"); else if (ed.node) { ed.node = null; ed.select(ed.selected); } else if (ed.selected.length) ed.select([]); return; }
    App.selected = null; App.picks = []; App.notify("selection");
  });
  if (key === "enter" && !e.target.closest("button")) return run(() => { if (App.armed) Tools.confirm(); else if (ed.pen) ed.endPen(); });
  if (key === "delete" || key === "backspace") return run(() => { if (sketching) ed.removeSelected(); else if (App.selected) App.removeFeature(App.selected); });
  if (key === "f2" && App.selected && !sketching) return run(() => App.rename(App.selected));
  if (key === "f" && !ctrl) return run(() => sketching ? ed.fit() : fit());
  if (!sketching) return;
  if (ctrl && key === "a") return run(() => ed.select(App.sketch().entities.map((x) => x.id)));
  if (ctrl && key === "c") return run(() => ed.copySelected());
  if (ctrl && key === "v") return run(() => ed.paste());
  if (ctrl && key === "d") return run(() => { ed.copySelected(); ed.paste(); });
  const arrow = { arrowleft: [-1, 0], arrowright: [1, 0], arrowup: [0, 1], arrowdown: [0, -1] }[key];
  if (arrow) return run(() => { const s = e.shiftKey ? 10 : e.altKey ? 0.1 : 1; ed.nudge(arrow[0] * s, arrow[1] * s); });
});
document.addEventListener("keyup", (e) => { if (e.key.startsWith("Arrow")) App.endGesture(); });

// ---- Start -----------------------------------------------------------------------------------

const fit = () => { App.view.fit(); Tools.refreshOverlay(); };
App.doc = App.emptyDoc();
App.view = new View3D($("view"));
App.editor = new SketchEditor($("sketch"));
bindViewport($("view"), App.view);
if (!App.view.gl) App.toast(T("msg_webgl", "This computer cannot show 3D graphics in this page"), true);

$("views").replaceChildren(...[[T("view_fit", "Fit"), fit], [T("view_3d", "3D"), () => App.view.look(-55, 28)], [T("view_top", "Top"), () => App.view.look(-90, 89.9)], [T("view_front", "Front"), () => App.view.look(-90, 0)], [T("view_side", "Side"), () => App.view.look(0, 0)]]
  .map(([label, run]) => h("button", { class: "button", onclick: () => { run(); Tools.refreshOverlay(); } }, label)));
$("file").addEventListener("change", async (e) => {
  const file = e.target.files[0];
  e.target.value = "";
  if (!file || !App.sketchId) return;
  const paths = pathsFromSvg(await file.text());
  if (!paths.length) return App.toast(T("msg_svg_empty", "This file has no outlines that can be used"), true);
  const ids = [];
  App.change(() => paths.forEach((p) => {
    const id = App.newId("e");
    ids.push(id);
    App.sketch().entities.push({ id, type: "path", closed: p.closed, mode: "auto", p: { x: 0, y: 0, rot: 0 }, nodes: p.nodes.map((n) => ({ id: App.newId("n"), ...n })), constraints: [] });
  }));
  App.editor.setTool("select");
  App.editor.select(ids);
  App.editor.fit();
});

const redrawPanels = () => { drawToolbar(); drawHistory(); drawProperties(); drawWelcome(); drawBanner(); };
// Rebuilding a panel under a drag or an open field would take it away from the user.
const editingVariables = () => $("variables").contains(document.activeElement) && document.activeElement.tagName === "INPUT";
App.listen((what) => {
  switch (what) {
  case "doc":
    $("sketch").hidden = !App.sketchId;
    $("views").hidden = !!App.sketchId;
    redrawPanels();
    if (!editingVariables()) drawVariables();
    App.editor.redraw();
    break;
  case "resolved":
    drawProperties();
    if (!editingVariables()) drawVariables();
    drawHistory();
    App.editor.redraw();
    if (!App.sketchId) Tools.refreshOverlay();
    break;
  case "built":
    App.view.setBodies(App.built.bodies);
    if (App.fitNext) { App.fitNext = false; App.view.fit(); }
    drawToolbar(); drawHistory();
    drawProperties();
    refreshView();
    App.editor.redraw();
    if (!Tools.handle) App.status("");
    break;
  case "busy":
    if (!Tools.handle && !Tools.draw) App.status(T("computing", "Computing…"));
    break;
  case "selection": case "armed": case "mode":
    redrawPanels();
    refreshView();
    if (what === "mode") $("coords").textContent = "";
    break;
  case "sketch":
    drawToolbar(); drawProperties();
    break;
  case "cursor": $("coords").textContent = "X " + App.format(App.editor.cursor[0]) + "   Y " + App.format(App.editor.cursor[1]) + " mm"; break;
  case "focus-text": focusText = true; drawProperties(); break;
  case "fonts": drawProperties(); break;
  case "bed": if (App.view.gl) { App.view.buildGrid(); App.view.redraw(); } break;
  }
});
$("variables").addEventListener("focusout", () => setTimeout(() => { if (!editingVariables()) drawVariables(); }));
matchMedia("(prefers-color-scheme: dark)").addEventListener("change", () => { App.view.redraw(); App.editor.redraw(); });

App.notify("doc");
App.view.fit();
App.send({ command: "param_ready" });

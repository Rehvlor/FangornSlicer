# Fangorn CAD Design tab — High Level Design

## Purpose and scope

Fangorn CAD Design draws 3D parts from measures that stay editable. It is a program of its own, installed
apart from FangornSlicer, and it also works alone, writing STL, 3MF and STEP. When it is installed, FangornSlicer has a
tab for it next to the Project tab, in builds with `SLIC3R_CAD`, and the tab connects the program to the project and
the plate. On Windows the program's window is shown inside the tab. On Linux and macOS, where a window cannot live in
that of another program (Wayland and macOS have no way to do it), it stays a window of its own, and the tab has a
button that brings it to the front. Without it the tab and the *Open in Fangorn CAD
Design* menu item are not there. In the code and the files the tab is called *parametric*.

FangornSlicer holds none of the drawing: no geometry kernel, no page. It keeps the drawing in the project, puts
the solids the program sends on the plate, and sends it objects of the plate. The program is not part of
FangornSlicer's source and is not linked to it: the two are separate processes that exchange messages.

It is separate from the [Design tab](design-tab.md), an experimental CAD environment behind a preference.

## Parts

| Part | Where | Does |
|---|---|---|
| Panel | `src/slic3r/GUI/CAD/ParametricPanel` | Finds the program, starts it in the tab, keeps the drawing in the project, places solids on the plate and takes objects from it |
| Link | `src/slic3r/GUI/CAD/FangornCadLink` | The process, and two named pipes or a Unix socket |
| Program | Fangorn CAD Design, installed apart | Owns the drawing: editing, geometry, undo, files |

The installer of the program writes its folder to `Software\Fangorn\CAD Design\InstallPath`, for the user
(`HKEY_CURRENT_USER`) or for everyone (`HKEY_LOCAL_MACHINE`); the panel looks there for `FangornCAD.exe`. On
Linux and macOS there is no installer: each time the program starts on its own it writes the path of its AppImage or
executable, in one line, to `~/.config/Fangorn/cad-design.path` (`$XDG_CONFIG_HOME` if set) or
`~/Library/Application Support/Fangorn/cad-design.path`, so it has to be opened once before the tab shows up; on macOS
the panel also looks in `/Applications` and `~/Applications`. FangornSlicer as a Flatpak cannot start programs of the
system and never has the tab.

The
program is started the first time the tab is shown, not with FangornSlicer, and it is asked to end, and ended if it
does not, when FangornSlicer closes. If it ends on its own the panel says so and offers to open it again; the drawing
is still in the project.

## Link

The panel creates two pipes, `\\.\pipe\orca-fangorn-cad-<pid>-<n>-to-cad` and `...-from-cad`, and starts
`FangornCAD.exe --host orca-fangorn-cad-<pid>-<n> --parent <window>`, the window being the panel's. The program
makes its own window a child of it, without a frame. On Linux and macOS the panel listens on one Unix stream socket,
`link` in a new folder of the temporary folder that only the user can enter, and starts the program with
`--host <path of the socket>`; the same bytes go through it both ways, and closing the program's window ends the
program.

Each message is a 4-byte little-endian length followed by
that many bytes of JSON. One pipe goes each way, so a read waiting on one never holds up a write on the other;
writes are queued on a thread, so the GUI never waits for the program. Messages arrive on a reader thread and
are handled on the GUI thread, and are dropped once the panel or that link is gone.

On Wayland a window comes to the front only with an activation token from the program the user is in, so `show` and
`commit`, which bring the other program's window forward, carry one in `activation`. It is left out elsewhere.

A mesh is `{ v, f }`: base64 of the float32 vertex coordinates and of the int32 triangle indices.

| From the program | Meaning |
|---|---|
| `ready { window }` | Its window, which the panel sizes to itself, or 0 when it is not in the panel; the panel then sends the project and what waited |
| `store { generation, doc }` | The drawing changed: kept in the project |
| `commit { doc, bodies: [{ id, name, mesh }], activation }` | *Send to plate* |
| `taken { drawing, body, object }` | Body `body` of the drawing was made of plate object `object` |
| `save_project` | Ctrl+S in the program |

| To the program | Meaning |
|---|---|
| `project { generation, doc, bed }` | A project was opened or started; `doc` is its drawing or null |
| `take { objects, append, notice }` | Objects of the plate to work on (see below) |
| `restore { doc, feature }` | A drawing objects were sent from, to edit again |
| `select { feature }` | Select a step of the drawing on screen |
| `committed { generation, plate }` | The plate names the sent bodies got |
| `message { text, error }` | A note to show |
| `show { activation }` | Bring the program's own window to the front, where it is not in the panel |
| `send_to_plate` | Send the drawing as *Send to plate* does |
| `quit` | End |

## Project and plate

The document is stored on `Model::parametric_recipe` at every change and written to the 3MF as
`Metadata/orca_parametric.json`. The entry is optional: other versions ignore it, and projects without
a drawing do not have it. Changes mark the project dirty by hand, through
`put_other_changes()` and `Plater::set_plater_dirty()`, since they are not in the plater's undo stack. Each project handed to the program
carries a generation number that it returns, so that a late message about the previous project is
not stored in the next one.

*Send to plate* creates one object per body. Each object keeps `ModelObject::parametric_link`,
`<drawing uid>/<body>`, written among its metadata in the 3MF as `parametric`, and the drawing as it was sent
is kept by its uid in `Model::parametric_sent`, written as `Metadata/orca_parametric_sent.json` with only the
drawings some object still links to. *Open in Fangorn CAD Design* on objects linked to one drawing opens that
drawing again, with all its steps, and selects the body; it is already in the program when it is the drawing of
the project. Sending again replaces the mesh of the same object, which
keeps its position, settings and modifiers. The object is found by its `ObjectID` in the session, by its
link, and by the recorded name after the project was reopened. If it was deleted, cut or cannot be told apart by
name, a new object is made and nothing of the user's is overwritten.

### Objects from the plate

*Open in Fangorn CAD Design*, in the menu of one or several objects, starts a new drawing with each as a body of
its own, placed as they were on the plate from each other. A single object that is already one of the drawing is
just selected. The panel sends each object's triangles as it stood on the plate (centred, resting on the bed,
with its rotation and scale applied) and, for an object of several parts, each model part and negative volume.
What becomes of them, holes and parts taken apart into steps included, is the program's.

- The surface has to be closed. The panel repairs an open one with `repair_mesh()`, in the copy only, and refuses
  it if it encloses no volume.
- Curved surfaces keep a face per triangle in the drawing, so its time grows with their number. Above 10,000 the
  panel offers to simplify the copy with `its_quadric_edge_collapse()` before sending it.
- Sending back changes the same object if it has one part and one instance. Its rotation and scale at
  the time it was taken are then removed from the object, as the new mesh has them. Any other object
  stays as it is, and the result is added as a new one.

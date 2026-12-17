# Object Design tab — High Level Design

## Purpose and scope

The Object Design tab draws 3D parts from measures that stay editable: primitives dragged out on the
bed, shapes drawn on a flat page as in a vector drawing program, and solid features (extrude, fillet,
shell, pattern, twist, ...) kept in a history. It is aimed at people who do not know CAD. It is always
shown, next to the Project tab, in builds with `SLIC3R_CAD`. In the code and the files it is called
*parametric*.

It is separate from the [Design tab](design-tab.md), an experimental CAD environment behind a
preference. The two share the OCCT libraries, the sketch solver (`sketch_solve`) and the text
outlines (`text_to_regions`), but not their documents: a Design recipe is a binary `CadDocument`
whose face and edge references are indices, which do not survive the free reordering and editing this
tab allows.

## Parts

| Part | Where | Does |
|---|---|---|
| Page | `resources/web/parametrics/` | Owns the document, undo, all interaction and drawing (WebGL, 2D canvas) |
| Panel | `src/slic3r/GUI/CAD/ParametricPanel` | Hosts the page, runs the kernel on a worker thread, connects project, plate, files and fonts |
| Kernel | `src/libslic3r/CAD/Parametric*` | Evaluates formulas, solves sketches and builds solids with OCCT |

The page never computes geometry or formulas. It sends the whole document and receives first the
numbers (`resolved`: variables, parameters, solved sketches), which are quick, and then the meshes
(`built`). A formula therefore has one evaluator and cannot mean two things. One build runs at a time;
while it does, only the latest document waits, so dragging a handle never queues up stale work.
`ParametricModel` caches the state after each feature, and replays only from the first one changed.
OCCT cannot be interrupted and may loop on some shapes, so the worker shares its queue with the panel
and is left behind if it does not finish shortly after the program is closed.

## Document

JSON, versioned by `version`:

- `vars`: named formulas. Any numeric parameter may be a number or a formula using them.
- `features`: the history, in order. Each has a stable `id`, a `type`, parameters in `p`, and
  references to other features. A body is named after the feature that started it.
- `next`: the next free id. Ids are never reused, so a lost reference cannot silently find another
  feature.
- `uid`, `plate`: which drawing this is, and the name of the object each body was sent to.

Text entities keep their outlines, so a drawing looks the same on a machine without the font.

### References to faces and edges

A face is named by what made it: `f1.top`, `f3.s.e5.n2` (the side of extrusion `f3` over the side
starting at node `n2` of entity `e5`). An edge is named by its two faces, `f1.front|f1.right`, with
`#k` when a later feature split it. OCCT reports how each operation modifies its input, and names are
carried through that (`ParametricTopology`). A fillet therefore stays on its edge when a size changes
or a feature is inserted above it. When a reference is gone the feature reports `ref_lost` instead of
applying itself to some other edge.

### Positions

`p.x`, `p.y` and `p.z` of a solid are coordinates on the bed, and those of a hole run from the middle of its
face, unless the feature has a `from`: `{ref, x, y, z}`. `ref` is an earlier feature, either a body or
something cut from or joined to one, and each axis says what the distance in `p` is measured between, on the
boxes around the two: `c` from center to center; `min` and `max` from a side of the reference to the center;
`inmin` and `inmax` between sides facing the same way; `before` and `after` as the gap between sides facing
each other. The six sides of the reference are thus the `min` and `max` of the three axes.

- A feature reads the reference as it is at that point of the history, so it follows later changes of size and
  cannot depend on itself. What is cut from or joined to a body moves with it.
- New holes, and solids that start to cut or join a body, are positioned from that body. Drawings without
  `from` keep their bed coordinates.
- The kernel reports in `placed` where each feature ended up and the axes it can move along, and the page shows
  only those: a hole stays on its face, and a cut through everything has no position along its way.
- *Distance* sets `from` on the first of two picked objects. A body that others were cut from or joined to gets
  a `move` feature instead, which carries them along.

### Pulling a face

`pull` moves a flat face of a body by `p.d` so that the body gets longer or shorter while everything else keeps
its shape. Scaling would distort holes and walls, and moving only the face would thicken the wall it belongs to.
Instead the body is cut across the way of the face at a depth where its section does not change, the part in
front is moved, and the gap is filled with that section, or the overlap removed.

- Such depths are those where every face that reaches them runs along the way (`straight_depths`). The kernel
  reports them in `pulled` and the page offers them as *What moves*.
- Without a choice in `moves`, a thin wall in front of a hollow is moved whole, with the holes in it; any other
  face moves alone (`usual_cut`).
- Faces of a mesh are not exactly flat or square, so differences up to `UNEVEN` are taken as none. The result has
  to be a valid, closed solid, or the step reports `pull_failed`.
- Positions measured from the body (`from`) normally read it as it is then. `from.step` reads the solid that
  the feature made instead, so that a hole taken apart from a mesh keeps its place.

### Holes

The hole tool opens a drawing on the flat face that is clicked, and what is drawn there is cut through the body
by an ordinary extrude when the drawing is closed. Nothing new reaches the kernel. A drawing left empty is
removed. The round `hole` feature, with a counterbore or countersink for a screw head, is still offered from
the same tool.

### Threads

A `thread` is a primitive: a screw, with an optional hex or round head on top. An internal thread is a
`tap`, cut into a body along the whole length of a round hole picked by its wall (`face`); a face whose inside
is material, the outside of a boss, is refused (`not_a_hole`). Both take the measures of the thread: nominal
diameter, pitch, depth, the thickness of the ridge at its root (`w`) and at its tip (`crest`), so that a tap
and a screw with the same measures fit. The tip keeps its width however deep the thread is: the flanks
lean instead. A tap first fills the hole, so that its diameter does not matter, then cuts the shape of the
screw widened by the clearance `c` all round. The page starts a tap from the diameter of the hole, with the
coarse ISO pitch nearest to it. A `thread` with `kind` internal, the inside of a nut cut like any solid, is
still built for the documents that have it.

The ridge is a loft between two helical strips on the cylinders of the root and of the crest; it is fused
with the core and its ends are cut off by blocks. Each strip is drawn as straight lines in the unrolled
surface of its cylinder, with an edge every half turn and 3D curves made to a tight tolerance. With fewer
edges, or with the usual tolerance, the strip dips inside its cylinder and the solid comes out invalid. The
ends are cut, not intersected with a cylinder, which leaves faces that OCCT cannot classify. Long fine
threads take seconds to build.

### Failures

A feature that cannot be built is skipped and reported by a code (`ParametricError`), which the page
translates and shows on that feature; the rest of the part is still built. The kernel accepts any JSON
without throwing, since the document comes from a file.

### Mesh modifiers

Twist, bend and taper deform the triangles of the finished body, as they have no exact solid in
general. A body with modifiers takes no more solid features and is left out of a STEP export.

## Project and plate

The document is stored on `Model::parametric_recipe` at every change and written to the 3MF as
`Metadata/orca_parametric.json`. The entry is optional: other versions ignore it, and projects without
a drawing do not have it. Changes mark the project dirty by hand, through
`put_other_changes()` and `Plater::set_plater_dirty()`, since they are not in the plater's undo stack. Each project handed to the page
carries a generation number that the page returns, so that a late message about the previous project is
not stored in the next one.

*Send to plate* creates one object per body. Sending again replaces the mesh of the same object, which
keeps its position, settings and modifiers. The object is found by its `ObjectID` in the session and by
the recorded name after the project was reopened. If it was deleted, cut or cannot be told apart by
name, a new object is made and nothing of the user's is overwritten.

### Objects from the plate

*Open in Object Design*, in the menu of an object, starts a new drawing with it as a `mesh` feature, or just
selects the body if the object is already one of the drawing. Undo brings the previous drawing back. The feature holds the triangles of the
whole object, float and 32-bit index arrays in base64, as it stood on the plate: centred, resting on the
bed, with its rotation and scale applied. `mesh_to_brep` turns them into a solid with one face per flat
area, and each separate shell becomes a piece or, when inside out, a void.

- The parts of the object come as steps of their own, if the user agrees, to be selected, moved or changed:
  its model parts and negative volumes, or, in one fused mesh, what `separate_parts()` recognises. That is
  whatever starts inside the border of a flat face: holes and cavities are closed into solids that cut, and parts
  standing on the face into solids that join. Round holes become cylinders, whose diameter can be edited. Holes in
  curved sides and notches open to an edge are not found, and stay in the solid.
- The volume of what a fused mesh came apart into is compared with that of the mesh. If it differs, it stays one
  solid.
- A cutting cylinder with `open` goes on a little past those ends, so that it leaves no skin on the surface.
- The surface has to be closed. The panel repairs an open one with `repair_mesh()`, in the copy only, and refuses
  it if it encloses no volume.
- Closed means by the indices of the triangles. A repaired mesh has separate vertices at the same position where
  its surface touches itself, and may have slivers without area, so `mesh_to_brep` neither welds nor rejects
  triangles here: either would open the surface again. `remove_flat_triangles()` takes the slivers out first.
- Merging flat areas can make an outline that crosses itself. A solid that is not valid, or whose triangles do not
  close again, is made anew with a face per triangle.
- Curved surfaces keep a face per triangle, so time grows with their number, about a second per
  thousand. Above 10,000 the panel offers to simplify the copy. The solid is cached by content in the
  kernel state, so that moving the object or editing what follows does not convert it again.
- Sending back changes the same object if it has one part and one instance. Its rotation and scale at
  the time it was taken are then removed from the object, as the new mesh has them. Any other object
  stays as it is, and the result is added as a new one.

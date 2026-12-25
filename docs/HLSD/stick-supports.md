# Stick supports

Stick supports are a third support family beside normal and tree supports, ported from the resin slicer
[DragonFruit](https://github.com/Open-Resin-Alliance/DragonFruit) (AGPL-3.0) and adapted to FFF. A stick is a thin
column: a contact cone that narrows to a small tip under the overhang, a straight shaft, and a root disk on the plate.
Sticks touch the object at points only, so they leave small marks and snap off cleanly.

## Types and options

`support_type` gains `stick(auto)` and `stick(manual)`:

- **Stick (auto)** places contacts on every overhang the threshold angle finds, except where support blockers are, and
  adds the points set by hand.
- **Stick (manual)** uses the points set by hand and contacts inside support enforcers only.

The `stick_support_*` options size the sticks (tip, cone length, shaft, root), set the contact spacing, and turn branches
and braces on or off. The shared support options still apply: threshold angle, on build plate only, top Z distance, XY distance, support filament and raft. When a stick type is selected, the Support page hides what only normal
and tree supports read (style, base and interface patterns, interface layers, ironing, bridge options) and shows the
stick options; with any other type the stick options are hidden.

## Generation

`generate_stick_support()` (`src/libslic3r/Support/StickSupport.cpp`) replaces the normal and tree generators when a
stick type is selected. It works in the object's slicing frame (`PrintObject::trafo_sliced()`, z up from the bed or the
raft top).

1. **Contacts.** `StickSupport::contact_points()` reads the mesh, as DragonFruit does, not the layers. Downward faces
   flatter than the threshold angle are grouped into regions that share an edge. Each region's footprint gets a ring of
   contacts along its edge at the spacing and, when it is wider than one spacing, a grid inside. The lowest vertex of
   every feature that hangs down gets a contact whatever its slope. Contacts closer than 0.45 × spacing are merged. The
   stick support tool uses the same function for its Auto-generate button.
2. **Forest.** Contacts are processed highest first. A contact first tries to branch onto an existing trunk within the
   branch reach, at no more than the branch angle from vertical. Otherwise its shaft goes straight down. If the object
   is in the way, a joint steps the shaft sideways. Failing that, the stick stands on the object, ending in an inverted
   contact cone, unless supports are limited to the build plate. The middle of that foot has to be over the object, and
   the first layer of the foot has to have the object under it; being beside the object is not enough. Where there is
   no such spot straight below, a joint looks for one around. The foot touches the object, with no bottom Z distance,
   because a tip that starts in the air has nothing to stick to. A trunk carries at most four branches. Neighbouring
   trunks are joined by 45° braces at the brace spacing.
3. **Slicing.** Every segment (cone, shaft, branch, brace, root) is cut at each object layer as a circle, or as the hull
   of two circles where it leans. The shafts are clipped by the object's slices grown by the XY distance; a
   contact cone comes as close as the top Z distance and a foot touches, since on a slope the XY distance would cut
   their ends off. A segment that
   overlaps a layer for less than half its height belongs to the neighbouring layer; this is how the top Z distance
   lands on a layer boundary. Last, from the bed up, every island with neither support nor object under its printed part
   is removed, so nothing starts in the air even where routing missed something.
4. **Output.** The slices become base support layers aligned with the object layers. They go through the common raft,
   exclusion-volume and layer installation steps and are extruded like organic tree branches (`tree_supports_generate_paths`):
   walls, no infill pattern. The first layer keeps the dense support flange.

Collision tests use a signed distance to each layer's slices (`AABBTreeLines::LinesDistancer`), so routing a contact costs
one query per layer it crosses.

## Points set by hand

`ModelObject::stick_support_points` holds the user's contacts in object coordinates. They are saved in the 3MF as
`Metadata/stick_support_points.txt`, one line per object (`object_id=<1-based index>|x y z ...`) after a
`stick_support_points_format_version=0` header. They are copied with the object, merged with it, and cleared by cut and
split like brim ears. A change invalidates only the support step.

The Stick Supports tool (`GLGizmoStickSupports`, key K) adds a contact where the object is clicked. Dragging a contact
moves it; right-clicking or Delete removes it; Shift-drag selects by rectangle. Each contact is drawn with the stick
running straight down to the plate. The tool warns when the object does not use stick supports and offers to switch it
to Stick (manual).

## Differences from DragonFruit

DragonFruit sizes supports for resin peel forces, penetrates the tip into the part and prints everything at once. For
FFF the tip stops a top Z distance short of the part, branches and braces are limited to angles a nozzle can print, and
the support is sliced into the object's layers instead of exported as a mesh. DragonFruit's stabilization anchors, minima rings, and physics-free sizing tiers are left out: the threshold
angle, spacing and diameters cover them for FFF.

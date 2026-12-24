# Fin supports

Fin supports hold an overhang with thin vertical walls, as the gussets under a shelf do. They sit beside normal, tree
and [stick](stick-supports.md) supports as `support_type` `fin(auto)` and `fin(manual)`:

- **Fin (auto)** supports every overhang the threshold angle finds and every support enforcer, except where support
  blockers are.
- **Fin (manual)** supports support enforcers only.

Fin (auto) also braces the walls that lean outwards, up to a share of the object's height (`fin_support_brace_height`),
so that a tilted object which stands on a narrow foot, or only on an edge, does not tip over or wobble while it prints.

A fin is one or two lines thick, so it costs little filament and peels off in one piece, and the overhang bridges from
one fin to the next. The `fin_support_*` options set the thickness, the spacing, the slope of the lower edge, the base
width and the teeth at the top. The shared options still apply: threshold angle, on build plate only, top and bottom Z
distance, XY distance, support filament, raft and first layer expansion. When a fin type is selected the Support page
hides what only normal and tree supports read and shows the fin options; with any other type the fin options are hidden.

## Generation

`generate_fin_support()` (`src/libslic3r/Support/FinSupport.cpp`) works on the object's layers.

1. **Contacts.** On each layer, the part that steps out over the layer below by more than the threshold angle allows
   needs support, together with what enforcers cover, less what blockers cover.
   On a gentle slope that part is a strip far thinner than a fin; it is kept, and only specks are dropped, since the
   fins of the strips stack into the wall under the slope.
2. **Fins.** Fins lie on a grid of lines along X and Y at the fin spacing, so the fins under a sloped overhang, found
   on many layers, stack into one wall instead of scattering. Each contact region keeps the pieces of the grid lines
   that cross it:
   - a piece that starts at the wall below the overhang runs out from it and is anchored there;
   - a piece that runs along the wall is dropped, since the crossing lines hold that stretch;
   - a region away from any wall keeps the lines across its narrow side;
   - a region the grid misses gets one fin through its middle.
3. **Shape.** Going down, an anchored fin narrows towards its wall at the fin slope; a free one narrows towards its
   middle from both ends. Neither gets narrower than the base width, so every fin reaches the build plate with a
   foot. A fin that meets the object below stops a bottom Z distance above it, or is dropped when supports may only
   stand on the build plate.
4. **Break points.** The top band of a fin, the break point height, is printed as teeth of the tooth length with gaps
   of the same length, so the fin snaps off at the overhang instead of tearing it.
5. **Areas.** Per layer, the fins on each grid line are merged as intervals, turned into rectangles of the fin
   thickness, joined, and kept the XY distance away from the object.

## Braces on leaning walls

Fins under overhangs hold what the threshold angle finds. A wall steeper than the threshold needs no support for its
own sake, but when it leans out it can carry the object over its foot. Braces hold such walls from the build plate up
to the brace height, a percentage of the object's height; 0% turns them off.

1. **Walls.** On each layer up to the brace height, whatever steps out over the layer below, however little, is a
   strip of a leaning wall. The strips of all those layers, joined, make one band per wall. The wall runs along the
   long edges of its strips; its outward side is the one away from the object.
2. **Placement.** Each wall gets `fin_support_brace_count` braces at right angles to it. The first and the last stand
   `fin_support_brace_margin` in from the ends of the wall's band, and the others are spread evenly between them; a
   wall shorter than twice the margin gets one brace in its middle. A wall is taken as straight: a curved one is
   braced along its mean direction.
3. **Shape.** A brace starts under the highest strip of its wall that its line crosses, a top Z distance below it,
   and runs down to the build plate. On each layer it covers its line from the wall out to an outer edge that runs from
   the top of the brace down and outwards at the fin slope, so the braces are triangles, widest on the plate. A brace
   that meets the object further out stops a bottom Z distance above it, or is dropped when supports may only stand on
   the build plate.
4. **Pins.** A brace keeps the XY distance from its wall, and at least 1.5 times the fin thickness, except at
   `fin_support_pins` pins spread evenly up its height, where it reaches the wall and touches it. A pin is a bar one
   fin thickness high at right angles to the wall at that height, so on a leaning wall it rises towards it. The pins
   hold the object and break off like the gates of a model kit's sprue.

The braces' areas are joined with the fins' on each layer.

## Toolpaths

The areas go through `generate_support_from_layer_areas()`, shared with stick supports: base layers at the object's
layer heights, the raft and first layer expansion, exclusion volumes and toolpaths. A fin narrower than one and a half
lines is printed as a single line down its middle (`thin_supports_generate_paths`); a thicker one as support walls. The
first layer keeps the dense support flange.

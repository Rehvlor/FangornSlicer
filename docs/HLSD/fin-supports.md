# Fin supports

Fin supports hold an overhang with thin vertical walls, as the gussets under a shelf do. They sit beside normal, tree
and [stick](stick-supports.md) supports as `support_type` `fin(auto)` and `fin(manual)`:

- **Fin (auto)** supports every overhang the threshold angle finds and every support enforcer, except where support
  blockers are.
- **Fin (manual)** supports support enforcers only.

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

The areas go through `generate_support_from_layer_areas()`, shared with stick supports: base layers at the object's
layer heights, the raft and first layer expansion, exclusion volumes and toolpaths. A fin narrower than one and a half
lines is printed as a single line down its middle (`thin_supports_generate_paths`); a thicker one as support walls. The
first layer keeps the dense support flange.

#pragma once

#include <functional>

namespace Slic3r {

class PrintObject;

// Fin supports: thin vertical walls under each overhang, on a grid of lines at the fin spacing. A fin that
// starts at a wall of the object runs out from it and narrows towards it going down, like the gusset of a
// shelf; one under a free hanging overhang narrows towards its middle. Both keep a base width down to the
// build plate, or to the object they stand on. The top of a fin may be a row of teeth, so it breaks off cleanly.
void generate_fin_support(PrintObject &object, const std::function<void()> &throw_on_cancel);

} // namespace Slic3r

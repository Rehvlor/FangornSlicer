#pragma once

#include "libslic3r/Point.hpp"

#include <admesh/stl.h>

#include <functional>
#include <vector>

namespace Slic3r {

class PrintObject;

namespace StickSupport {

struct ContactSettings
{
    // A downward facing surface flatter than this, measured from the horizontal, needs support.
    double overhang_angle_deg = 30.;
    // Distance between two contacts on one surface.
    double spacing = 5.;
    // A surface no higher than this rests on the bed.
    double min_z = 0.2;
};

// Where sticks touch the mesh: a ring along the edge of each overhang and a grid inside it, plus the
// lowest point of every feature that hangs down. The mesh stands in the frame the contacts are wanted in,
// z up from the bed.
std::vector<Vec3f> contact_points(const indexed_triangle_set &its, const ContactSettings &settings);

} // namespace StickSupport

// Builds the object's support layers out of sticks: a contact cone under each contact, a straight shaft down
// to a rooted trunk, branches that join a neighbouring trunk and braces between trunks.
void generate_stick_support(PrintObject &object, const std::function<void()> &throw_on_cancel);

} // namespace Slic3r

#pragma once

#include "libslic3r/Point.hpp"

#include <admesh/stl.h>

#include <optional>
#include <vector>

namespace Slic3r {

// What a mesh is made of: a body, and the holes cut from it and the parts joined to it.
struct MeshPart
{
    // A part that is a plain cylinder. An open end goes on past the cylinder: a hole ends in the open
    // there, and a joined part inside the body.
    struct Round
    {
        Vec3d  start;
        Vec3d  axis;
        double diameter;
        double height;
        bool   open_start;
        bool   open_end;
    };
    indexed_triangle_set mesh; // closed, its triangles facing outwards also for a hole
    bool                 cut{false};
    std::optional<Round> round;
};

// Takes a closed mesh apart where something starts on a flat area without reaching its border, and into its
// separate surfaces. The body comes first; applying the others to it in order gives the mesh again. Only
// the body, the mesh as it was, when there is nothing to take apart or it cannot be done.
std::vector<MeshPart> separate_parts(const indexed_triangle_set& its);

} // namespace Slic3r

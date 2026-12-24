#pragma once

#include "libslic3r/Point.hpp"

namespace Slic3r { namespace GUI {

// Where to draw a gizmo whose size is at most half the shorter side of the 3D view (see
// GLGizmoBase::max_size_on_screen()) so that all of it is on screen, clear of the toolbar and the panels at the edges:
// the centre stays `fraction` / 2 of the shorter side in from each edge, a little more than half the gizmo, giving
// room for arrowheads that reach past it. That is `center` itself where it is far enough inside the
// view, else the point at the same depth moved in just far enough. Close up, or on an object larger than the view, the
// gizmo then follows the object to the edge of the view instead of leaving it.
Vec3d gizmo_center_on_screen(const Vec3d &center, double fraction = 0.7);

}} // namespace Slic3r::GUI

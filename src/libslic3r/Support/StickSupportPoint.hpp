#pragma once

#include "libslic3r/Point.hpp"

#include <vector>

namespace Slic3r {

// A contact the user placed for stick supports, in the coordinates of its ModelObject.
struct StickSupportPoint
{
    Vec3f pos = Vec3f::Zero();

    StickSupportPoint() = default;
    explicit StickSupportPoint(const Vec3f &pos) : pos(pos) {}

    bool operator==(const StickSupportPoint &rhs) const { return pos == rhs.pos; }
    bool operator!=(const StickSupportPoint &rhs) const { return !(*this == rhs); }

    template<class Archive> void serialize(Archive &ar) { ar(pos); }
};

using StickSupportPoints = std::vector<StickSupportPoint>;

} // namespace Slic3r

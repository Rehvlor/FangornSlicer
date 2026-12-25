// Stick supports, after the support system of DragonFruit (Open Resin Alliance, AGPL-3.0): contacts on a
// ring along each overhang's edge and a grid inside it, a contact cone under each contact, a straight shaft
// down to a rooted trunk, branches that join a neighbouring trunk and braces between trunks. DragonFruit
// builds them for resin; here the forest is sliced into the object's layers and printed as thin walled
// columns, with the FFF gaps between support and object.
#include "StickSupport.hpp"

#include "SupportCommon.hpp"
#include "SupportLayer.hpp"
#include "SupportParameters.hpp"
#include "libslic3r/AABBTreeLines.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Flow.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Geometry/ConvexHull.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <boost/log/trivial.hpp>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Slic3r {
namespace StickSupport {

namespace {

// Contacts closer than this fraction of the spacing hold the same spot.
constexpr double DEDUP_FRACTION = 0.45;

// Points at least a radius apart, found through a hash of cells as wide as the radius.
class SpacedPoints
{
public:
    explicit SpacedPoints(double radius) : m_radius(std::max(radius, EPSILON)) {}

    bool add_if_free(const Vec3d &p)
    {
        const Vec3i32 c = cell(p);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -1; dz <= 1; ++dz)
                    if (auto it = m_cells.find(key(c + Vec3i32(dx, dy, dz))); it != m_cells.end())
                        for (size_t idx : it->second)
                            if ((m_points[idx] - p).squaredNorm() < m_radius * m_radius)
                                return false;
        m_cells[key(c)].push_back(m_points.size());
        m_points.push_back(p);
        return true;
    }

    const std::vector<Vec3d> &points() const { return m_points; }

private:
    Vec3i32 cell(const Vec3d &p) const { return (p / m_radius).array().floor().cast<int>(); }
    static int64_t key(const Vec3i32 &c)
    {
        return (int64_t(c.x()) & 0x1fffff) | ((int64_t(c.y()) & 0x1fffff) << 21) | ((int64_t(c.z()) & 0x1fffff) << 42);
    }

    double                                         m_radius;
    std::vector<Vec3d>                             m_points;
    std::unordered_map<int64_t, std::vector<size_t>> m_cells;
};

// The height of one overhang region over a point of its footprint, found through a grid of the region's triangles.
class RegionSurface
{
public:
    RegionSurface(const indexed_triangle_set &its, const std::vector<int> &faces, double cell) : m_its(its)
    {
        m_bbox = BoundingBoxf();
        for (int f : faces)
            for (int k = 0; k < 3; ++k)
                m_bbox.merge(its.vertices[its.indices[f][k]].head<2>().cast<double>());
        m_cell = std::max(cell, 0.5);
        m_cols = std::max(1, int(std::ceil(m_bbox.size().x() / m_cell)) + 1);
        m_rows = std::max(1, int(std::ceil(m_bbox.size().y() / m_cell)) + 1);
        m_grid.assign(size_t(m_cols) * size_t(m_rows), {});
        for (int f : faces) {
            BoundingBoxf tb;
            for (int k = 0; k < 3; ++k)
                tb.merge(its.vertices[its.indices[f][k]].head<2>().cast<double>());
            const auto [c0, r0] = cell_of(tb.min);
            const auto [c1, r1] = cell_of(tb.max);
            for (int r = r0; r <= r1; ++r)
                for (int c = c0; c <= c1; ++c)
                    m_grid[size_t(r) * m_cols + c].push_back(f);
        }
    }

    // The lowest height of the region over p, or nothing when p lies outside it.
    std::optional<double> z_at(const Vec2d &p) const
    {
        if (p.x() < m_bbox.min.x() || p.y() < m_bbox.min.y() || p.x() > m_bbox.max.x() || p.y() > m_bbox.max.y())
            return std::nullopt;
        const auto [c, r] = cell_of(p);
        std::optional<double> best;
        for (int f : m_grid[size_t(r) * m_cols + c]) {
            const Vec3d a = m_its.vertices[m_its.indices[f][0]].cast<double>();
            const Vec3d b = m_its.vertices[m_its.indices[f][1]].cast<double>();
            const Vec3d d = m_its.vertices[m_its.indices[f][2]].cast<double>();
            auto cross2 = [](const Vec2d &u, const Vec2d &v) { return u.x() * v.y() - u.y() * v.x(); };
            const double area = cross2((b - a).head<2>(), (d - a).head<2>());
            if (std::abs(area) < 1e-12)
                continue;
            const double la = cross2((b.head<2>() - p), (d.head<2>() - p)) / area;
            const double lb = cross2((d.head<2>() - p), (a.head<2>() - p)) / area;
            const double ld = 1. - la - lb;
            if (la < -1e-6 || lb < -1e-6 || ld < -1e-6)
                continue;
            const double z = la * a.z() + lb * b.z() + ld * d.z();
            if (!best || z < *best)
                best = z;
        }
        return best;
    }

private:
    std::pair<int, int> cell_of(const Vec2d &p) const
    {
        const int c = std::clamp(int((p.x() - m_bbox.min.x()) / m_cell), 0, m_cols - 1);
        const int r = std::clamp(int((p.y() - m_bbox.min.y()) / m_cell), 0, m_rows - 1);
        return { c, r };
    }

    const indexed_triangle_set     &m_its;
    BoundingBoxf                    m_bbox;
    double                          m_cell { 1. };
    int                             m_cols { 1 };
    int                             m_rows { 1 };
    std::vector<std::vector<int>>   m_grid;
};

// Overhang faces grouped into regions that share an edge.
std::vector<std::vector<int>> overhang_regions(const indexed_triangle_set &its, const ContactSettings &settings)
{
    const double         cos_limit = std::cos(Geometry::deg2rad(settings.overhang_angle_deg));
    std::vector<char>    overhang(its.indices.size(), 0);
    for (size_t f = 0; f < its.indices.size(); ++f) {
        const Vec3f &a = its.vertices[its.indices[f][0]];
        const Vec3f &b = its.vertices[its.indices[f][1]];
        const Vec3f &c = its.vertices[its.indices[f][2]];
        const Vec3f  n = (b - a).cross(c - a);
        const float  len = n.norm();
        if (len < 1e-12f)
            continue;
        // The face slopes less than the limit from the horizontal and faces down; a face on the bed needs nothing.
        if (-n.z() / len > cos_limit && std::max({ a.z(), b.z(), c.z() }) > settings.min_z)
            overhang[f] = 1;
    }
    const std::vector<Vec3i32> neighbors = its_face_neighbors(its);
    std::vector<int>               region_of(its.indices.size(), -1);
    std::vector<std::vector<int>>  regions;
    for (size_t seed = 0; seed < its.indices.size(); ++seed) {
        if (!overhang[seed] || region_of[seed] >= 0)
            continue;
        regions.emplace_back();
        std::vector<int> stack { int(seed) };
        region_of[seed] = int(regions.size()) - 1;
        while (!stack.empty()) {
            const int f = stack.back();
            stack.pop_back();
            regions.back().push_back(f);
            for (int k = 0; k < 3; ++k)
                if (const int n = neighbors[f][k]; n >= 0 && overhang[n] && region_of[n] < 0) {
                    region_of[n] = region_of[seed];
                    stack.push_back(n);
                }
        }
    }
    return regions;
}

// The points a polygon's edge is cut into, evenly spaced and about step apart.
Points ring_points(const Polygon &polygon, double step)
{
    const double length = polygon.length();
    if (length <= EPSILON)
        return {};
    const int n      = std::max(1, int(std::lround(length / step)));
    Points    points = polygon.equally_spaced_points(length / n);
    if (points.size() > size_t(n))
        points.resize(n);
    return points;
}

} // namespace

std::vector<Vec3f> contact_points(const indexed_triangle_set &its, const ContactSettings &settings)
{
    const double spacing = std::max(settings.spacing, 0.5);
    SpacedPoints contacts(DEDUP_FRACTION * spacing);

    // The lowest point of a feature that hangs down: a single contact starts it, whatever its slope.
    {
        std::vector<char> is_minimum(its.vertices.size(), 1);
        std::vector<char> used(its.vertices.size(), 0);
        for (const stl_triangle_vertex_indices &face : its.indices)
            for (int k = 0; k < 3; ++k) {
                const int   v = face[k];
                const float z = its.vertices[v].z();
                used[v]       = 1;
                for (int o = 1; o < 3; ++o)
                    if (its.vertices[face[(k + o) % 3]].z() <= z + 1e-4f)
                        is_minimum[v] = 0;
            }
        for (size_t v = 0; v < its.vertices.size(); ++v)
            if (used[v] && is_minimum[v] && its.vertices[v].z() > settings.min_z)
                contacts.add_if_free(its.vertices[v].cast<double>());
    }

    // Each overhang region: the ring first, which holds the edge where the layers start, then the grid inside.
    const std::vector<std::vector<int>> regions = overhang_regions(its, settings);
    std::vector<std::pair<const std::vector<int> *, std::vector<Vec2d>>> grids;
    for (const std::vector<int> &faces : regions) {
        Polygons projected;
        projected.reserve(faces.size());
        for (int f : faces) {
            Polygon tri;
            for (int k = 0; k < 3; ++k)
                tri.points.emplace_back(Point::new_scale(its.vertices[its.indices[f][k]].x(), its.vertices[its.indices[f][k]].y()));
            if (!tri.is_counter_clockwise())
                tri.reverse();
            projected.emplace_back(std::move(tri));
        }
        const ExPolygons     footprint = union_ex(projected);
        const RegionSurface  surface(its, faces, spacing);
        auto add = [&contacts, &surface](const Point &pt) {
            const Vec2d p = unscale(pt);
            if (const std::optional<double> z = surface.z_at(p))
                contacts.add_if_free(Vec3d(p.x(), p.y(), *z));
        };
        const double inset = std::min(0.5, 0.15 * spacing);
        for (const ExPolygon &island : footprint) {
            const ExPolygons inner = offset_ex(island, -float(scale_(inset)));
            if (inner.empty()) {
                // Narrower than the inset: one contact in the middle.
                Point c = island.contour.centroid();
                if (!island.contains(c))
                    c = island.contour.points.front();
                add(c);
                continue;
            }
            for (const ExPolygon &part : inner) {
                for (const Point &pt : ring_points(part.contour, spacing))
                    add(pt);
                for (const Polygon &hole : part.holes)
                    for (const Point &pt : ring_points(hole, spacing))
                        add(pt);
            }
            // Thinner than one grid cell, the ring already carries the region end to end.
            const BoundingBox bbox = get_extents(island);
            const coord_t     step = scale_(spacing);
            if (std::min(bbox.size().x(), bbox.size().y()) < step)
                continue;
            const ExPolygons core = offset_ex(island, -float(scale_(0.5 * spacing)));
            for (coord_t y = bbox.min.y() + step / 2; y < bbox.max.y(); y += step)
                for (coord_t x = bbox.min.x() + step / 2; x < bbox.max.x(); x += step) {
                    const Point pt(x, y);
                    if (std::any_of(core.begin(), core.end(), [&pt](const ExPolygon &e) { return e.contains(pt); }))
                        add(pt);
                }
        }
    }

    std::vector<Vec3f> out;
    out.reserve(contacts.points().size());
    for (const Vec3d &p : contacts.points())
        out.emplace_back(p.cast<float>());
    return out;
}

} // namespace StickSupport

namespace {

// A piece of a stick: a cylinder or a cone between two points, top above bottom.
struct Segment
{
    // How close the segment may come to the object.
    enum class Clearance
    {
        Shaft, // the XY distance
        Tip,   // the top Z distance: the cone under a contact, and a joint that has to start next to a wall
        Foot   // the cone that stands on the object, touching it
    };

    Vec3d     top;
    Vec3d     bottom;
    double    r_top;
    double    r_bottom;
    Clearance clearance { Clearance::Shaft };
};

// The straight part of a grounded stick, where branches join it and braces hold it.
struct Trunk
{
    Vec2d  xy;
    double z_lo;
    double z_hi;
    int    branches { 0 };
};

// One trunk carries at most this many branches, so a thin shaft does not end up holding a whole region.
constexpr int MAX_BRANCHES_PER_TRUNK = 4;

// The part of an island its walls will cover: what is narrower than a line is not printed, and what is hardly wider is a
// dot that holds nothing. The pieces stay apart even where they touch, because each gets walls of its own. Corners
// come out round, as the nozzle draws them.
ExPolygons printed_part(const ExPolygons &island, float half_line)
{
    ExPolygons out;
    for (const ExPolygon &piece : offset_ex(island, -1.2f * half_line))
        append(out, offset_ex(piece, 1.2f * half_line, jtRound, scale_(0.01)));
    return out;
}

// Whether enough of an island lies over what is printed under it. On a 45 degree slope a foot rests on a strip one
// layer height wide and leans on the layer beside it.
bool is_held(const ExPolygons &island, const Polygons &below)
{
    constexpr double MIN_HELD_FRACTION = 0.25;
    return !island.empty() && area(intersection_ex(island, below)) >= MIN_HELD_FRACTION * area(island);
}

class StickForest
{
public:
    explicit StickForest(const PrintObject &object) : m_object(object)
    {
        const PrintObjectConfig &cfg = object.config();
        m_tip_r          = 0.5 * cfg.stick_support_tip_diameter.value;
        m_tip_length     = cfg.stick_support_tip_length.value;
        m_shaft_r        = std::max(0.5 * cfg.stick_support_shaft_diameter.value, m_tip_r);
        m_root_r         = std::max(0.5 * cfg.stick_support_root_diameter.value, m_shaft_r);
        m_root_h         = cfg.stick_support_root_height.value;
        m_spacing        = cfg.stick_support_spacing.value;
        m_branching      = cfg.stick_support_branching.value;
        m_tan_branch     = std::tan(Geometry::deg2rad(std::clamp(double(cfg.stick_support_branch_angle.value), 5., 75.)));
        m_branch_reach   = cfg.stick_support_branch_distance.value;
        m_bracing        = cfg.stick_support_bracing.value;
        m_brace_spacing  = std::max(cfg.stick_support_brace_spacing.value, 1.);
        m_top_gap        = cfg.support_top_z_distance.value;
        m_xy_gap         = cfg.support_object_xy_distance.value;
        m_on_plate_only  = cfg.support_on_build_plate_only.value;
        m_half_line      = 0.5f * float(support_material_flow(&object).scaled_width());
        // A root tapers into its shaft at 45 degrees.
        m_root_top       = m_root_h + (m_root_r - m_shaft_r);

        const size_t n = object.layer_count();
        m_bottom.resize(n);
        m_top.resize(n);
        m_collision.resize(n);
        m_ground.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const Layer *layer = object.get_layer(int(i));
            m_bottom[i]        = layer->slice_z - 0.5 * layer->height;
            m_top[i]           = layer->slice_z + 0.5 * layer->height;
        }
        tbb::parallel_for(tbb::blocked_range<size_t>(0, n), [this, &object](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i < range.end(); ++i)
                if (const ExPolygons &slices = object.get_layer(int(i))->lslices; !slices.empty()) {
                    m_collision[i] = AABBTreeLines::LinesDistancer<Linef>(to_linesf(slices));
                    m_ground[i]    = union_(to_polygons(printed_part(slices, m_half_line)));
                }
        });
    }

    size_t layer_count() const { return m_top.size(); }
    double layer_bottom(size_t i) const { return m_bottom[i]; }
    double layer_top(size_t i) const { return m_top[i]; }
    const Polygons &ground(size_t i) const { return m_ground[i]; }
    float half_line() const { return m_half_line; }

    void add_contact(const Vec3d &contact)
    {
        if (m_top.empty())
            return;
        const Vec2d  xy    = contact.head<2>();
        const double z_tip = contact.z() - m_top_gap;
        // A contact on or right over the bed holds itself.
        if (z_tip <= m_top.front())
            return;
        const double cone_bottom = z_tip - m_tip_length;
        const Segment cone { Vec3d(xy.x(), xy.y(), z_tip), Vec3d(xy.x(), xy.y(), std::max(cone_bottom, 0.)), m_tip_r, m_shaft_r, Segment::Clearance::Tip };

        if (cone_bottom <= m_root_top) {
            // Too low for a shaft: the cone stands on a root of its own.
            if (first_hit_below(xy, m_shaft_r, cone.bottom.z()) >= 0) {
                stand_between(xy, z_tip);
                return;
            }
            m_segments.push_back(cone);
            add_root(xy, cone.bottom.z());
            return;
        }

        if (m_branching && join_trunk(xy, cone))
            return;

        const int hit = first_hit_below(xy, m_shaft_r, cone_bottom);
        if (hit < 0) {
            m_segments.push_back(cone);
            add_grounded_shaft(xy, cone_bottom);
            return;
        }
        // Around the object to the bed; or stand on the object, straight below or over a joint. Next to a wall a joint
        // has no room for the XY distance, so without another way it may start closer.
        using Clearance = Segment::Clearance;
        std::optional<Joint> joint = find_joint(xy, cone_bottom, Clearance::Shaft, false);
        if (!joint && !m_on_plate_only) {
            if (std::optional<Footing> footing = find_footing(xy, cone_bottom)) {
                m_segments.push_back(cone);
                add_footed_shaft(xy, cone_bottom, *footing);
                return;
            }
            joint = find_joint(xy, cone_bottom, Clearance::Shaft, true);
        }
        if (!joint)
            joint = find_joint(xy, cone_bottom, Clearance::Tip, false);
        if (!joint && !m_on_plate_only)
            joint = find_joint(xy, cone_bottom, Clearance::Tip, true);
        if (!joint) {
            stand_between(xy, z_tip);
            return;
        }
        m_segments.push_back(cone);
        m_segments.push_back({ cone.bottom, Vec3d(joint->xy.x(), joint->xy.y(), joint->z), m_shaft_r, m_shaft_r, joint->clearance });
        if (joint->footing)
            add_footed_shaft(joint->xy, joint->z, *joint->footing);
        else
            add_grounded_shaft(joint->xy, joint->z);
    }

    // Diagonal braces between neighbouring trunks, climbing at 45 degrees and turning back at each level.
    void add_braces()
    {
        if (!m_bracing)
            return;
        const double max_length = std::min(3. * m_spacing, 20.);
        const double brace_r    = std::max(0.6 * m_shaft_r, m_tip_r);
        std::vector<std::pair<size_t, size_t>> pairs;
        for (size_t i = 0; i < m_trunks.size(); ++i) {
            std::vector<std::pair<double, size_t>> near;
            for (size_t j = 0; j < m_trunks.size(); ++j)
                if (j != i)
                    if (const double d = (m_trunks[j].xy - m_trunks[i].xy).norm(); d <= max_length && d > 4. * m_shaft_r)
                        near.emplace_back(d, j);
            std::sort(near.begin(), near.end());
            for (size_t k = 0; k < std::min<size_t>(2, near.size()); ++k)
                pairs.emplace_back(std::min(i, near[k].second), std::max(i, near[k].second));
        }
        std::sort(pairs.begin(), pairs.end());
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
        for (const auto &[ia, ib] : pairs) {
            const Trunk &a      = m_trunks[ia];
            const Trunk &b      = m_trunks[ib];
            const double length = (b.xy - a.xy).norm();
            const double lo     = std::max(a.z_lo, b.z_lo) + m_shaft_r;
            const double hi     = std::min(a.z_hi, b.z_hi) - m_shaft_r;
            bool         from_a = true;
            for (double z = lo + 0.5 * m_brace_spacing; z + length <= hi; z += m_brace_spacing) {
                const Vec2d   low  = from_a ? a.xy : b.xy;
                const Vec2d   high = from_a ? b.xy : a.xy;
                const Segment brace { Vec3d(high.x(), high.y(), z + length), Vec3d(low.x(), low.y(), z), brace_r, brace_r };
                if (!collides(brace))
                    m_segments.push_back(brace);
                from_a = !from_a;
            }
        }
    }

    // The forest cut at layer i, in scaled coordinates.
    Polygons slice(size_t i) const
    {
        const double zb = m_bottom[i];
        const double zt = m_top[i];
        const double h  = zt - zb;
        std::array<Polygons, 3> parts; // by clearance
        for (const Segment &s : m_segments) {
            Polygons &out = parts[size_t(s.clearance)];
            if (s.bottom.z() >= zt || s.top.z() <= zb)
                continue;
            const double z0 = std::max(zb, s.bottom.z());
            const double z1 = std::min(zt, s.top.z());
            // A segment that only grazes this layer belongs to the neighbouring one, unless it is all inside it.
            if (z1 - z0 < 0.5 * h && !(s.top.z() <= zt && s.bottom.z() >= zb))
                continue;
            const double span = s.top.z() - s.bottom.z();
            auto at = [&s, span](double z) {
                const double t = span > EPSILON ? (z - s.bottom.z()) / span : 0.;
                return std::make_pair(Vec2d(s.bottom.head<2>() + t * (s.top - s.bottom).head<2>()), s.r_bottom + t * (s.r_top - s.r_bottom));
            };
            const auto [c0, r0] = at(z0);
            const auto [c1, r1] = at(z1);
            if ((c1 - c0).squaredNorm() < sqr(0.01)) {
                out.emplace_back(circle(c0, std::max(r0, r1)));
            } else {
                Points pts = circle(c0, r0).points;
                append(pts, circle(c1, r1).points);
                out.emplace_back(Geometry::convex_hull(std::move(pts)));
            }
        }
        const ExPolygons &object_slices = m_object.get_layer(int(i))->lslices;
        Polygons          out;
        for (size_t k = 0; k < parts.size(); ++k)
            if (!parts[k].empty())
                append(out, object_slices.empty() ? std::move(parts[k]) : diff(union_(parts[k]), offset(object_slices, float(scale_(gap(Segment::Clearance(k)))))));
        return union_(out);
    }

private:
    static Polygon circle(const Vec2d &center, double r)
    {
        const int n = std::clamp(int(std::ceil(2. * M_PI * r / 0.3)), 8, 32);
        Polygon   out;
        out.points.reserve(n);
        for (int k = 0; k < n; ++k) {
            const double a = 2. * M_PI * k / n;
            out.points.emplace_back(Point::new_scale(center.x() + r * std::cos(a), center.y() + r * std::sin(a)));
        }
        return out;
    }

    // The first layer whose top reaches z.
    size_t layer_at(double z) const
    {
        const auto it = std::lower_bound(m_top.begin(), m_top.end(), z);
        return std::min(size_t(it - m_top.begin()), m_top.size() - 1);
    }

    double gap(Segment::Clearance clearance) const
    {
        // A tip or a foot has to come closer to a sloping surface than a shaft: at the XY distance it would be cut off
        // before it reaches what it holds or stands on.
        return clearance == Segment::Clearance::Shaft ? m_xy_gap : clearance == Segment::Clearance::Tip ? std::min(m_top_gap, m_xy_gap) : 0.;
    }

    bool circle_hits(size_t layer, const Vec2d &center, double r, Segment::Clearance clearance = Segment::Clearance::Shaft) const
    {
        const AABBTreeLines::LinesDistancer<Linef> &d = m_collision[layer];
        if (d.get_lines().empty())
            return false;
        return d.distance_from_lines<true>(Vec2d(scale_(center.x()), scale_(center.y()))) < scale_(r + gap(clearance));
    }

    bool collides(const Segment &s) const
    {
        const size_t lo   = layer_at(s.bottom.z());
        const size_t hi   = layer_at(s.top.z());
        const double span = s.top.z() - s.bottom.z();
        for (size_t i = lo; i <= hi; ++i) {
            const double z = std::clamp(0.5 * (m_bottom[i] + m_top[i]), s.bottom.z(), s.top.z());
            const double t = span > EPSILON ? (z - s.bottom.z()) / span : 0.;
            if (circle_hits(i, s.bottom.head<2>() + t * (s.top - s.bottom).head<2>(), s.r_bottom + t * (s.r_top - s.r_bottom), s.clearance))
                return true;
        }
        return false;
    }

    // Where a stick stands on the object: the height of the surface, and the height its shaft starts to narrow at.
    struct Footing
    {
        double z_land;
        double z_foot;
    };

    // The top of the object straight below xy, or nothing where there is only the bed or an edge that cannot hold a foot.
    std::optional<double> object_top_below(const Vec2d &xy, double z_from) const
    {
        const Vec2d p(scale_(xy.x()), scale_(xy.y()));
        for (int i = int(layer_at(z_from)); i >= 0; --i)
            // Being next to the object is not standing on it: the middle of the tip has to be over it.
            if (const auto &d = m_collision[size_t(i)]; !d.get_lines().empty() && d.distance_from_lines<true>(p) < -scale_(0.5 * m_tip_r))
                return holds_foot(size_t(i), xy) ? std::make_optional(m_top[size_t(i)]) : std::nullopt;
        return std::nullopt;
    }

    // Whether the first layer of a foot wide enough to be printed has the object under it. On a slope the object beside
    // the foot cuts into its first layers, so that may be a few layers above the given one, where the middle lands.
    bool holds_foot(size_t layer, const Vec2d &xy) const
    {
        const double widening = (m_shaft_r - m_tip_r) / m_tip_length;
        for (size_t i = layer + 1; i < std::min(layer + 5, m_top.size()); ++i) {
            const Polygon foot = circle(xy, std::min(m_shaft_r, m_tip_r + widening * (m_top[i] - m_top[layer])));
            BoundingBox   bbox = get_extents(foot);
            bbox.offset(SCALED_EPSILON);
            const Polygons beside = ClipperUtils::clip_clipper_polygons_with_subject_bbox(m_object.get_layer(int(i))->lslices, bbox);
            if (const ExPolygons printed = printed_part(diff_ex(Polygons { foot }, beside), m_half_line); !printed.empty())
                return is_held(printed, ClipperUtils::clip_clipper_polygons_with_subject_bbox(m_ground[i - 1], bbox));
        }
        return false;
    }

    std::optional<Footing> find_footing(const Vec2d &xy, double z_from) const
    {
        const std::optional<double> z_land = object_top_below(xy, z_from);
        if (!z_land)
            return std::nullopt;
        const int    hit    = first_hit_below(xy, m_shaft_r, z_from);
        const double z_foot = std::max(*z_land + m_tip_length, hit < 0 ? 0. : m_top[size_t(hit)]);
        // The shaft narrows where the object comes closer than the XY distance. Next to a steep wall that is long
        // before it lands, and so long a cone would stand on a needle.
        if (z_foot > z_from || z_foot - *z_land > m_tip_length + 2. * (m_shaft_r + m_xy_gap))
            return std::nullopt;
        return Footing { *z_land, z_foot };
    }

    void add_footed_shaft(const Vec2d &xy, double z_from, const Footing &footing)
    {
        const Vec3d foot(xy.x(), xy.y(), footing.z_foot);
        if (z_from > footing.z_foot)
            m_segments.push_back({ Vec3d(xy.x(), xy.y(), z_from), foot, m_shaft_r, m_shaft_r });
        m_segments.push_back({ foot, Vec3d(xy.x(), xy.y(), footing.z_land), m_shaft_r, m_tip_r, Segment::Clearance::Foot });
        if (z_from - footing.z_foot > 2. * m_shaft_r)
            m_trunks.push_back({ xy, footing.z_foot, z_from });
    }

    // Where the object is too close below the contact for a shaft: two cones, base to base.
    void stand_between(const Vec2d &xy, double z_tip)
    {
        const double layer_height = m_top[layer_at(z_tip)] - m_bottom[layer_at(z_tip)];
        const std::optional<double> z_land = m_on_plate_only ? std::nullopt : object_top_below(xy, z_tip - layer_height);
        if (!z_land || z_tip - *z_land < 2. * layer_height || z_tip - *z_land > 2. * m_tip_length + 2. * (m_shaft_r + m_xy_gap))
            return;
        const double half = 0.5 * (z_tip - *z_land);
        const double r    = m_tip_r + (m_shaft_r - m_tip_r) * std::min(1., half / m_tip_length);
        const Vec3d  middle(xy.x(), xy.y(), *z_land + half);
        m_segments.push_back({ Vec3d(xy.x(), xy.y(), z_tip), middle, m_tip_r, r, Segment::Clearance::Tip });
        m_segments.push_back({ middle, Vec3d(xy.x(), xy.y(), *z_land), r, m_tip_r, Segment::Clearance::Foot });
    }

    // The highest layer at or below z_from that a shaft at xy would run into, or -1 down to the bed.
    int first_hit_below(const Vec2d &xy, double r, double z_from) const
    {
        for (int i = int(layer_at(z_from)); i >= 0; --i)
            if (circle_hits(size_t(i), xy, r))
                return i;
        return -1;
    }

    // A branch from under the contact cone down to the nearest trunk it can reach.
    bool join_trunk(const Vec2d &xy, const Segment &cone)
    {
        const double cone_bottom = cone.bottom.z();
        const double branch_r    = std::max(m_tip_r, 0.75 * m_shaft_r);
        Trunk       *best        = nullptr;
        Segment      best_branch {};
        double       best_d      = std::numeric_limits<double>::max();
        for (Trunk &t : m_trunks) {
            const double d = (t.xy - xy).norm();
            if (d > m_branch_reach || d >= best_d || t.branches >= MAX_BRANCHES_PER_TRUNK)
                continue;
            const double z_knot = cone_bottom - d / m_tan_branch;
            if (z_knot < t.z_lo + 2. * m_shaft_r || z_knot > t.z_hi - m_shaft_r)
                continue;
            const Segment branch { cone.bottom, Vec3d(t.xy.x(), t.xy.y(), z_knot), branch_r, branch_r };
            if (collides(cone) || collides(branch))
                continue;
            best        = &t;
            best_branch = branch;
            best_d      = d;
        }
        if (best == nullptr)
            return false;
        m_segments.push_back(cone);
        m_segments.push_back(best_branch);
        ++best->branches;
        return true;
    }

    // A joint that steps the shaft sideways, around the object below, onto a clear way to the bed, or over a spot of the
    // object it can stand on.
    struct Joint
    {
        Vec2d                  xy;
        double                 z;
        Segment::Clearance     clearance;
        std::optional<Footing> footing; // none on the bed
    };

    std::optional<Joint> find_joint(const Vec2d &xy, double z_from, Segment::Clearance clearance, bool onto_object) const
    {
        constexpr int directions = 12;
        const double  step       = std::max(2. * m_shaft_r, 1.);
        for (double d = step; d <= m_branch_reach + EPSILON; d += step) {
            const double z_joint = z_from - d / m_tan_branch;
            if (z_joint < m_root_top + m_shaft_r)
                break;
            for (int k = 0; k < directions; ++k) {
                const double a = 2. * M_PI * k / directions;
                const Vec2d  q = xy + d * Vec2d(std::cos(a), std::sin(a));
                if (collides({ Vec3d(xy.x(), xy.y(), z_from), Vec3d(q.x(), q.y(), z_joint), m_shaft_r, m_shaft_r, clearance }))
                    continue;
                if (onto_object) {
                    if (std::optional<Footing> footing = find_footing(q, z_joint))
                        return Joint { q, z_joint, clearance, footing };
                } else if (first_hit_below(q, m_shaft_r, z_joint) < 0)
                    return Joint { q, z_joint, clearance, std::nullopt };
            }
        }
        return std::nullopt;
    }

    void add_root(const Vec2d &xy, double z_from)
    {
        if (m_root_h <= 0.)
            return;
        const double disk_top = std::min(m_root_h, z_from);
        m_segments.push_back({ Vec3d(xy.x(), xy.y(), disk_top), Vec3d(xy.x(), xy.y(), 0.), m_root_r, m_root_r });
    }

    void add_grounded_shaft(const Vec2d &xy, double z_from)
    {
        const Vec3d top(xy.x(), xy.y(), z_from);
        if (z_from > m_root_top) {
            m_segments.push_back({ top, Vec3d(xy.x(), xy.y(), m_root_top), m_shaft_r, m_shaft_r });
            if (m_root_h > 0.)
                m_segments.push_back({ Vec3d(xy.x(), xy.y(), m_root_top), Vec3d(xy.x(), xy.y(), m_root_h), m_shaft_r, m_root_r });
            else
                m_segments.push_back({ Vec3d(xy.x(), xy.y(), m_root_top), Vec3d(xy.x(), xy.y(), 0.), m_shaft_r, m_shaft_r });
            m_trunks.push_back({ xy, m_root_top, z_from });
        } else {
            m_segments.push_back({ top, Vec3d(xy.x(), xy.y(), std::min(m_root_h, z_from)), m_shaft_r, m_root_r });
        }
        add_root(xy, z_from);
    }

    const PrintObject &m_object;
    double m_tip_r, m_tip_length, m_shaft_r, m_root_r, m_root_h, m_root_top;
    double m_spacing, m_tan_branch, m_branch_reach, m_brace_spacing;
    double m_top_gap, m_xy_gap;
    bool   m_branching, m_bracing, m_on_plate_only;
    float  m_half_line;

    std::vector<double>                                m_bottom;
    std::vector<double>                                m_top;
    std::vector<AABBTreeLines::LinesDistancer<Linef>> m_collision;
    // What of the object a stick can stand on: a spur thinner than a line is in the slices but is not printed.
    std::vector<Polygons>                              m_ground;
    std::vector<Segment>                               m_segments;
    std::vector<Trunk>                                 m_trunks;
};

// Whether a contact lies in one of the painted or modifier areas of its layer.
bool inside_areas(const std::vector<Polygons> &areas, const StickForest &forest, const Vec3d &p)
{
    if (areas.empty())
        return false;
    for (size_t i = 0; i < std::min(areas.size(), forest.layer_count()); ++i)
        if (p.z() <= forest.layer_top(i) + EPSILON) {
            const Point pt = Point::new_scale(p.x(), p.y());
            for (size_t k : { i, i > 0 ? i - 1 : i })
                for (const Polygon &poly : areas[k])
                    if (poly.contains(pt))
                        return true;
            return false;
        }
    return false;
}

// Removes every island that has neither support nor object under it, from the bed up, so that what would have stood on
// it goes too. What is too narrow to be printed holds nothing.
void remove_unsupported_islands(const StickForest &forest, std::vector<Polygons> &slices)
{
    size_t removed = 0;
    for (size_t i = 0; i < slices.size(); ++i) {
        if (slices[i].empty())
            continue;
        Polygons below;
        if (i > 0) {
            below = forest.ground(i - 1);
            append(below, slices[i - 1]);
            below = union_(below);
        }
        ExPolygons kept;
        // An island may fall apart into the pieces that are printed.
        for (ExPolygon &island : printed_part(union_ex(slices[i]), forest.half_line()))
            if (i == 0 || is_held({ island }, below))
                kept.emplace_back(std::move(island));
            else
                ++removed;
        slices[i] = union_(to_polygons(std::move(kept)));
    }
    if (removed > 0)
        BOOST_LOG_TRIVIAL(info) << "Stick supports: " << removed << " islands with nothing under them removed";
}

} // namespace

void generate_stick_support(PrintObject &object, const std::function<void()> &throw_on_cancel)
{
    if (object.layer_count() == 0)
        return;
    const PrintObjectConfig &cfg       = object.config();
    const Transform3d        trafo     = object.trafo_sliced();
    const ModelObject       &model_obj = *object.model_object();

    StickForest forest(object);

    std::vector<Vec3d> contacts;
    // The user's own contacts come first: they claim their spot before any generated one.
    for (const StickSupportPoint &p : model_obj.stick_support_points)
        contacts.emplace_back(trafo * p.pos.cast<double>());

    const bool automatic = cfg.support_type.value == stStickAuto;
    std::vector<Polygons> enforcers = object.slice_support_enforcers();
    object.project_and_append_custom_facets(false, EnforcerBlockerType::ENFORCER, enforcers);
    if (automatic || std::any_of(enforcers.begin(), enforcers.end(), [](const Polygons &p) { return !p.empty(); })) {
        indexed_triangle_set its;
        for (const ModelVolume *volume : model_obj.volumes)
            if (volume->is_model_part()) {
                indexed_triangle_set part = volume->mesh().its;
                its_transform(part, trafo * volume->get_matrix(), true);
                its_merge(its, part);
            }
        StickSupport::ContactSettings settings;
        settings.overhang_angle_deg = cfg.support_threshold_angle.value > 0 ? cfg.support_threshold_angle.value : 30.;
        settings.spacing            = cfg.stick_support_spacing.value;
        settings.min_z              = forest.layer_top(0);
        std::vector<Polygons> blockers = object.slice_support_blockers();
        object.project_and_append_custom_facets(false, EnforcerBlockerType::BLOCKER, blockers);
        for (const Vec3f &p : StickSupport::contact_points(its, settings)) {
            const Vec3d pd = p.cast<double>();
            // Automatic: everywhere but where the user blocked it. Manual: only where the user asked for it.
            if (automatic ? !inside_areas(blockers, forest, pd) : inside_areas(enforcers, forest, pd))
                contacts.push_back(pd);
        }
    }

    // The highest contacts become trunks first, so the ones below can branch onto them.
    std::stable_sort(contacts.begin(), contacts.end(), [](const Vec3d &a, const Vec3d &b) { return a.z() > b.z(); });
    for (const Vec3d &c : contacts) {
        forest.add_contact(c);
        throw_on_cancel();
    }
    forest.add_braces();

    std::vector<Polygons> slices(forest.layer_count());
    tbb::parallel_for(tbb::blocked_range<size_t>(0, slices.size()), [&forest, &slices](const tbb::blocked_range<size_t> &range) {
        for (size_t i = range.begin(); i < range.end(); ++i)
            slices[i] = forest.slice(i);
    });
    throw_on_cancel();
    remove_unsupported_islands(forest, slices);

    BOOST_LOG_TRIVIAL(info) << "Stick supports: " << contacts.size() << " contacts";
    generate_support_from_layer_areas(object, std::move(slices));
}

} // namespace Slic3r

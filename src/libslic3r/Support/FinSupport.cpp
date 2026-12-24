#include "FinSupport.hpp"

#include "SupportCommon.hpp"
#include "libslic3r/AABBTreeLines.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Polyline.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"

#include <boost/log/trivial.hpp>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace Slic3r {

namespace {

// Fins lie on the lines of a grid: along X at y = c (orientation 0) or along Y at x = c (orientation 1).
// A position on a line is its other coordinate, s, in mm.
struct FinLine
{
    int     orientation;
    coord_t c;

    bool operator<(const FinLine &rhs) const { return orientation != rhs.orientation ? orientation < rhs.orientation : c < rhs.c; }
};

using Interval = std::pair<double, double>;

// The stretch of an overhang's underside a fin holds, from s_lo to s_hi on its line.
struct Fin
{
    FinLine line;
    double  s_lo;
    double  s_hi;
    // -1: it starts from a wall of the object at s_lo, +1: at s_hi, 0: it hangs free and narrows towards its middle.
    int     anchor;
    double  z_contact;
};

Vec2d point_on(const FinLine &line, double s)
{
    const double c = unscale<double>(line.c);
    return line.orientation == 0 ? Vec2d(s, c) : Vec2d(c, s);
}

Vec2d scaled_vec(const Vec2d &p) { return Vec2d(scale_(p.x()), scale_(p.y())); }

class FinGenerator
{
public:
    explicit FinGenerator(PrintObject &object) : m_object(object)
    {
        const PrintObjectConfig &cfg = object.config();
        m_thickness  = std::max(cfg.fin_support_thickness.value, 0.2);
        m_spacing    = std::max(cfg.fin_support_spacing.value, 2. * m_thickness);
        m_tan_slope  = std::tan(Geometry::deg2rad(std::clamp(double(cfg.fin_support_angle.value), 0., 75.)));
        m_base_width = std::max(cfg.fin_support_base_width.value, m_thickness);
        m_teeth      = cfg.fin_support_break_points.value;
        m_teeth_band = cfg.fin_support_break_height.value;
        m_tooth      = std::max(cfg.fin_support_tooth_length.value, 0.2);
        m_top_gap    = cfg.support_top_z_distance.value;
        m_bottom_gap = cfg.support_bottom_z_distance.value;
        m_xy_gap     = cfg.support_object_xy_distance.value;
        m_plate_only = cfg.support_on_build_plate_only.value;
        m_threshold  = cfg.support_threshold_angle.value > 0 ? cfg.support_threshold_angle.value : 30.;
        m_automatic  = cfg.support_type.value == stFinAuto;

        const size_t n = object.layer_count();
        m_print_z.resize(n);
        m_bottom_z.resize(n);
        m_walls.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const Layer *layer = object.get_layer(int(i));
            m_print_z[i]       = layer->print_z;
            m_bottom_z[i]      = layer->print_z - layer->height;
        }
        tbb::parallel_for(tbb::blocked_range<size_t>(0, n), [this](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i < range.end(); ++i)
                if (const ExPolygons &slices = m_object.get_layer(int(i))->lslices; !slices.empty())
                    m_walls[i] = AABBTreeLines::LinesDistancer<Linef>(to_linesf(slices));
        });
    }

    // The fins under every overhang, one set of areas per object layer.
    std::vector<Polygons> generate(const std::function<void()> &throw_on_cancel)
    {
        const size_t n = m_print_z.size();
        std::vector<ExPolygons> contacts = contact_areas();
        throw_on_cancel();

        std::vector<Fin> fins;
        for (size_t i = 1; i < n; ++i)
            for (const ExPolygon &region : contacts[i])
                add_region_fins(region, i, fins);
        throw_on_cancel();

        std::vector<std::map<FinLine, std::vector<Interval>>> lines(n);
        for (const Fin &fin : fins)
            add_column(fin, lines);
        throw_on_cancel();
        BOOST_LOG_TRIVIAL(info) << "Fin supports: " << fins.size() << " fins";

        std::vector<Polygons> areas(n);
        tbb::parallel_for(tbb::blocked_range<size_t>(0, n), [this, &lines, &areas](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i < range.end(); ++i)
                areas[i] = rasterize(i, lines[i]);
        });
        return areas;
    }

private:
    // How far a layer may step out over the one below before it needs support.
    double overhang_step(size_t layer) const
    {
        const double height = m_print_z[layer] - m_bottom_z[layer];
        return height / std::tan(Geometry::deg2rad(std::clamp(m_threshold, 1., 89.)));
    }

    double wall_distance(size_t layer, const Vec2d &p) const
    {
        const AABBTreeLines::LinesDistancer<Linef> &walls = m_walls[layer];
        if (walls.get_lines().empty())
            return std::numeric_limits<double>::max();
        return unscale<double>(walls.distance_from_lines<false>(scaled_vec(p)));
    }

    bool inside_object(size_t layer, const Vec2d &p) const
    {
        const AABBTreeLines::LinesDistancer<Linef> &walls = m_walls[layer];
        return !walls.get_lines().empty() && walls.outside(scaled_vec(p)) < 0;
    }

    // The underside of each layer that needs support: what overhangs the layer below by more than the threshold
    // angle allows, and what support enforcers cover, less what support blockers cover.
    std::vector<ExPolygons> contact_areas() const
    {
        const size_t n = m_print_z.size();
        std::vector<Polygons> enforcers = m_object.slice_support_enforcers();
        m_object.project_and_append_custom_facets(false, EnforcerBlockerType::ENFORCER, enforcers);
        std::vector<Polygons> blockers = m_object.slice_support_blockers();
        m_object.project_and_append_custom_facets(false, EnforcerBlockerType::BLOCKER, blockers);

        std::vector<ExPolygons> contacts(n);
        tbb::parallel_for(tbb::blocked_range<size_t>(1, std::max<size_t>(n, 1)), [&](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                const ExPolygons &slices = m_object.get_layer(int(i))->lslices;
                const ExPolygons &below  = m_object.get_layer(int(i) - 1)->lslices;
                const float       step   = scaled<float>(overhang_step(i));
                ExPolygons        need;
                if (m_automatic)
                    need = diff_ex(slices, offset(below, step));
                if (i < enforcers.size() && !enforcers[i].empty())
                    append(need, diff_ex(intersection_ex(slices, enforcers[i]), offset(below, 0.5f * step)));
                if (m_automatic && i < blockers.size() && !blockers[i].empty())
                    need = diff_ex(need, blockers[i]);
                // On a gentle slope each layer steps out past the one below by a strip far thinner than a fin, so
                // keep thin strips: their fins stack into a wall under the slope. Drop only specks.
                ExPolygons merged = union_ex(need);
                merged.erase(std::remove_if(merged.begin(), merged.end(),
                                            [](const ExPolygon &island) { return island.area() < scaled<double>(0.1) * scaled<double>(0.1); }),
                             merged.end());
                contacts[i] = std::move(merged);
            }
        });
        return contacts;
    }

    // The fins of one overhang region on layer `layer`: the pieces of the grid lines that cross it. A piece that starts
    // at the wall below runs out from it; one that runs along the wall is left to the crossing lines. A region away
    // from any wall keeps the lines across its narrow side.
    void add_region_fins(const ExPolygon &region, size_t layer, std::vector<Fin> &out) const
    {
        const BoundingBox bb        = get_extents(region);
        const int         narrow    = bb.size().x() < bb.size().y() ? 0 : 1;
        const double      near      = overhang_step(layer) + 0.5;
        const double      z_contact = m_bottom_z[layer];
        if (z_contact - m_top_gap < m_print_z.front() - EPSILON)
            return;

        auto pieces_on = [&](const FinLine &line, bool any_piece) {
            const coord_t margin = scaled<coord_t>(1.);
            Polyline      across;
            if (line.orientation == 0)
                across.points = { Point(bb.min.x() - margin, line.c), Point(bb.max.x() + margin, line.c) };
            else
                across.points = { Point(line.c, bb.min.y() - margin), Point(line.c, bb.max.y() + margin) };
            const int axis = line.orientation == 0 ? 0 : 1;
            for (const Polyline &piece : intersection_pl(across, region)) {
                if (piece.size() < 2)
                    continue;
                double lo = unscale<double>(piece.front()(axis));
                double hi = unscale<double>(piece.back()(axis));
                if (lo > hi)
                    std::swap(lo, hi);
                if (hi - lo < 0.01)
                    continue;
                Fin fin { line, lo, hi, 0, z_contact };
                if (!any_piece) {
                    const double d_lo = wall_distance(layer - 1, point_on(line, lo));
                    const double d_hi = wall_distance(layer - 1, point_on(line, hi));
                    if (std::min(d_lo, d_hi) <= near) {
                        if (std::abs(d_lo - d_hi) < 0.5 * (hi - lo))
                            continue;
                        fin.anchor = d_lo < d_hi ? -1 : 1;
                    } else if (line.orientation != narrow)
                        continue;
                }
                out.push_back(fin);
            }
        };

        const size_t before = out.size();
        for (int orientation : { 0, 1 }) {
            const double lo = unscale<double>(orientation == 0 ? bb.min.y() : bb.min.x());
            const double hi = unscale<double>(orientation == 0 ? bb.max.y() : bb.max.x());
            for (double c = std::ceil(lo / m_spacing) * m_spacing; c <= hi; c += m_spacing)
                pieces_on({ orientation, scaled<coord_t>(c) }, false);
        }
        if (out.size() == before) {
            // Smaller than the grid: a fin through its middle.
            const Point center = bb.center();
            pieces_on({ 0, center.y() }, false);
            pieces_on({ 1, center.x() }, false);
            if (out.size() == before)
                pieces_on(narrow == 0 ? FinLine { 0, center.y() } : FinLine { 1, center.x() }, true);
        }
    }

    // A fin from under its overhang down to the plate, narrowing at the fin slope to the base width. It stops on the
    // object below a bottom Z distance short of it, or is dropped when supports may only stand on the plate.
    void add_column(const Fin &fin, std::vector<std::map<FinLine, std::vector<Interval>>> &lines) const
    {
        const double fin_top = fin.z_contact - m_top_gap;
        int          j = int(std::upper_bound(m_print_z.begin(), m_print_z.end(), fin_top + EPSILON) - m_print_z.begin()) - 1;
        if (j < 0)
            return;
        const double length = fin.s_hi - fin.s_lo;
        const double middle = 0.5 * (fin.s_lo + fin.s_hi);
        const double narrowest = std::min(m_base_width, length);
        const double taper     = m_tan_slope * (fin.anchor == 0 ? 2. : 1.);

        std::vector<std::pair<int, Interval>> column;
        int                                   rests_on = -1;
        for (; j >= 0; --j) {
            const double width = std::clamp(length - (fin_top - m_print_z[j]) * taper, narrowest, length);
            const Interval span = fin.anchor < 0 ? Interval(fin.s_lo, fin.s_lo + width) :
                                  fin.anchor > 0 ? Interval(fin.s_hi - width, fin.s_hi) :
                                                   Interval(middle - 0.5 * width, middle + 0.5 * width);
            if (inside_object(size_t(j), point_on(fin.line, 0.5 * (span.first + span.second)))) {
                rests_on = j;
                break;
            }
            column.emplace_back(j, span);
        }
        if (rests_on >= 0) {
            if (m_plate_only)
                return;
            const double floor_z = m_print_z[rests_on] + m_bottom_gap;
            while (!column.empty() && m_bottom_z[size_t(column.back().first)] < floor_z - EPSILON)
                column.pop_back();
        }

        const double teeth_from = fin_top - m_teeth_band;
        const double period     = 2. * m_tooth;
        for (const auto &[layer, span] : column) {
            std::vector<Interval> &dst = lines[size_t(layer)][fin.line];
            if (m_teeth && m_print_z[size_t(layer)] > teeth_from + EPSILON && span.second - span.first > period) {
                // Teeth on a grid of their own along the line, so the teeth of neighbouring layers stack.
                for (double s = std::floor(span.first / period) * period; s < span.second; s += period) {
                    const double a = std::max(s, span.first);
                    const double b = std::min(s + m_tooth, span.second);
                    if (b - a > 0.25 * m_tooth)
                        dst.emplace_back(a, b);
                }
            } else
                dst.push_back(span);
        }
    }

    Polygons rasterize(size_t layer, std::map<FinLine, std::vector<Interval>> &lines) const
    {
        const double half = 0.5 * m_thickness;
        Polygons     walls;
        for (auto &[line, spans] : lines) {
            if (spans.empty())
                continue;
            auto emit = [&](Interval span) {
                if (span.second - span.first < m_thickness) {
                    const double mid = 0.5 * (span.first + span.second);
                    span             = { mid - half, mid + half };
                }
                const Vec2d p0 = point_on(line, span.first);
                const Vec2d p1 = point_on(line, span.second);
                const Vec2d side = line.orientation == 0 ? Vec2d(0., half) : Vec2d(half, 0.);
                Polygon     wall;
                for (const Vec2d &p : std::array<Vec2d, 4> { Vec2d(p0 - side), Vec2d(p1 - side), Vec2d(p1 + side), Vec2d(p0 + side) })
                    wall.points.push_back(Point::new_scale(p.x(), p.y()));
                if (!wall.is_counter_clockwise())
                    wall.reverse();
                walls.push_back(std::move(wall));
            };
            std::sort(spans.begin(), spans.end());
            Interval current = spans.front();
            for (const Interval &span : spans)
                if (span.first <= current.second + 0.01)
                    current.second = std::max(current.second, span.second);
                else {
                    emit(current);
                    current = span;
                }
            emit(current);
        }
        if (walls.empty())
            return {};
        return diff(union_(walls), offset(m_object.get_layer(int(layer))->lslices, scaled<float>(m_xy_gap)));
    }

    PrintObject &m_object;
    double       m_thickness, m_spacing, m_tan_slope, m_base_width, m_teeth_band, m_tooth;
    double       m_top_gap, m_bottom_gap, m_xy_gap, m_threshold;
    bool         m_teeth, m_plate_only, m_automatic;

    std::vector<double>                               m_print_z;
    std::vector<double>                               m_bottom_z;
    std::vector<AABBTreeLines::LinesDistancer<Linef>> m_walls;
};

} // namespace

void generate_fin_support(PrintObject &object, const std::function<void()> &throw_on_cancel)
{
    if (object.layer_count() < 2)
        return;
    std::vector<Polygons> areas = FinGenerator(object).generate(throw_on_cancel);
    throw_on_cancel();
    generate_support_from_layer_areas(object, std::move(areas));
}

} // namespace Slic3r

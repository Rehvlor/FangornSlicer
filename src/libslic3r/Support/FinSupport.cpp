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

// A fin bracing a leaning wall, on the line through `origin` along the wall's outward normal `n`; `u` runs along the
// wall. A position s on it is the point origin + s n. Its column lists, from the top layer down, the span it covers.
struct Brace
{
    // Where the brace touches its wall: the middle of the gap it crosses, and how far the wall leans out per mm of height.
    struct Pin
    {
        double z;
        double s;
        double lean;
    };

    Vec2d                                 origin { 0., 0. };
    Vec2d                                 u { 1., 0. };
    Vec2d                                 n { 0., 1. };
    double                                s_min { 0. };
    double                                s_max { 0. };
    std::vector<std::pair<int, Interval>> column;
    double                                z_lo { 0. };
    double                                z_hi { 0. };
    std::vector<Pin>                      pins;

    Vec2d point(double s) const { return origin + n * s; }
};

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
        // Pins longer than they are thick: over a shorter gap the layers are too coarse for a pin to rise to its wall.
        m_pin_gap    = std::max(m_xy_gap, 1.5 * m_thickness);
        m_plate_only = cfg.support_on_build_plate_only.value;
        m_threshold  = cfg.support_threshold_angle.value > 0 ? cfg.support_threshold_angle.value : 30.;
        m_automatic  = cfg.support_type.value == stFinAuto;
        m_pins       = std::max(cfg.fin_support_pins.value, 1);
        m_braces     = std::max(cfg.fin_support_brace_count.value, 1);
        m_margin     = std::max(cfg.fin_support_brace_margin.value, 0.);

        const size_t n = object.layer_count();
        m_print_z.resize(n);
        m_bottom_z.resize(n);
        m_walls.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const Layer *layer = object.get_layer(int(i));
            m_print_z[i]       = layer->print_z;
            m_bottom_z[i]      = layer->print_z - layer->height;
        }
        m_brace_top = m_automatic && n > 0 ? 0.01 * cfg.fin_support_brace_height.value * m_print_z.back() : 0.;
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

        std::vector<Brace> braces = leaning_wall_braces();
        throw_on_cancel();
        BOOST_LOG_TRIVIAL(info) << "Fin supports: " << braces.size() << " fins on leaning walls";

        std::vector<Polygons> areas(n);
        tbb::parallel_for(tbb::blocked_range<size_t>(0, n), [&](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i < range.end(); ++i) {
                areas[i] = rasterize(i, lines[i]);
                if (Polygons brace = draw_braces(i, braces); !brace.empty())
                    areas[i] = union_(areas[i], brace);
            }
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

    // What a layer steps out over the layer below, however little: the strips along the walls that lean outwards.
    ExPolygons lean_strips(size_t layer) const
    {
        ExPolygons strips = diff_ex(m_object.get_layer(int(layer))->lslices, offset(m_object.get_layer(int(layer) - 1)->lslices, scaled<float>(0.01)));
        strips.erase(std::remove_if(strips.begin(), strips.end(),
                                    [](const ExPolygon &island) { return island.area() < scaled<double>(0.1) * scaled<double>(0.1); }),
                     strips.end());
        return strips;
    }

    // The fins bracing the walls that lean outwards, up to the brace height. The strips the layers step out by make up
    // one band per leaning wall; the wall runs along the long edges of the strips. Each wall gets its count of fins at
    // right angles to it, the first and the last the end margin in from its ends and the others evenly between.
    std::vector<Brace> leaning_wall_braces() const
    {
        std::vector<Brace> out;
        const size_t       n = m_print_z.size();
        std::vector<ExPolygons> strips(n);
        size_t                  top = 0;
        for (size_t i = 1; i < n && m_bottom_z[i] <= m_brace_top + EPSILON; ++i)
            top = i;
        if (top == 0)
            return out;
        tbb::parallel_for(tbb::blocked_range<size_t>(1, top + 1), [&](const tbb::blocked_range<size_t> &range) {
            for (size_t i = range.begin(); i < range.end(); ++i)
                strips[i] = lean_strips(i);
        });
        ExPolygons all;
        for (const ExPolygons &layer : strips)
            append(all, layer);
        if (all.empty())
            return out;
        const ExPolygons bands = union_ex(offset_ex(all, scaled<float>(0.1)));
        BoundingBox object_bb = get_extents(m_object.get_layer(0)->lslices);
        for (size_t i = 1; i <= top; ++i)
            object_bb.merge(get_extents(m_object.get_layer(int(i))->lslices));

        for (const ExPolygon &band : bands) {
            // The wall's direction: the mean direction of the strips' edges, weighted by length, as the long edges of a
            // thin strip run along the wall.
            double  mxx = 0., mxy = 0., myy = 0.;
            Point   strip_center(0, 0);
            double  strip_area = 0.;
            size_t  sample     = 0;
            for (size_t i = 1; i <= top; ++i)
                for (const ExPolygon &strip : strips[i]) {
                    if (!band.contains(strip.contour.centroid()))
                        continue;
                    for (const Line &edge : strip.contour.lines()) {
                        const Vec2d  e   = (edge.b - edge.a).cast<double>() * SCALING_FACTOR;
                        const double len = e.norm();
                        if (len > EPSILON) {
                            mxx += e.x() * e.x() / len;
                            mxy += e.x() * e.y() / len;
                            myy += e.y() * e.y() / len;
                        }
                    }
                    if (const double a = strip.area(); a > strip_area) {
                        strip_area   = a;
                        strip_center = strip.contour.centroid();
                        sample       = i;
                    }
                }
            if (sample == 0)
                continue;
            const double angle = 0.5 * std::atan2(2. * mxy, mxx - myy);
            const Vec2d  u(std::cos(angle), std::sin(angle));
            Vec2d        nrm(-u.y(), u.x());
            const Point  object_center = get_extents(m_object.get_layer(int(sample))->lslices).center();
            if (nrm.dot((strip_center - object_center).cast<double>()) < 0.)
                nrm = -nrm;

            double t_lo = std::numeric_limits<double>::max(), t_hi = std::numeric_limits<double>::lowest();
            for (const Point &pt : band.contour.points) {
                const double t = u.dot(unscale(pt));
                t_lo = std::min(t_lo, t);
                t_hi = std::max(t_hi, t);
            }
            double s_lo = std::numeric_limits<double>::max(), s_hi = std::numeric_limits<double>::lowest();
            for (const Point &pt : { object_bb.min, object_bb.max, Point(object_bb.min.x(), object_bb.max.y()), Point(object_bb.max.x(), object_bb.min.y()) }) {
                const double sv = nrm.dot(unscale(pt));
                s_lo = std::min(s_lo, sv);
                s_hi = std::max(s_hi, sv);
            }
            s_lo -= 1.;
            s_hi += 1. + m_pin_gap + m_thickness + m_brace_top * m_tan_slope;

            std::vector<double> positions;
            const double        first = t_lo + m_margin, last = t_hi - m_margin;
            if (m_braces == 1 || last <= first)
                positions.push_back(0.5 * (t_lo + t_hi));
            else
                for (int k = 0; k < m_braces; ++k)
                    positions.push_back(first + (last - first) * k / (m_braces - 1));

            for (double t : positions)
                if (Brace brace = brace_at(t, u, nrm, s_lo, s_hi, band, strips, top); !brace.column.empty())
                    out.push_back(std::move(brace));
        }
        return out;
    }

    // Where the line of a brace crosses a layer's slices, as intervals of the position along the brace.
    std::vector<Interval> crossings(const Brace &brace, const ExPolygons &slices) const
    {
        Polyline across;
        across.points = { Point::new_scale(brace.point(brace.s_min)), Point::new_scale(brace.point(brace.s_max)) };
        std::vector<Interval> out;
        for (const Polyline &piece : intersection_pl(Polylines { across }, slices)) {
            if (piece.size() < 2)
                continue;
            double a = brace.n.dot(unscale(piece.front())), b = brace.n.dot(unscale(piece.back()));
            out.emplace_back(std::min(a, b), std::max(a, b));
        }
        return out;
    }

    // One brace: from the highest strip of its wall it crosses down to the plate, from the wall out to its outer edge,
    // which runs from the strip down and outwards at the fin slope.
    Brace brace_at(double t, const Vec2d &u, const Vec2d &nrm, double s_lo, double s_hi, const ExPolygon &band,
                   const std::vector<ExPolygons> &strips, size_t top) const
    {
        Brace brace;
        brace.origin = u * t;
        brace.n      = nrm;
        brace.u      = u;
        brace.s_min  = s_lo;
        brace.s_max  = s_hi;
        int    contact = -1;
        double s_top   = 0.;
        for (int i = int(top); i >= 1 && contact < 0; --i)
            for (const ExPolygon &strip : strips[size_t(i)]) {
                if (!band.contains(strip.contour.centroid()))
                    continue;
                for (const Interval &piece : crossings(brace, { strip }))
                    if (contact < 0 || piece.second > s_top) {
                        contact = i;
                        s_top   = piece.second;
                    }
            }
        if (contact < 0)
            return brace;
        const double fin_top = m_bottom_z[size_t(contact)] - m_top_gap;
        int          j = int(std::upper_bound(m_print_z.begin(), m_print_z.end(), fin_top + EPSILON) - m_print_z.begin()) - 1;
        double       wall     = s_top;
        int          rests_on = -1;
        // The top of the brace is a fin thickness wide beyond the gap the pins cross.
        const double s_edge   = s_top + m_pin_gap + m_thickness;
        for (; j >= 0; --j) {
            const double s_out = s_edge + (fin_top - m_print_z[size_t(j)]) * m_tan_slope;
            bool         blocked = false;
            double       found   = std::numeric_limits<double>::lowest();
            for (const Interval &in : crossings(brace, m_object.get_layer(j)->lslices)) {
                if (in.second <= s_top + 0.5)
                    found = std::max(found, in.second);
                else if (in.first < s_out)
                    blocked = true;
            }
            if (blocked) {
                rests_on = j;
                break;
            }
            if (found > std::numeric_limits<double>::lowest())
                wall = found;
            brace.column.emplace_back(j, Interval(std::min(wall, s_out - m_thickness), s_out));
        }
        if (rests_on >= 0) {
            if (m_plate_only) {
                brace.column.clear();
                return brace;
            }
            const double floor_z = m_print_z[size_t(rests_on)] + m_bottom_gap;
            while (!brace.column.empty() && m_bottom_z[size_t(brace.column.back().first)] < floor_z - EPSILON)
                brace.column.pop_back();
        }
        if (!brace.column.empty()) {
            brace.z_lo = m_bottom_z[size_t(brace.column.back().first)];
            brace.z_hi = m_print_z[size_t(brace.column.front().first)];
            add_pins(brace);
        }
        return brace;
    }

    // The pins of a brace, spread evenly up its height.
    void add_pins(Brace &brace) const
    {
        const int  last = int(brace.column.size()) - 1;
        const auto z_of = [&](int k) { return m_print_z[size_t(brace.column[size_t(k)].first)]; };
        const auto wall = [&](int k) { return brace.column[size_t(k)].second.first; };
        for (int i = 0; i < m_pins; ++i) {
            const double z = brace.z_lo + (i + 0.5) * (brace.z_hi - brace.z_lo) / m_pins;
            int          at = 0;
            while (at < last && z_of(at + 1) >= z)
                ++at;
            // The lean of the wall about a millimetre up and down from the pin.
            int up = at, down = at;
            while (up > 0 && z_of(up) < z + 1.)
                --up;
            while (down < last && z_of(down) > z - 1.)
                ++down;
            const double lean = up < down ? std::max(0., (wall(up) - wall(down)) / (z_of(up) - z_of(down))) : 0.;
            brace.pins.push_back({ z, wall(at) + 0.5 * m_pin_gap, lean });
        }
    }

    // The stretch of a brace's line a pin covers on a layer where the wall is at s = `wall`; empty where it does not
    // cross that layer. A pin is a bar one fin thickness high at right angles to its wall, so on a wall that leans out
    // it rises towards it. It reaches into the wall and into the brace.
    Interval pin_span(const Brace::Pin &pin, double wall, double z_mid, double layer_height) const
    {
        const double   edge = wall + m_pin_gap;
        const Interval whole(wall - 1., edge + m_thickness), none(0., 0.);
        const double   dz   = z_mid - pin.z;
        const double   half = 0.5 * m_thickness;
        // However thin the pin and coarse the layers, one layer crosses the gap.
        if (std::abs(dz) <= 0.5 * layer_height + EPSILON)
            return whole;
        if (pin.lean < 0.05)
            return std::abs(dz) <= half ? whole : none;
        const double middle = pin.s - dz / pin.lean;
        const double reach  = half * std::sqrt(1. + pin.lean * pin.lean) / pin.lean;
        const double lo = middle - reach, hi = middle + reach;
        // The upper side of the bar ends short of the brace, on the layer below; leave out what is too short to print.
        if (lo >= edge || hi < wall + 0.5 * m_thickness)
            return none;
        return { lo <= wall ? whole.first : lo, hi >= edge ? whole.second : hi };
    }

    // The braces of one layer. A brace keeps the pins' length away from the wall, and its pins cross that gap.
    Polygons draw_braces(size_t layer, const std::vector<Brace> &braces) const
    {
        const double z_mid = 0.5 * (m_bottom_z[layer] + m_print_z[layer]);
        Polygons     walls, pins;
        for (const Brace &brace : braces) {
            if (brace.column.empty() || int(layer) > brace.column.front().first || int(layer) < brace.column.back().first)
                continue;
            const Interval span = brace.column[size_t(brace.column.front().first - int(layer))].second;
            const Vec2d    side = brace.u * (0.5 * m_thickness);
            auto           bar  = [&](double from, double to) {
                const Vec2d p0 = brace.point(from), p1 = brace.point(to);
                Polygon     out;
                for (const Vec2d &p : std::array<Vec2d, 4> { Vec2d(p0 - side), Vec2d(p1 - side), Vec2d(p1 + side), Vec2d(p0 + side) })
                    out.points.push_back(Point::new_scale(p.x(), p.y()));
                if (!out.is_counter_clockwise())
                    out.reverse();
                return out;
            };
            walls.push_back(bar(span.first, span.second));
            for (const Brace::Pin &pin : brace.pins)
                if (const Interval reach = pin_span(pin, span.first, z_mid, m_print_z[layer] - m_bottom_z[layer]); reach.second > reach.first)
                    pins.push_back(bar(reach.first, reach.second));
        }
        const ExPolygons &slices = m_object.get_layer(int(layer))->lslices;
        Polygons          out;
        if (!walls.empty())
            out = diff(union_(walls), offset(slices, scaled<float>(m_pin_gap)));
        if (!pins.empty())
            append(out, diff(union_(pins), slices));
        return union_(out);
    }

    Polygons rasterize(size_t layer, std::map<FinLine, std::vector<Interval>> &lines) const
    {
        Polygons walls = draw(lines);
        if (walls.empty())
            return {};
        return diff(walls, offset(m_object.get_layer(int(layer))->lslices, scaled<float>(m_xy_gap)));
    }

    // The fins of a layer as rectangles, one per run of merged spans on each line.
    Polygons draw(std::map<FinLine, std::vector<Interval>> &lines) const
    {
        const double half = 0.5 * m_thickness;
        Polygons     walls;
        for (auto &[fin_line, spans] : lines) {
            if (spans.empty())
                continue;
            const FinLine &line = fin_line; // C++17 lambdas cannot capture a structured binding
            auto           emit = [&](Interval span) {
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
        return union_(walls);
    }

    PrintObject &m_object;
    double       m_thickness, m_spacing, m_tan_slope, m_base_width, m_teeth_band, m_tooth;
    double       m_top_gap, m_bottom_gap, m_xy_gap, m_pin_gap, m_threshold, m_brace_top;
    bool         m_teeth, m_plate_only, m_automatic;
    int          m_pins, m_braces;
    double       m_margin;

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

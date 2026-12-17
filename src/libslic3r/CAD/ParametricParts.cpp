#include "ParametricParts.hpp"

#include "libslic3r/MeshRepair.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Triangulation.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/libslic3r.h"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <set>
#include <unordered_map>
#include <utility>

namespace Slic3r {

namespace {

constexpr double PI_ = 3.14159265358979323846;
constexpr double FLAT = 0.005;     // how far the corners of a flat area may be from its plane
constexpr double OVERLAP = 0.01;   // how far a part goes into what it ends in, so that no skin is left between them
constexpr size_t MAX_LOOPS = 80;   // the largest; the rest stays in the body, as every part is a step of the history
constexpr size_t MAX_SURFACES = 20;

// An outline inside a flat area, where a hole or a part starts.
struct Loop
{
    std::vector<int>     points;    // in the direction of the triangles of the area
    std::vector<Vec3i32> cap;       // fills it, facing as the area does
    Vec3d                normal;    // of the area
    double               size{0.};
    int                  inner{-1}; // a triangle next to it on the part, and one on the area
    int                  outer{-1};
};

struct Component
{
    std::vector<int>    triangles;
    std::vector<size_t> starts; // the loops it starts at
    std::vector<size_t> holds;  // the loops inside its own flat areas
    BoundingBoxf3       box;
    double              volume{0.}; // negative for what is cut away
};

class Separator
{
public:
    explicit Separator(const indexed_triangle_set& its) : m_its(its) {}

    std::vector<MeshPart> run()
    {
        if (!connect())
            return {};
        find_loops();
        components();
        std::vector<size_t> order;
        if (!sort(order))
            return {};
        std::vector<MeshPart> out;
        for (size_t i : order)
            out.push_back(part(m_components[i], out.empty()));
        return out;
    }

private:
    const indexed_triangle_set&       m_its;
    std::vector<Vec3i32>              m_next; // the triangle across each side
    std::vector<Loop>                 m_loops;
    std::set<std::pair<int, int>>     m_borders; // sides of all loops, both ways
    std::vector<int>                  m_component; // of each triangle
    std::vector<Component>            m_components;

    Vec3d point(int i) const { return m_its.vertices[i].cast<double>(); }
    Vec3d area(int t) const
    {
        const Vec3i32& f = m_its.indices[t];
        return 0.5 * (point(f[1]) - point(f[0])).cross(point(f[2]) - point(f[0]));
    }

    // False unless every side belongs to two triangles, one each way.
    bool connect()
    {
        auto key = [](int a, int b) { return (uint64_t(uint32_t(a)) << 32) | uint32_t(b); };
        std::unordered_map<uint64_t, int> sides;
        sides.reserve(m_its.indices.size() * 3);
        for (size_t t = 0; t < m_its.indices.size(); ++t)
            for (int i = 0; i < 3; ++i)
                if (!sides.emplace(key(m_its.indices[t][i], m_its.indices[t][(i + 1) % 3]), int(t)).second)
                    return false;
        m_next.resize(m_its.indices.size());
        for (size_t t = 0; t < m_its.indices.size(); ++t)
            for (int i = 0; i < 3; ++i) {
                const auto it = sides.find(key(m_its.indices[t][(i + 1) % 3], m_its.indices[t][i]));
                if (it == sides.end())
                    return false;
                m_next[t][i] = it->second;
            }
        return true;
    }

    void find_loops()
    {
        const size_t        n = m_its.indices.size();
        std::vector<Vec3d>  areas(n);
        std::vector<int>    order(n), region(n, -1);
        for (size_t t = 0; t < n; ++t)
            areas[t] = area(int(t));
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&areas](int a, int b) { return areas[a].squaredNorm() > areas[b].squaredNorm(); });
        int regions = 0;
        for (int seed : order) {
            if (region[seed] >= 0 || areas[seed].norm() < 1e-6)
                continue;
            const Vec3d normal = areas[seed].normalized(), origin = point(m_its.indices[seed][0]);
            auto flat = [&](int t) {
                for (int v : { m_its.indices[t][0], m_its.indices[t][1], m_its.indices[t][2] })
                    if (std::abs((point(v) - origin).dot(normal)) > FLAT)
                        return false;
                // The direction of a tiny triangle means nothing.
                return areas[t].norm() < 1e-4 || areas[t].normalized().dot(normal) > 0.9998;
            };
            std::vector<int> triangles{ seed };
            region[seed] = regions;
            for (size_t i = 0; i < triangles.size(); ++i)
                for (int k = 0; k < 3; ++k)
                    if (const int t = m_next[triangles[i]][k]; region[t] < 0 && flat(t)) {
                        region[t] = regions;
                        triangles.push_back(t);
                    }
            outlines(triangles, region, regions++, normal);
        }
        if (m_loops.size() > MAX_LOOPS) {
            std::stable_sort(m_loops.begin(), m_loops.end(), [](const Loop& a, const Loop& b) { return a.size > b.size; });
            m_loops.resize(MAX_LOOPS);
        }
    }

    // Adds the loops inside a flat area, all outlines but the outer one.
    void outlines(const std::vector<int>& triangles, const std::vector<int>& region, int number, const Vec3d& normal)
    {
        struct Side { int to, outer, inner; };
        std::unordered_map<int, Side> sides;
        for (int t : triangles)
            for (int k = 0; k < 3; ++k)
                if (region[m_next[t][k]] != number)
                    // Where two outlines touch it cannot be told which goes on.
                    if (!sides.emplace(m_its.indices[t][k], Side{ m_its.indices[t][(k + 1) % 3], t, m_next[t][k] }).second)
                        return;
        const Vec3d x = normal.unitOrthogonal(), y = normal.cross(x);
        while (!sides.empty()) {
            Loop loop;
            loop.normal = normal;
            loop.outer  = sides.begin()->second.outer;
            loop.inner  = sides.begin()->second.inner;
            for (auto it = sides.begin(); it != sides.end(); it = sides.find(loop.points.back())) {
                const int to = it->second.to;
                sides.erase(it);
                loop.points.push_back(to);
            }
            const size_t count = loop.points.size();
            Points       flat;
            double       twice = 0.;
            for (size_t i = 0; i < count; ++i) {
                const Vec3d p = point(loop.points[i]) - point(loop.points[0]), q = point(loop.points[(i + 1) % count]) - point(loop.points[0]);
                twice += p.dot(x) * q.dot(y) - p.dot(y) * q.dot(x);
                flat.emplace_back(scale_(p.dot(x)), scale_(p.dot(y)));
            }
            loop.size = -0.5 * twice;
            if (count < 3 || loop.size < 0.01)
                continue; // the outer one, or a speck
            std::reverse(flat.begin(), flat.end());
            const Triangulation::Indices cap = Triangulation::triangulate(Polygon(flat));
            if (cap.size() != count - 2)
                continue;
            for (const Vec3i32& t : cap) {
                Vec3i32 c(loop.points[count - 1 - t[0]], loop.points[count - 1 - t[1]], loop.points[count - 1 - t[2]]);
                if ((point(c[1]) - point(c[0])).cross(point(c[2]) - point(c[0])).dot(normal) < 0.)
                    std::swap(c[1], c[2]);
                loop.cap.push_back(c);
            }
            m_loops.push_back(std::move(loop));
        }
    }

    void components()
    {
        // Going round a loop, its sides run from each point to the next.
        for (const Loop& l : m_loops)
            for (size_t i = 0; i < l.points.size(); ++i) {
                const int a = l.points[i], b = l.points[(i + 1) % l.points.size()];
                m_borders.emplace(a, b);
                m_borders.emplace(b, a);
            }
        m_component.assign(m_its.indices.size(), -1);
        for (size_t seed = 0; seed < m_component.size(); ++seed) {
            if (m_component[seed] >= 0)
                continue;
            const int number = int(m_components.size());
            Component c;
            c.triangles.push_back(int(seed));
            m_component[seed] = number;
            for (size_t i = 0; i < c.triangles.size(); ++i) {
                const int t = c.triangles[i];
                for (int k = 0; k < 3; ++k) {
                    c.box.merge(point(m_its.indices[t][k]));
                    const int next = m_next[t][k];
                    if (m_component[next] < 0 && m_borders.count({ m_its.indices[t][k], m_its.indices[t][(k + 1) % 3] }) == 0) {
                        m_component[next] = number;
                        c.triangles.push_back(next);
                    }
                }
            }
            m_components.push_back(std::move(c));
        }
        // A loop that does not part its two sides is none: they are joined another way.
        for (size_t i = 0; i < m_loops.size(); ++i) {
            const int in = m_component[m_loops[i].inner], out = m_component[m_loops[i].outer];
            if (in != out) {
                m_components[in].starts.push_back(i);
                m_components[out].holds.push_back(i);
            }
        }
        for (Component& c : m_components)
            c.volume = signed_volume(closed(c, 0.));
    }

    // Its triangles and the caps of its loops, those it starts at moved by `overlap` along the area's normal.
    indexed_triangle_set closed(const Component& c, double overlap) const
    {
        indexed_triangle_set out;
        out.vertices = m_its.vertices;
        for (int t : c.triangles)
            out.indices.push_back(m_its.indices[t]);
        for (size_t i : c.holds)
            out.indices.insert(out.indices.end(), m_loops[i].cap.begin(), m_loops[i].cap.end());
        for (size_t i : c.starts) {
            const Loop&                  l = m_loops[i];
            std::unordered_map<int, int> moved;
            for (int p : l.points) {
                moved[p] = overlap == 0. ? p : int(out.vertices.size());
                if (overlap != 0.)
                    out.vertices.emplace_back((point(p) + l.normal * overlap).cast<float>());
            }
            for (const Vec3i32& t : l.cap)
                out.indices.emplace_back(moved[t[0]], moved[t[2]], moved[t[1]]);
            if (overlap != 0.)
                for (size_t k = 0; k < l.points.size(); ++k) {
                    const int a = l.points[k], b = l.points[(k + 1) % l.points.size()];
                    out.indices.emplace_back(a, b, moved[b]);
                    out.indices.emplace_back(a, moved[b], moved[a]);
                }
        }
        its_compactify_vertices(out);
        return out;
    }

    static double signed_volume(const indexed_triangle_set& its)
    {
        double      v = 0.;
        const Vec3d o = its.vertices.empty() ? Vec3d(Vec3d::Zero()) : Vec3d(its.vertices.front().cast<double>());
        for (const Vec3i32& t : its.indices)
            v += (its.vertices[t[0]].cast<double>() - o).dot((its.vertices[t[1]].cast<double>() - o).cross(its.vertices[t[2]].cast<double>() - o)) / 6.;
        return v;
    }

    // The order to apply them in: each after those it starts on and after the surfaces around it, what is
    // joined before what is cut, the larger first. False when there is none.
    bool sort(std::vector<size_t>& order)
    {
        // The surfaces of the mesh: what hangs together through its loops.
        std::vector<int> surface(m_components.size());
        std::iota(surface.begin(), surface.end(), 0);
        auto root = [&surface](int i) {
            while (surface[i] != i)
                i = surface[i];
            return i;
        };
        for (size_t i = 0; i < m_components.size(); ++i)
            for (size_t l : m_components[i].starts)
                surface[root(int(i))] = root(m_component[m_loops[l].outer]);
        std::vector<BoundingBoxf3> around(m_components.size());
        std::set<int>              surfaces;
        for (size_t i = 0; i < m_components.size(); ++i) {
            around[root(int(i))].merge(m_components[i].box);
            surfaces.insert(root(int(i)));
        }
        if (surfaces.size() > MAX_SURFACES)
            return false;

        auto size = [](const BoundingBoxf3& box) { return box.size().prod(); };
        std::vector<std::set<int>> after(m_components.size());
        for (size_t i = 0; i < m_components.size(); ++i) {
            for (size_t l : m_components[i].starts)
                after[i].insert(m_component[m_loops[l].outer]);
            for (size_t k = 0; k < m_components.size(); ++k)
                if (const int a = root(int(k)), b = root(int(i)); a != b && around[a].contains(around[b].min) && around[a].contains(around[b].max) && size(around[a]) > size(around[b]))
                    after[i].insert(int(k));
        }
        std::set<int> done;
        while (done.size() < m_components.size()) {
            int best = -1;
            for (int i = 0; i < int(m_components.size()); ++i) {
                if (done.count(i) > 0 || !std::includes(done.begin(), done.end(), after[i].begin(), after[i].end()))
                    continue;
                const bool cut = m_components[i].volume < 0.;
                if (best < 0 || (m_components[best].volume < 0.) > cut || ((m_components[best].volume < 0.) == cut && size(m_components[i].box) > size(m_components[best].box)))
                    best = i;
            }
            if (best < 0 || (done.empty() && m_components[best].volume < 0.))
                return false;
            done.insert(best);
            order.push_back(size_t(best));
        }
        return true;
    }

    MeshPart part(const Component& c, bool body) const
    {
        MeshPart out;
        out.cut = c.volume < 0.;
        // Out of the face for a hole, into the body for a part.
        out.mesh = closed(c, body ? 0. : out.cut ? OVERLAP : -OVERLAP);
        if (out.cut)
            its_flip_triangles(out.mesh);
        if (!body)
            out.round = round(c);
        return out;
    }

    std::optional<MeshPart::Round> round(const Component& c) const
    {
        constexpr size_t MIN_SIDES = 12; // fewer are meant to be corners
        if (c.starts.empty())
            return std::nullopt;
        const Loop& l    = m_loops[c.starts.front()];
        Vec3d       axis = l.normal;
        int         main = 0;
        axis.cwiseAbs().maxCoeff(&main);
        if (axis[main] < 0.)
            axis = -axis;
        const Vec3d x = axis.unitOrthogonal(), y = axis.cross(x), o = point(l.points.front());

        // The circle through the outline: x^2 + y^2 = a x + b y + c.
        Eigen::MatrixXd m(l.points.size(), 3);
        Eigen::VectorXd s(l.points.size());
        for (size_t i = 0; i < l.points.size(); ++i) {
            const Vec3d p = point(l.points[i]) - o;
            m.row(i) << p.dot(x), p.dot(y), 1.;
            s(i) = p.dot(x) * p.dot(x) + p.dot(y) * p.dot(y);
        }
        const Eigen::Vector3d k = m.colPivHouseholderQr().solve(s);
        const Vec3d           center = o + x * (0.5 * k.x()) + y * (0.5 * k.y());
        const double          radius = std::sqrt(std::max(0., k.z() + 0.25 * (k.x() * k.x() + k.y() * k.y())));
        const double          tolerance = std::max(0.01, 0.003 * radius);
        if (!std::isfinite(radius) || radius < 0.05)
            return std::nullopt;

        std::set<int> points;
        for (int t : c.triangles)
            for (int i = 0; i < 3; ++i)
                points.insert(m_its.indices[t][i]);
        auto along = [&](int p) { return (point(p) - center).dot(axis); };
        auto out   = [&](int p) { const Vec3d d = point(p) - center; return (d - axis * d.dot(axis)).norm(); };
        double lo = 1e30, hi = -1e30;
        for (int p : points) {
            lo = std::min(lo, along(p));
            hi = std::max(hi, along(p));
        }
        std::vector<double> turns[2];
        for (int p : points) {
            const double t = along(p), r = out(p);
            const bool   low = t < lo + 0.01, high = t > hi - 0.01;
            if (r > radius + tolerance || (r < radius - tolerance && !low && !high))
                return std::nullopt;
            if (r >= radius - tolerance && (low || high))
                turns[high ? 1 : 0].push_back(std::atan2((point(p) - center).dot(y), (point(p) - center).dot(x)));
        }
        for (std::vector<double>& end : turns) {
            if (end.size() < MIN_SIDES)
                return std::nullopt;
            std::sort(end.begin(), end.end());
            end.push_back(end.front() + 2. * PI_);
            for (size_t i = 1; i < end.size(); ++i)
                if (end[i] - end[i - 1] > PI_ / 4.)
                    return std::nullopt;
        }
        const double ratio = std::abs(c.volume) / (PI_ * radius * radius * (hi - lo));
        if (ratio < 0.94 || ratio > 1.01)
            return std::nullopt;
        MeshPart::Round round{ center + axis * lo, axis, 2. * radius, hi - lo, false, false };
        for (size_t i : c.starts)
            (along(m_loops[i].points.front()) < 0.5 * (lo + hi) ? round.open_start : round.open_end) = true;
        return round;
    }
};

} // namespace

std::vector<MeshPart> separate_parts(const indexed_triangle_set& its)
{
    indexed_triangle_set clean = its;
    // Their directions are noise, which would break up the flat areas.
    remove_flat_triangles(clean, 1e-3);
    std::vector<MeshPart> parts = Separator(clean).run();
    if (parts.size() < 2)
        parts = { MeshPart{ its, false, std::nullopt } };
    return parts;
}

} // namespace Slic3r

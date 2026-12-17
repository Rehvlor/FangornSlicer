#include "ParametricSketch.hpp"

#include "SketchEngine.hpp"
#include "SketchSolver.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRep_Builder.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BezierCurve.hxx>
#include <Geom_Curve.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Dir.hxx>
#include <gp_Elips.hxx>
#include <gp_Pln.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <utility>

namespace Slic3r::Parametric {

using json = nlohmann::json;

static constexpr double PI_ = 3.14159265358979323846;
static constexpr double EPS = 1e-6;

// ---- Reading the document --------------------------------------------------------------------

static const json* member(const json& j, const char* key)
{
    if (!j.is_object())
        return nullptr;
    const auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
}

std::string str(const json& j, const char* key, const std::string& fallback)
{
    const json* m = member(j, key);
    return m != nullptr && m->is_string() ? m->get<std::string>() : fallback;
}

bool flag(const json& j, const char* key, bool fallback)
{
    const json* m = member(j, key);
    return m != nullptr && m->is_boolean() ? m->get<bool>() : fallback;
}

double number(const json& j, const char* key, double fallback)
{
    const json* m = member(j, key);
    return m != nullptr && m->is_number() ? m->get<double>() : fallback;
}

const json& array_of(const json& j, const char* key)
{
    static const json empty = json::array();
    const json*       m     = member(j, key);
    return m != nullptr && m->is_array() ? *m : empty;
}

std::vector<std::string> strings(const json& j, const char* key)
{
    std::vector<std::string> out;
    for (const json& s : array_of(j, key))
        if (s.is_string())
            out.push_back(s.get<std::string>());
    return out;
}

double num(const json& f, const char* key, double fallback)
{
    const json* p = member(f, "p");
    return p == nullptr ? fallback : number(*p, key, fallback);
}

double positive(const json& f, const char* key)
{
    const double v = num(f, key);
    if (!(v >= 1e-3))
        throw ParametricError("must_be_positive", key);
    if (v > 1e5)
        throw ParametricError("too_large", key);
    return v;
}

int count_of(const json& f, const char* key, int lowest, int highest)
{
    const double v = std::round(num(f, key));
    if (!(v >= lowest && v <= highest))
        throw ParametricError("out_of_range", key);
    return int(v);
}

// ---- Formulas and constraints ----------------------------------------------------------------

// The first error is the one shown.
static void report_error(json& report, const ParametricError& e, const std::string& field = {})
{
    if (report.contains("err"))
        return;
    report["err"]    = e.code;
    report["detail"] = e.detail;
    if (!field.empty())
        report["field"] = field;
}

static void resolve_parameters(json& p, const ParametricVariables& variables, json& report)
{
    if (!p.is_object())
        return;
    for (auto& [key, value] : p.items()) {
        if (!value.is_string())
            continue;
        try {
            value = variables.evaluate(value.get<std::string>());
        } catch (const ParametricError& e) {
            value = nullptr;
            report_error(report, e, key);
        }
    }
}

// Moves the nodes of a free path to satisfy its constraints. Each segment becomes a solver line (a
// curved one its chord) joined to the next. A constraint names its segments by their first node.
static void solve_path(json& entity, const ParametricVariables& variables, json& report)
{
    using CT = SketchConstraintType;
    using PR = SketchPointRole;

    json&       nodes       = entity["nodes"];
    const json& constraints = array_of(entity, "constraints");
    if (!nodes.is_array() || nodes.size() < 2 || constraints.empty())
        return;
    if (!std::all_of(nodes.begin(), nodes.end(), [](const json& n) { return n.is_object(); }))
        return;

    const bool   closed   = flag(entity, "closed") && nodes.size() > 2;
    const size_t count    = nodes.size();
    const size_t segments = closed ? count : count - 1;
    auto point = [&](size_t i) { const json& n = nodes[i % count]; return Vec2d(number(n, "x"), number(n, "y")); };

    std::map<std::string, int> index;
    for (size_t i = 0; i < count; ++i)
        index[str(nodes[i], "id")] = int(i);
    std::vector<SketchEntity> lines(segments);
    for (size_t i = 0; i < segments; ++i) {
        lines[i].p0 = point(i);
        lines[i].p1 = point(i + 1);
    }

    std::vector<SketchEntityConstraintDef> defs;
    std::vector<int>                       owner; // the constraint each def comes from, -1 for a joint
    auto add = [&](CT type, int ea, PR ra, int eb, PR rb, double value, int from) {
        SketchEntityConstraintDef d;
        d.type = type;
        d.ea = ea; d.ra = ra;
        d.eb = eb; d.rb = rb;
        d.value = value;
        defs.push_back(d);
        owner.push_back(from);
    };
    for (size_t i = 0; i + 1 < segments; ++i)
        add(CT::Coincident, int(i), PR::P1, int(i + 1), PR::P0, 0., -1);
    if (closed)
        add(CT::Coincident, int(segments - 1), PR::P1, 0, PR::P0, 0., -1);

    std::set<int> bad;
    auto segment = [&](const std::string& node) {
        const auto it = index.find(node);
        return it == index.end() || size_t(it->second) >= segments ? -1 : it->second;
    };
    for (int c = 0; c < int(constraints.size()); ++c) {
        const json&       k    = constraints[c];
        const std::string type = str(k, "type");
        const int         a = segment(str(k, "a")), b = segment(str(k, "b"));
        if (type == "fix") {
            // The end of an open path starts no segment: it is the far point of the last one.
            const auto it = index.find(str(k, "a"));
            if (it == index.end())
                bad.insert(c);
            else if (a >= 0)
                add(CT::Fix, a, PR::P0, -1, PR::P0, 0., c);
            else
                add(CT::Fix, it->second - 1, PR::P1, -1, PR::P0, 0., c);
            continue;
        }
        double value = 0.;
        if (const json* v = member(k, "v")) {
            try {
                value = v->is_string() ? variables.evaluate(v->get<std::string>()) : number(k, "v");
            } catch (const ParametricError& e) {
                report_error(report, e);
                bad.insert(c);
                continue;
            }
            report["values"][std::to_string(c)] = value;
        }
        const bool pair = type == "par" || type == "perp" || type == "equal" || type == "angle";
        if (a < 0 || (pair && (b < 0 || a == b)) || (type == "len" && value < 1e-3)) {
            bad.insert(c);
            continue;
        }
        if (type == "h")          add(CT::Horizontal, a, PR::P0, a, PR::P1, 0., c);
        else if (type == "v")     add(CT::Vertical, a, PR::P0, a, PR::P1, 0., c);
        else if (type == "len")   add(CT::Distance, a, PR::P0, a, PR::P1, value, c);
        else if (type == "par")   add(CT::Parallel, a, PR::P0, b, PR::P0, 0., c);
        else if (type == "perp")  add(CT::Perpendicular, a, PR::P0, b, PR::P0, 0., c);
        else if (type == "equal") add(CT::EqualLength, a, PR::P0, b, PR::P0, 0., c);
        else if (type == "angle") {
            // A corner reads as the angle between the sides leaving it; the solver measures
            // between directions of travel.
            const double corner = std::fmod(std::abs(value), 360.);
            add(CT::Angle, a, PR::P0, b, PR::P0, (180. - (corner > 180. ? 360. - corner : corner)) * PI_ / 180., c);
        } else
            bad.insert(c);
    }

    const SketchSolveResult solved = sketch_solve(lines, defs);
    for (int d : solved.bad)
        if (d >= 0 && size_t(d) < owner.size() && owner[d] >= 0)
            bad.insert(owner[d]);
    report["dof"] = solved.dof;
    if (solved.ok)
        for (size_t i = 0; i < count; ++i) {
            const Vec2d p = i < segments ? lines[i].p0 : lines[i - 1].p1;
            nodes[i]["x"] = p.x();
            nodes[i]["y"] = p.y();
        }
    else
        report_error(report, ParametricError("sketch_conflict"));
    if (!bad.empty()) {
        report["bad"] = bad;
        report_error(report, ParametricError("sketch_constraint"));
    }
}

Resolved resolve_document(const json& document)
{
    Resolved out;
    out.report = { { "vars", json::object() }, { "features", json::object() } };

    ParametricVariables      variables;
    std::vector<std::string> names;
    for (const json& v : array_of(document, "vars")) {
        const std::string name = str(v, "name");
        if (!ParametricVariables::is_valid_name(name))
            continue;
        const json* expr = member(v, "expr");
        variables.set(name, expr == nullptr ? std::string() : expr->is_string() ? expr->get<std::string>() : expr->dump());
        names.push_back(name);
    }
    for (const std::string& name : names) {
        json r = json::object();
        try {
            r["v"] = variables.value(name);
        } catch (const ParametricError& e) {
            report_error(r, e);
        }
        out.report["vars"][name] = std::move(r);
    }

    std::set<std::string> seen;
    for (const json& source : array_of(document, "features")) {
        const std::string id = str(source, "id");
        if (id.empty() || !seen.insert(id).second)
            continue;
        json f      = source;
        json report = json::object();
        if (f.contains("p"))
            resolve_parameters(f["p"], variables, report);
        if (f.contains("entities") && f["entities"].is_array())
            for (json& e : f["entities"]) {
                if (!e.is_object())
                    continue;
                json er = json::object();
                if (e.contains("p"))
                    resolve_parameters(e["p"], variables, er);
                if (str(e, "type") == "path") {
                    solve_path(e, variables, er);
                    er["nodes"] = e["nodes"];
                }
                if (er.contains("err"))
                    report_error(report, ParametricError(str(er, "err"), str(er, "detail")));
                er["p"] = e.contains("p") ? e["p"] : json::object();
                report["entities"][str(e, "id")] = std::move(er);
            }
        report["p"] = f.contains("p") ? f["p"] : json::object();
        if (report.contains("err"))
            f["unresolved"] = { { "err", report["err"] }, { "detail", report["detail"] } };
        out.report["features"][id] = std::move(report);
        if (flag(f, "enabled", true))
            out.features.push_back(std::move(f));
    }
    return out;
}

// ---- Planes ----------------------------------------------------------------------------------

gp_Ax3 base_plane(const std::string& base, double offset)
{
    gp_Dir n(0, 0, 1), x(1, 0, 0);
    if (base == "XZ")
        n = gp_Dir(0, -1, 0);
    else if (base == "YZ") {
        n = gp_Dir(1, 0, 0);
        x = gp_Dir(0, 1, 0);
    }
    return gp_Ax3(gp_Pnt(n.XYZ() * offset), n, x);
}

std::optional<gp_Ax3> face_frame(const TopoDS_Face& face)
{
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() != GeomAbs_Plane)
        return std::nullopt;
    const gp_Ax3 position = surface.Plane().Position();
    gp_Dir       n        = position.XDirection().Crossed(position.YDirection()); // the surface's own normal
    if (face.Orientation() == TopAbs_REVERSED)
        n.Reverse();
    const gp_Dir x = std::abs(n.Z()) > 0.999 ? gp_Dir(1, 0, 0) : gp_Dir(gp_Vec(0, 0, 1).Crossed(gp_Vec(n)));
    gp_Trsf to_local;
    to_local.SetTransformation(gp_Ax3(position.Location(), n, x));
    // The middle of the extents, which holes and notches inside the outline do not move.
    gp_Pnt c = box_center(bounds(face.Moved(TopLoc_Location(to_local))));
    c.SetZ(0.);
    c.Transform(to_local.Inverted());
    return gp_Ax3(c, n, x);
}

// ---- Outlines --------------------------------------------------------------------------------

// Draws a chain of curves in the plane of `frame`, under the position and rotation of an entity.
class Pen
{
public:
    Pen(const gp_Ax3& frame, const json& entity)
        : m_frame(frame), m_x(num(entity, "x")), m_y(num(entity, "y")), m_prefix(str(entity, "id"))
    {
        const double a = num(entity, "rot") * PI_ / 180.;
        m_cos          = std::cos(a);
        m_sin          = std::sin(a);
        m_contour.mode = str(entity, "mode");
    }

    void move(const Vec2d& p)
    {
        m_start = m_at = p;
        m_first = m_last = BRepBuilderAPI_MakeVertex(at(p)).Vertex();
    }
    void line(const Vec2d& to, const std::string& name)
    {
        if ((to - m_at).norm() < EPS)
            return;
        const TopoDS_Vertex v = vertex(to);
        add(BRepBuilderAPI_MakeEdge(m_last, v), name, to, v);
    }
    void arc(const Vec2d& through, const Vec2d& to, const std::string& name)
    {
        if ((to - m_at).norm() >= EPS)
            curve(occ::handle<Geom_Curve>(GC_MakeArcOfCircle(at(m_at), at(through), at(to)).Value()), to, name);
    }
    void bezier(const Vec2d& c1, const Vec2d& c2, const Vec2d& to, const std::string& name)
    {
        NCollection_Array1<gp_Pnt> poles(1, 4);
        poles.SetValue(1, at(m_at));
        poles.SetValue(2, at(c1));
        poles.SetValue(3, at(c2));
        poles.SetValue(4, at(to));
        curve(occ::handle<Geom_Curve>(new Geom_BezierCurve(poles)), to, name);
    }
    // A smooth curve through the points, the first of which is where the pen is.
    void spline(const std::vector<Vec2d>& points, const std::string& name)
    {
        occ::handle<NCollection_HArray1<gp_Pnt>> array = new NCollection_HArray1<gp_Pnt>(1, int(points.size()));
        for (size_t i = 0; i < points.size(); ++i)
            array->SetValue(int(i) + 1, at(points[i]));
        GeomAPI_Interpolate fit(array, false, 1e-7);
        fit.Perform();
        if (!fit.IsDone())
            throw ParametricError("sketch_outline");
        curve(occ::handle<Geom_Curve>(fit.Curve()), points.back(), name);
    }
    void ellipse(double rx, double ry)
    {
        const double      turn = rx >= ry ? 0. : PI_ / 2.;
        const gp_Pnt      c    = at({ 0., 0. });
        const gp_Ax2      ax(c, m_frame.Direction(), gp_Dir(gp_Vec(c, at({ std::cos(turn), std::sin(turn) }))));
        const TopoDS_Edge e = std::abs(rx - ry) < EPS ?
            BRepBuilderAPI_MakeEdge(gp_Circ(ax, rx)).Edge() :
            BRepBuilderAPI_MakeEdge(gp_Elips(ax, std::max(rx, ry), std::min(rx, ry))).Edge();
        record(e, "c");
    }

    Contour finish(bool closed = true)
    {
        if (m_edges.empty())
            throw ParametricError("sketch_outline");
        BRepBuilderAPI_MakeWire wire;
        for (const auto& [edge, name] : m_edges) {
            wire.Add(edge);
            if (!wire.IsDone())
                throw ParametricError("sketch_outline");
            // The wire may hold a copy of the edge rather than the edge itself.
            if (!m_contour.names.IsBound(wire.Edge()))
                m_contour.names.Bind(wire.Edge(), name);
        }
        Contour c = std::move(m_contour);
        c.wire    = wire.Wire();
        c.closed  = closed;
        for (const Vec2d& p : c.points) {
            c.lo = c.lo.cwiseMin(p);
            c.hi = c.hi.cwiseMax(p);
        }
        if (!closed)
            return c;
        for (size_t i = 0, n = c.points.size(); i < n; ++i) {
            const Vec2d &a = c.points[i], &b = c.points[(i + 1) % n];
            c.area += 0.5 * (a.x() * b.y() - b.x() * a.y());
        }
        if (std::abs(c.area) < 1e-4)
            throw ParametricError("sketch_outline");
        if (c.area < 0.) {
            c.wire.Reverse();
            std::reverse(c.points.begin(), c.points.end());
            c.area = -c.area;
        }
        return c;
    }

private:
    gp_Pnt at(const Vec2d& p) const
    {
        const double x = m_x + p.x() * m_cos - p.y() * m_sin, y = m_y + p.x() * m_sin + p.y() * m_cos;
        return gp_Pnt(m_frame.Location().XYZ() + m_frame.XDirection().XYZ() * x + m_frame.YDirection().XYZ() * y);
    }
    TopoDS_Vertex vertex(const Vec2d& p) const
    {
        return (p - m_start).norm() < EPS ? m_first : BRepBuilderAPI_MakeVertex(at(p)).Vertex();
    }
    void curve(const occ::handle<Geom_Curve>& c, const Vec2d& to, const std::string& name)
    {
        const TopoDS_Vertex v = vertex(to);
        add(BRepBuilderAPI_MakeEdge(c, m_last, v), name, to, v);
    }
    void add(BRepBuilderAPI_MakeEdge made, const std::string& name, const Vec2d& to, const TopoDS_Vertex& v)
    {
        if (!made.IsDone())
            throw ParametricError("sketch_outline");
        record(made.Edge(), name);
        m_at   = to;
        m_last = v;
    }
    void record(const TopoDS_Edge& e, const std::string& name)
    {
        m_edges.emplace_back(e, m_prefix + "." + name);
        m_contour.names.Bind(e, m_edges.back().second);
        const BRepAdaptor_Curve           c(e);
        const GCPnts_TangentialDeflection samples(c, 0.15, 0.05);
        for (int i = 1; i <= samples.NbPoints(); ++i) {
            const gp_Vec d(m_frame.Location(), samples.Value(i));
            const Vec2d  p(d.Dot(gp_Vec(m_frame.XDirection())), d.Dot(gp_Vec(m_frame.YDirection())));
            if (m_contour.points.empty() || (m_contour.points.back() - p).norm() > EPS)
                m_contour.points.push_back(p);
        }
    }

    const gp_Ax3                                     m_frame;
    double                                           m_x, m_y, m_cos, m_sin;
    std::string                                      m_prefix;
    Contour                                          m_contour;
    std::vector<std::pair<TopoDS_Edge, std::string>> m_edges;
    Vec2d                                            m_start{0, 0}, m_at{0, 0};
    TopoDS_Vertex                                    m_first, m_last;
};

static Vec2d polar(double r, double angle) { return { r * std::cos(angle), r * std::sin(angle) }; }

// Involute spur gear: module m, n teeth, pressure angle pa. The backlash bl thins every tooth so
// that two printed gears turn freely.
static Contour gear(const gp_Ax3& frame, const json& e)
{
    const double m  = positive(e, "m");
    const int    z  = count_of(e, "n", 5, 200);
    const double pa = num(e, "pa", 20.) * PI_ / 180.;
    if (pa < 5. * PI_ / 180. || pa > 35. * PI_ / 180.)
        throw ParametricError("out_of_range", "pa");
    const double rp = m * z / 2., rb = rp * std::cos(pa), rf = rp - 1.25 * m;
    const double play = std::max(0., num(e, "bl")) / (2. * rp);
    auto         inv  = [](double a) { return std::tan(a) - a; };
    auto         half = [&](double r) { // half the angle a tooth spans at radius r
        return PI_ / (2. * z) + inv(pa) - inv(std::acos(std::min(1., rb / r))) - play;
    };
    double ra = rp + m;
    while (ra > rp && half(ra) < 0.1 / z) // a tooth that would come to a point is cut short
        ra -= 0.02 * m;
    const double rs = std::max(rb, rf), root = half(rs);
    if (half(ra) <= 0. || root >= PI_ / z)
        throw ParametricError("gear_shape");

    Pen pen(frame, e);
    pen.move(polar(rf, -root));
    for (int i = 0; i < z; ++i) {
        const double       c = 2. * PI_ * i / z, next = 2. * PI_ * (i + 1) / z;
        const std::string  t = "t" + std::to_string(i);
        std::vector<Vec2d> up, down;
        constexpr int      STEPS = 7;
        for (int k = 0; k <= STEPS; ++k) {
            const double r = rs + (ra - rs) * k / STEPS;
            up.push_back(polar(r, c - half(r)));
            down.push_back(polar(r, c + half(r)));
        }
        std::reverse(down.begin(), down.end());
        pen.line(up.front(), t + "u0");
        pen.spline(up, t + "u");
        pen.arc(polar(ra, c), down.front(), t + "tip");
        pen.spline(down, t + "d");
        pen.line(polar(rf, c + root), t + "d0");
        pen.arc(polar(rf, 0.5 * (c + next)), i + 1 == z ? polar(rf, -root) : polar(rf, next - root), t + "r");
    }
    return pen.finish();
}

static Contour path(const gp_Ax3& frame, const json& e)
{
    const json&  nodes  = array_of(e, "nodes");
    const size_t n      = nodes.size();
    const bool   closed = flag(e, "closed");
    if (n < 2)
        throw ParametricError("sketch_outline");
    auto at = [&](size_t i, const char* x, const char* y) { return Vec2d(number(nodes[i % n], x), number(nodes[i % n], y)); };
    Pen pen(frame, e);
    pen.move(at(0, "x", "y"));
    for (size_t i = 0; i < (closed ? n : n - 1); ++i) {
        // Handles are relative to their node, which keeps a curve's shape when the solver moves it.
        const Vec2d       a = at(i, "x", "y"), b = at(i + 1, "x", "y");
        Vec2d             leave = at(i, "ox", "oy"), arrive = at(i + 1, "ix", "iy");
        const std::string name = str(nodes[i], "id", std::to_string(i));
        if (leave.norm() < EPS && arrive.norm() < EPS)
            pen.line(b, name);
        else {
            // A curve has no direction and endless curvature where the handle is missing, which nothing
            // can follow or be offset from. A short one there moves the curve by under a hundredth of the other.
            constexpr double hint = 0.02;
            if (leave.norm() < EPS)
                leave = hint * (b + arrive - a);
            else if (arrive.norm() < EPS)
                arrive = hint * (a + leave - b);
            pen.bezier(a + leave, b + arrive, b, name);
        }
    }
    return pen.finish(closed);
}

// Outlines stored with the document, so that it opens the same where the font is missing.
static void text(const gp_Ax3& frame, const json& e, std::vector<Contour>& out)
{
    const double scale    = positive(e, "size") / std::max(EPS, number(e, "outline_size", 10.));
    const json&  outlines = array_of(e, "outlines");
    if (outlines.empty())
        throw ParametricError("text_empty");
    for (size_t k = 0; k < outlines.size(); ++k) {
        const json& points = outlines[k];
        if (!points.is_array() || points.size() < 3)
            continue;
        auto at = [&](size_t i) {
            const json& p = points[i % points.size()];
            if (!p.is_array() || p.size() != 2 || !p[0].is_number() || !p[1].is_number())
                throw ParametricError("sketch_outline");
            return Vec2d(p[0].get<double>() * scale, p[1].get<double>() * scale);
        };
        Pen pen(frame, e);
        pen.move(at(0));
        for (size_t i = 0; i < points.size(); ++i)
            pen.line(at(i + 1), std::to_string(k) + "_" + std::to_string(i));
        out.push_back(pen.finish());
    }
}

void add_contours(const gp_Ax3& frame, const json& e, std::vector<Contour>& out)
{
    const std::string type = str(e, "type");
    if (type == "gear")
        return out.push_back(gear(frame, e));
    if (type == "path")
        return out.push_back(path(frame, e));
    if (type == "text")
        return text(frame, e, out);

    Pen pen(frame, e);
    if (type == "ellipse")
        pen.ellipse(positive(e, "w") / 2., positive(e, "h") / 2.);
    else if (type == "rect" || type == "slot") {
        const double w = positive(e, "w") / 2., h = positive(e, "h") / 2., limit = std::min(w, h);
        const double r = type == "slot" ? limit : std::clamp(num(e, "r"), 0., limit);
        const double k = r * (1. - std::sqrt(0.5));
        pen.move({ -w + r, -h });
        pen.line({ w - r, -h }, "l0");
        pen.arc({ w - k, -h + k }, { w, -h + r }, "a0");
        pen.line({ w, h - r }, "l1");
        pen.arc({ w - k, h - k }, { w - r, h }, "a1");
        pen.line({ -w + r, h }, "l2");
        pen.arc({ -w + k, h - k }, { -w, h - r }, "a2");
        pen.line({ -w, -h + r }, "l3");
        pen.arc({ -w + k, -h + k }, { -w + r, -h }, "a3");
    } else if (type == "polygon" || type == "star") {
        const bool   star    = type == "star";
        const int    n       = count_of(e, "n", 3, 200);
        const double r       = positive(e, "d") / 2., inner = star ? positive(e, "d2") / 2. : r;
        const int    corners = star ? 2 * n : n;
        auto corner = [&](int i) { return polar(star && i % 2 == 1 ? inner : r, PI_ / 2. + 2. * PI_ * (i % corners) / corners); };
        pen.move(corner(0));
        for (int i = 0; i < corners; ++i)
            pen.line(corner(i + 1), "l" + std::to_string(i));
    } else
        throw ParametricError("unknown_type", type);
    out.push_back(pen.finish());
}

// ---- Regions ---------------------------------------------------------------------------------

static bool contains(const Contour& c, const Vec2d& p)
{
    bool in = false;
    for (size_t i = 0, n = c.points.size(), j = n - 1; i < n; j = i++) {
        const Vec2d &a = c.points[i], &b = c.points[j];
        if ((a.y() > p.y()) != (b.y() > p.y()) && p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x())
            in = !in;
    }
    return in;
}

static double distance_to_segment(const Vec2d& p, const Vec2d& a, const Vec2d& b)
{
    const Vec2d  d = b - a;
    const double t = d.squaredNorm() < 1e-18 ? 0. : std::clamp((p - a).dot(d) / d.squaredNorm(), 0., 1.);
    return (a + t * d - p).norm();
}

// Whether two outlines cross or touch. Sampled curves run up to the sampling error away from the
// true ones, so "close" counts as touching: the boolean that follows is slower, never wrong.
static bool touching(const Contour& a, const Contour& b)
{
    constexpr double CLOSE = 0.12;
    auto apart = [](const Vec2d& lo1, const Vec2d& hi1, const Vec2d& lo2, const Vec2d& hi2) {
        return lo1.x() > hi2.x() + CLOSE || lo2.x() > hi1.x() + CLOSE || lo1.y() > hi2.y() + CLOSE || lo2.y() > hi1.y() + CLOSE;
    };
    if (apart(a.lo, a.hi, b.lo, b.hi))
        return false;
    auto side = [](const Vec2d& p, const Vec2d& q, const Vec2d& r) {
        return ((q.x() - p.x()) * (r.y() - p.y()) - (q.y() - p.y()) * (r.x() - p.x())) > 0.;
    };
    for (size_t i = 0, n = a.points.size(); i < n; ++i) {
        const Vec2d &p = a.points[i], &q = a.points[(i + 1) % n];
        if (apart(p.cwiseMin(q), p.cwiseMax(q), b.lo, b.hi))
            continue;
        for (size_t j = 0, m = b.points.size(); j < m; ++j) {
            const Vec2d &r = b.points[j], &s = b.points[(j + 1) % m];
            if ((side(p, q, r) != side(p, q, s) && side(r, s, p) != side(r, s, q)) ||
                distance_to_segment(p, r, s) < CLOSE || distance_to_segment(r, p, q) < CLOSE)
                return true;
        }
    }
    return false;
}

static TopoDS_Face face_on(const gp_Ax3& frame, const TopoDS_Wire& outer, const std::vector<TopoDS_Wire>& holes)
{
    BRepBuilderAPI_MakeFace face(gp_Pln(frame), outer, true);
    if (!face.IsDone())
        throw ParametricError("sketch_outline");
    for (const TopoDS_Wire& h : holes)
        face.Add(TopoDS::Wire(h.Reversed()));
    return face.Face();
}

// No two outlines touch: what is filled follows from the nesting alone, and text stays fast.
static Named nested_region(const gp_Ax3& frame, const std::vector<const Contour*>& contours)
{
    const size_t                          n = contours.size();
    std::vector<char>                     filled(n);
    std::vector<int>                      owner(n, -1); // the outline of the face an outline lies in
    std::vector<std::vector<TopoDS_Wire>> holes(n);
    for (size_t i = 0; i < n; ++i) {
        int parent = -1;
        for (size_t j = 0; j < i; ++j)
            if (contains(*contours[j], contours[i]->points.front()))
                parent = int(j); // they run from large to small, so the last is the nearest
        const bool around = parent >= 0 && filled[parent];
        filled[i] = contours[i]->mode == "add" || (contours[i]->mode != "cut" && !around);
        if (filled[i])
            owner[i] = around ? owner[parent] : int(i);
        else if (around)
            holes[owner[parent]].push_back(contours[i]->wire);
    }
    Named           out;
    TopoDS_Compound compound;
    BRep_Builder    builder;
    builder.MakeCompound(compound);
    for (size_t i = 0; i < n; ++i) {
        if (owner[i] == int(i))
            builder.Add(compound, face_on(frame, contours[i]->wire, holes[i]));
        for (Names::Iterator it(contours[i]->names); it.More(); it.Next())
            out.names.Bind(it.Key(), it.Value());
    }
    out.shape = compound;
    return out;
}

static Named welded_region(const gp_Ax3& frame, const std::vector<const Contour*>& contours)
{
    Named out;
    for (size_t i = 0; i < contours.size(); ++i) {
        const Contour& c   = *contours[i];
        bool           cut = c.mode == "cut";
        if (!cut && c.mode != "add")
            for (size_t j = 0; j < i; ++j)
                if (contains(*contours[j], c.points.front()) && !touching(*contours[j], c))
                    cut = !cut;
        Named face;
        face.shape = face_on(frame, c.wire, {});
        face.names = c.names;
        if (!out.shape.IsNull())
            out = boolean(cut ? "cut" : "add", out, { face });
        else if (!cut)
            out = std::move(face);
    }
    return out;
}

Named Sketch::region() const
{
    std::vector<const Contour*> closed;
    for (const Contour& c : contours)
        if (c.closed)
            closed.push_back(&c);
    if (closed.empty())
        throw ParametricError(contours.empty() ? "sketch_empty" : "sketch_open");
    std::stable_sort(closed.begin(), closed.end(), [](const Contour* a, const Contour* b) { return a->area > b->area; });

    bool overlap = false;
    for (size_t i = 0; i < closed.size() && !overlap; ++i)
        for (size_t j = i + 1; j < closed.size() && !overlap; ++j)
            overlap = touching(*closed[i], *closed[j]);
    Named out = overlap ? welded_region(frame, closed) : nested_region(frame, closed);
    if (out.shape.IsNull() || !TopExp_Explorer(out.shape, TopAbs_FACE).More())
        throw ParametricError("sketch_empty");
    return out;
}

} // namespace Slic3r::Parametric

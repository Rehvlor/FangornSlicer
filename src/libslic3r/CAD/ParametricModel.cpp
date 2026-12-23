#include "ParametricModel.hpp"

#include "GeometryEngine.hpp"
#include "ParametricExpr.hpp"
#include "ParametricSketch.hpp"
#include "ParametricTopology.hpp"
#include "libslic3r/MeshRepair.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_TransitionMode.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRepTools.hxx>
#include <BRepTools_History.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <ElCLib.hxx>
#include <GCE2d_MakeSegment.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GProp_GProps.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Poly_PolygonOnTriangulation.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_StepModelType.hxx>
#include <STEPControl_Writer.hxx>
#include <ShapeBuild_ReShape.hxx>
#include <ShapeFix_FixSmallFace.hxx>
#include <ShapeFix_Shape.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace Slic3r {

using json = nlohmann::json;
using namespace Parametric;

namespace {

constexpr double PI_ = 3.14159265358979323846;
// How far from its place a side of a mesh that is meant to be flat and square may be.
constexpr double UNEVEN = 0.2;

// A change of the mesh rather than of the solid, as the modifiers of a polygon modeller are.
struct Modifier
{
    std::string id;   // of its feature
    std::string type; // twist, bend, taper; move carries `move`
    double      amount{0.};
    double      direction{0.};
    gp_Trsf     move;
};

struct Body
{
    std::string           id;
    Named                 solid;
    std::vector<Modifier> modifiers;
};

// What an additive or a subtractive feature did, so that a pattern can repeat it.
struct Tool
{
    Named       solid;
    std::string op;
    std::string target;
};

// What a feature made or cut away, for other features to be positioned from. Kept apart from `tools`,
// as it follows the body it is part of when that is moved.
struct Place
{
    TopoDS_Shape          shape;
    std::string           body;
    std::optional<gp_Dir> through; // the way of a cut through everything, which reaches far out of
    TopoDS_Shape          host;    // the body it was cut from
};

// Where a feature ended up, for the page.
struct Placed
{
    Vec3d            min, max;
    Vec3d            at;   // as if positioned from the bed
    std::vector<int> axes; // those it can move along
};

// How a face was pulled, for the page.
struct Pulled
{
    gp_Pnt at; // the middle of the face, where it is now
    gp_Dir way;
    double distance;
    double depth{ 0. }; // how much of the body behind the face moved with it
    std::vector<std::array<double, 2>> straight; // depths between which the body can be lengthened
};

struct State
{
    std::vector<Body>             bodies;
    std::map<std::string, Pulled> pulled;
    std::map<std::string, double> threads; // the diameter of the screw an internal thread fits
    std::map<std::string, Place>  places;
    std::map<std::string, Placed> placed;
    std::map<std::string, Tool>   tools;
    std::map<std::string, Sketch> sketches;
    // Solids made from meshes, which takes seconds: kept while the object is only moved.
    std::shared_ptr<std::map<std::string, Named>> meshes{ std::make_shared<std::map<std::string, Named>>() };

    Body& body(const std::string& id)
    {
        for (Body& b : bodies)
            if (b.id == id)
                return b;
        throw ParametricError("no_body");
    }
    // A body whose solid is about to be used or changed.
    Body& solid_body(const std::string& id)
    {
        Body& b = body(id);
        if (!b.modifiers.empty())
            throw ParametricError("body_modified");
        return b;
    }
    const Sketch& sketch(const std::string& id) const
    {
        const auto it = sketches.find(id);
        if (it == sketches.end())
            throw ParametricError("no_sketch");
        return it->second;
    }
};

// ---- Shapes ----------------------------------------------------------------------------------

void name_generated(BRepBuilderAPI_MakeShape& op, const TopoDS_Shape& from, const std::string& name, Names& names)
{
    const ShapeList made = op.Generated(from);
    for (ShapeList::Iterator it(made); it.More(); it.Next())
        if (it.Value().ShapeType() == TopAbs_FACE && !names.IsBound(it.Value()))
            names.Bind(it.Value(), name);
}

// Sweeps a region whose edges are named: every side is named after its edge, the two ends
// ".base" and ".end".
template<class Sweep>
Named swept(Sweep& op, const Named& region, const std::string& id)
{
    if (!op.IsDone())
        throw ParametricError("kernel");
    Named out;
    out.shape = op.Shape();
    for (Names::Iterator it(region.names); it.More(); it.Next())
        name_generated(op, it.Key(), id + ".s." + it.Value(), out.names);
    for (TopExp_Explorer f(region.shape, TopAbs_FACE); f.More(); f.Next()) {
        // A full revolution has no ends.
        if (const TopoDS_Shape first = op.FirstShape(f.Current()); !first.IsNull() && !out.names.IsBound(first))
            out.names.Bind(first, id + ".base");
        if (const TopoDS_Shape last = op.LastShape(f.Current()); !last.IsNull() && !out.names.IsBound(last))
            out.names.Bind(last, id + ".end");
    }
    name_rest(out, id + ".f");
    orient_outwards(out.shape);
    return out;
}

Named prism(const Named& region, const gp_Vec& v, const std::string& id)
{
    BRepPrimAPI_MakePrism op(region.shape, v);
    return swept(op, region, id);
}

// Names the faces of a simple solid by what they are: flat ones by the axis they face.
void name_primitive(Named& n, const std::string& id)
{
    for (TopExp_Explorer it(n.shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face face = TopoDS::Face(it.Current());
        if (n.names.IsBound(face))
            continue;
        std::string name = ".side";
        if (const std::optional<gp_Ax3> frame = face_frame(face)) {
            const gp_Dir d = frame->Direction();
            name = std::abs(d.Z()) > 0.7 ? (d.Z() > 0. ? ".top" : ".bottom") :
                   std::abs(d.X()) > 0.7 ? (d.X() > 0. ? ".right" : ".left") : (d.Y() > 0. ? ".back" : ".front");
        }
        n.names.Bind(face, id + name);
    }
}

const char* const AXES[3] = { "x", "y", "z" };

// How a feature is positioned from another one: `from` holds the id of that one and, for each axis, what
// the distance in `p` is measured between.
struct From
{
    std::string                ref;
    bool                       step{ false }; // from the solid that feature made, not from the body it is now
    std::array<std::string, 3> side;

    explicit From(const json& f)
    {
        if (const auto it = f.find("from"); it != f.end() && it->is_object()) {
            ref  = str(*it, "ref");
            step = it->value("step", json()) == json(true);
            for (int i = 0; i < 3; ++i)
                side[i] = str(*it, AXES[i], "c");
        }
    }
    explicit operator bool() const { return !ref.empty(); }
};

struct Extents { Vec3d min, max; };

// How far a box has to move along an axis to be at distance `d` of a reference.
double shift_to(const std::string& side, double d, double lo, double hi, double ref_lo, double ref_hi)
{
    const double middle = 0.5 * (lo + hi);
    if (side == "min")    return ref_lo + d - middle;
    if (side == "max")    return ref_hi - d - middle;
    if (side == "inmin")  return ref_lo + d - lo;
    if (side == "inmax")  return ref_hi - d - hi;
    if (side == "before") return ref_lo - d - hi;
    if (side == "after")  return ref_hi + d - lo;
    return 0.5 * (ref_lo + ref_hi) + d - middle;
}

// The coordinates of a feature positioned from the bed.
Vec3d coordinates(const json& f) { return From(f) ? Vec3d(Vec3d::Zero()) : Vec3d(num(f, "x"), num(f, "y"), num(f, "z")); }

// Turned, and moved when it is positioned from the bed. From another feature it is moved later, once
// its size is known.
gp_Trsf placement(const json& f)
{
    const Vec3d at = coordinates(f);
    gp_Trsf move, rx, ry, rz;
    move.SetTranslation(gp_Vec(at.x(), at.y(), at.z()));
    rx.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(1, 0, 0)), num(f, "rx") * PI_ / 180.);
    ry.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 1, 0)), num(f, "ry") * PI_ / 180.);
    rz.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 0, 1)), num(f, "rz") * PI_ / 180.);
    return move * rz * ry * rx;
}

// A flat outline on z = 0 whose edges are named l0, l1, ...
Named polygon(const std::vector<Vec2d>& points)
{
    BRepBuilderAPI_MakePolygon wire;
    for (const Vec2d& p : points)
        wire.Add(gp_Pnt(p.x(), p.y(), 0.));
    wire.Close();
    Named out;
    out.shape = BRepBuilderAPI_MakeFace(gp_Pln(), wire.Wire(), true).Shape();
    int i = 0;
    for (BRepTools_WireExplorer e(wire.Wire()); e.More(); e.Next())
        out.names.Bind(e.Current(), "l" + std::to_string(i++));
    return out;
}

template<class T>
std::string base64(const std::vector<T>& data)
{
    static_assert(std::is_trivially_copyable_v<T>);
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto*  bytes = reinterpret_cast<const unsigned char*>(data.data());
    const size_t n     = data.size() * sizeof(T);
    std::string  out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (uint32_t(bytes[i]) << 16) | (i + 1 < n ? uint32_t(bytes[i + 1]) << 8 : 0u) | (i + 2 < n ? uint32_t(bytes[i + 2]) : 0u);
        out += digits[v >> 18];
        out += digits[(v >> 12) & 63];
        out += i + 1 < n ? digits[(v >> 6) & 63] : '=';
        out += i + 2 < n ? digits[v & 63] : '=';
    }
    return out;
}

template<class T>
std::vector<T> from_base64(const std::string& text)
{
    static_assert(std::is_trivially_copyable_v<T>);
    std::vector<unsigned char> bytes;
    bytes.reserve(text.size() / 4 * 3);
    uint32_t bits  = 0;
    int      count = 0;
    for (const char c : text) {
        const int digit = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (digit < 0)
            continue;
        bits = (bits << 6) | uint32_t(digit);
        if (++count % 4 != 1)
            bytes.push_back((unsigned char) (bits >> (6 - 2 * ((count - 1) % 4))));
    }
    std::vector<T> out(bytes.size() / sizeof(T));
    if (!out.empty())
        std::memcpy(out.data(), bytes.data(), out.size() * sizeof(T));
    return out;
}

// The triangles of a solid at the precision of the page.
indexed_triangle_set triangles_of(const Named& solid);

// The solid of one closed surface. One face per flat area, or per triangle where merging them spoils it.
TopoDS_Shape solid_of(const indexed_triangle_set& piece)
{
    const double volume = std::abs(its_volume(piece));
    auto sound = [volume](const TopoDS_Shape& s) {
        if (s.IsNull() || !TopExp_Explorer(s, TopAbs_SOLID).More() || !BRepCheck_Analyzer(s).IsValid() ||
            std::abs(std::abs(volume_of(s)) - volume) > 1e-2 * volume)
            return false;
        // An outline that nearly crosses itself passes for valid, but its face gets no triangles.
        const indexed_triangle_set its = triangles_of({ s, {} });
        return its_num_open_edges(its) == 0 && std::abs(std::abs(its_volume(its)) - volume) <= 1e-2 * volume;
    };
    for (const double merge_angle : { 0.5, 0. }) {
        GeometryEngine::MeshBrepStats stats;
        TopoDS_Shape                  shape = GeometryEngine::mesh_to_brep(piece, 1e-3, merge_angle, stats, false);
        if (!stats.is_solid || stats.faces_failed > 0)
            break;
        if (sound(shape))
            return shape;
        // The corners of a merged face are only nearly on its plane, as a mesh has rounded coordinates.
        ShapeFix_Shape fix(shape);
        fix.Perform();
        shape = fix.Shape();
        if (sound(shape))
            return shape;
    }
    throw ParametricError("mesh_invalid");
}

// The triangles a feature holds, at its scale.
indexed_triangle_set stored_mesh(const json& f)
{
    const json                  none    = json::object();
    const json&                 data    = f.contains("mesh") ? f["mesh"] : none;
    const std::vector<float>    points  = from_base64<float>(str(data, "v"));
    const std::vector<uint32_t> corners = from_base64<uint32_t>(str(data, "t"));
    // The whole scale, and one along each axis, which only a mesh can take without changing its kind of surfaces.
    const double                scale   = positive(f, "s") / 100.;
    Vec3f                       along;
    for (int i = 0; i < 3; ++i) {
        const std::string key = std::string("s") + AXES[i];
        along[i]              = float(scale * num(f, key.c_str(), 100.) / 100.);
        if (along[i] < 1e-5f)
            throw ParametricError("must_be_positive", key);
    }
    indexed_triangle_set        its;
    for (size_t i = 0; i + 2 < points.size(); i += 3) {
        const Vec3f p(points[i], points[i + 1], points[i + 2]);
        if (!p.allFinite())
            throw ParametricError("mesh_open");
        its.vertices.emplace_back(p.cwiseProduct(along));
    }
    for (size_t i = 0; i + 2 < corners.size(); i += 3) {
        if (std::max({ corners[i], corners[i + 1], corners[i + 2] }) >= its.vertices.size())
            throw ParametricError("mesh_open");
        its.indices.emplace_back(int(corners[i]), int(corners[i + 1]), int(corners[i + 2]));
    }
    return its;
}

// An object that was not drawn here. Its flat areas become one face each, every other triangle its
// own; their numbers are stable, as the mesh never changes.
Named from_mesh(const json& f, const std::string& id, std::map<std::string, Named>& known)
{
    const std::string key = json{ id, f.value("mesh", json()), num(f, "s"), num(f, "sx", 100.), num(f, "sy", 100.), num(f, "sz", 100.) }.dump();
    if (const auto it = known.find(key); it != known.end())
        return it->second;
    indexed_triangle_set its = stored_mesh(f);
    if (its.indices.empty() || its_num_open_edges(its) > 0)
        throw ParametricError("mesh_open");
    // Surfaces that touch may share the vertices there, which no solid can.
    if (!remove_flat_triangles(its, 1e-3)) {
        TriangleMesh mesh(its);
        if (!repair_mesh(mesh) || !remove_flat_triangles(mesh.its, 1e-3))
            throw ParametricError("mesh_open");
        its = std::move(mesh.its);
    }

    // Each closed surface is a solid, or a void when it is inside out.
    std::vector<Named> solids, voids;
    int                number = 0;
    for (const indexed_triangle_set& piece : its_split(its)) {
        if (std::abs(its_volume(piece)) < 1e-4f) // a speck, below what can be printed
            continue;
        Named n;
        n.shape = solid_of(piece);
        for (TopExp_Explorer it(n.shape, TopAbs_FACE); it.More(); it.Next())
            if (!n.names.IsBound(it.Current()))
                n.names.Bind(it.Current(), id + ".m" + std::to_string(number++));
        orient_outwards(n.shape);
        (its_volume(piece) < 0.f ? voids : solids).push_back(std::move(n));
    }
    if (solids.empty())
        std::swap(solids, voids);
    if (solids.empty())
        throw ParametricError("empty_result");
    Named out = std::move(solids.front());
    solids.erase(solids.begin());
    if (!solids.empty())
        out = boolean("add", out, solids);
    if (!voids.empty())
        out = boolean("cut", out, voids);
    check_solid(out, "mesh_invalid");
    if (known.size() >= 128) // an object taken apart is many of them
        known.clear();
    return known[key] = out;
}

// The measures of a thread, the same for a screw and for the hole it goes in: diameter, pitch, depth, the
// thickness of the ridge at its root (`w`) and at its tip (`crest`), which keeps a deep thread from coming
// to an edge.
struct ThreadSize
{
    double d, pitch, depth, w, crest;
};

// `d` replaces the diameter of the feature, when that follows from the hole.
ThreadSize thread_size(const json& f, std::optional<double> d = {})
{
    const ThreadSize t{ d ? *d : positive(f, "d"), positive(f, "pitch"), positive(f, "depth"), positive(f, "w"),
                        // Without one, as wide as flanks of 60 degrees leave it, but not to an edge.
                        num(f, "crest", -1.) < 0. ? 0. : positive(f, "crest") };
    if (t.w > t.pitch - 0.05)
        throw ParametricError("out_of_range", "w");
    if (t.crest > t.w)
        throw ParametricError("out_of_range", "crest");
    if (t.depth > t.d / 2. - 0.2)
        throw ParametricError("out_of_range", "depth");
    return t;
}

// A threaded rod around z from 0 to `h`: a ridge that climbs `pitch` a turn, from `depth` below the outside
// up to it, with a core inside. The ridge is ruled between two bands that wind round cylinders, one at its
// root and one at its crest. `c` widens everything by that much, for the shape cut out of a nut, which is
// also a little longer so that it opens both ends.
Named mended(const Named& n);
Named consolidated(const Named& n);
Named welded(const std::string& mode, const Named& target, const std::vector<Named>& tools);

// `faceted`: the ridge is made of flat triangles, 32 a turn on each side. OCCT finds where the exact ridge
// crosses a curved wall, but not always where it crosses flat ones.
Named threaded_rod(const ThreadSize& t, double h, double c, const std::string& id, bool faceted = false)
{
    const bool   inner = c > 0.;
    const double pitch = t.pitch, depth = t.depth;
    const double outside = t.d / 2. + c, core = t.d / 2. - depth + c;
    const double root  = std::min(t.w + c, pitch - 0.02);
    const double crest = t.crest > 0. ? std::min(t.crest + c, root) :
                                        std::clamp(root - 2. * depth * std::tan(PI_ / 6.), 0.06 * pitch, root);
    const double low = inner ? -0.01 : 0., high = h + (inner ? 0.01 : 0.);
    const int    turns = int(std::ceil((high - low) / pitch)) + 2;
    const double start = low - pitch;

    // Unrolled, a band is a strip that rises `pitch` every turn, with an edge every half turn. The edges
    // are made into 3D curves closely: the usual tolerance lets a turn cut inside the cylinder.
    auto band = [&](double radius, double width) {
        Handle(Geom_CylindricalSurface) surface = new Geom_CylindricalSurface(gp_Ax3(gp_Pnt(), gp_Dir(0, 0, 1)), radius);
        const double base = start + (root - width) / 2.;
        constexpr int STEPS = 2;
        auto U = [](int step) { return 2. * PI_ * step / STEPS + 0.4; }; // the seams of the cylinders are at 0
        const int last = turns * STEPS;
        const double rise = pitch / STEPS;
        auto edge = [&](double u0, double v0, double u1, double v1) {
            return BRepBuilderAPI_MakeEdge(GCE2d_MakeSegment(gp_Pnt2d(u0, v0), gp_Pnt2d(u1, v1)).Value(), surface).Edge();
        };
        BRepBuilderAPI_MakeWire wire;
        for (int i = 0; i < last; ++i)
            wire.Add(edge(U(i), base + rise * i, U(i + 1), base + rise * (i + 1)));
        wire.Add(edge(U(last), base + rise * last, U(last), base + width + rise * last));
        for (int i = last; i > 0; --i)
            wire.Add(edge(U(i), base + width + rise * i, U(i - 1), base + width + rise * (i - 1)));
        wire.Add(edge(U(0), base + width, U(0), base));
        if (!wire.IsDone())
            throw ParametricError("kernel", "thread");
        BRepLib::BuildCurves3d(wire.Wire(), 1e-6, GeomAbs_C1, 14, 64);
        return wire.Wire();
    };
    Named        turned, middle;
    const double inside = core - 0.25 * depth; // the ridge reaches into the core, so that the two overlap
    if (faceted) {
        // A section is a trapezoid, the root on the inside; it turns and rises `pitch` a turn.
        constexpr int        STEPS    = 32;
        const int            last     = turns * STEPS;
        const double         rz[4][2] = { { inside, 0. }, { outside, (root - crest) / 2. }, { outside, (root + crest) / 2. }, { inside, root } };
        indexed_triangle_set its;
        for (int i = 0; i <= last; ++i) {
            const double a = 2. * PI_ * i / STEPS, z = start + pitch * i / STEPS;
            for (const auto& [r, dz] : rz)
                its.vertices.emplace_back(float(r * std::cos(a)), float(r * std::sin(a)), float(z + dz));
        }
        for (int i = 0; i < last; ++i)
            for (int k = 0; k < 4; ++k) {
                const int a = 4 * i + k, b = 4 * i + (k + 1) % 4;
                its.indices.emplace_back(a, b, b + 4);
                its.indices.emplace_back(a, b + 4, a + 4);
            }
        const int end = 4 * last;
        its.indices.emplace_back(0, 2, 1);
        its.indices.emplace_back(0, 3, 2);
        its.indices.emplace_back(end, end + 1, end + 2);
        its.indices.emplace_back(end, end + 2, end + 3);
        if (its_volume(its) < 0.)
            for (auto& tri : its.indices)
                std::swap(tri[1], tri[2]);
        turned.shape = solid_of(its);
    } else {
        BRepOffsetAPI_ThruSections ridge(true, true);
        ridge.AddWire(band(inside, root));
        ridge.AddWire(band(outside, crest));
        ridge.CheckCompatibility(false);
        ridge.Build();
        if (!ridge.IsDone())
            throw ParametricError("kernel", "thread");
        turned.shape = ridge.Shape();
    }
    middle.shape = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0., 0., start), gp_Dir(0, 0, 1)), core, pitch * (turns + 1)).Shape();
    // The ends are cut off by a block below and one above. Where they cut the ridge, its outline may cross
    // itself by a hair.
    auto block = [&](double from, double to) {
        Named b;
        b.shape = BRepPrimAPI_MakeBox(gp_Pnt(-outside - 1., -outside - 1., from), 2. * outside + 2., 2. * outside + 2., to - from).Shape();
        name_primitive(b, id);
        return b;
    };
    return mended(boolean("cut", boolean("add", middle, { turned }), { block(start - 2. * pitch, low), block(high, start + pitch * (turns + 3)) }));
}

// A screw, with a head on top. `kind` internal is the inside of a nut, kept for the documents that have it:
// the internal thread is now cut into a hole (`tap`).
Named thread(const json& f, const std::string& id)
{
    const bool inner = str(f, "kind", "external") == "internal";
    const double h = positive(f, "h");
    Named out = threaded_rod(thread_size(f), h, inner ? std::max(0.001, num(f, "c")) : 0., id);

    const std::string head = inner ? "none" : str(f, "head", "hex");
    if (head != "none") {
        const double size = positive(f, "hd") / 2., tall = positive(f, "hh");
        Named top;
        if (head == "round")
            top.shape = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0., 0., h), gp_Dir(0, 0, 1)), size, tall).Shape();
        else {
            std::vector<Vec2d> corners; // across the flats
            for (int i = 0; i < 6; ++i)
                corners.emplace_back(size / std::cos(PI_ / 6.) * std::cos(PI_ / 3. * i), size / std::cos(PI_ / 6.) * std::sin(PI_ / 3. * i));
            gp_Trsf up;
            up.SetTranslation(gp_Vec(0., 0., h));
            top = transformed(prism(polygon(corners), gp_Vec(0., 0., tall), id + ".head"), up);
        }
        name_primitive(top, id + ".head");
        out = boolean("add", out, { top });
    }
    check_solid(out, "kernel");
    return out;
}

// A hole as a thread is cut into it: its axis, from where it opens, its length, how near to the axis its
// walls come and, if it is round, its radius.
struct HoleShape
{
    gp_Ax1 axis;
    double length;
    double reach;
    double radius;
};

// A hole is found where it opens on a flat face: its edge there is an inner outline of that face, and its
// axis goes through the middle of that outline.
HoleShape hole_of(const TopoDS_Shape& solid, const TopoDS_Face& wall)
{
    auto is_hole = [&solid](const gp_Pnt& inside) {
        BRepClass3d_SolidClassifier classify(solid, inside, 1e-6);
        if (classify.State() != TopAbs_OUT)
            throw ParametricError("not_a_hole");
    };
    TopTools_IndexedDataMapOfShapeListOfShape faces_of_edge;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, faces_of_edge);
    for (TopExp_Explorer e(wall, TopAbs_EDGE); e.More(); e.Next()) {
        if (!faces_of_edge.Contains(e.Current()))
            continue;
        for (const TopoDS_Shape& other : faces_of_edge.FindFromKey(e.Current())) {
            const TopoDS_Face face = TopoDS::Face(other);
            if (face.IsSame(wall) || BRepAdaptor_Surface(face).GetType() != GeomAbs_Plane)
                continue;
            const TopoDS_Wire outer = BRepTools::OuterWire(face);
            for (TopExp_Explorer w(face, TopAbs_WIRE); w.More(); w.Next()) {
                const TopoDS_Wire outline = TopoDS::Wire(w.Current());
                bool              on      = false;
                for (TopExp_Explorer x(outline, TopAbs_EDGE); x.More() && !on; x.Next())
                    on = x.Current().IsSame(e.Current());
                if (!on || outline.IsSame(outer))
                    continue;
                // Into the body, from the middle of the outline.
                gp_Dir into = BRepAdaptor_Surface(face).Plane().Axis().Direction();
                if (face.Orientation() != TopAbs_REVERSED)
                    into.Reverse();
                GProp_GProps line;
                BRepGProp::LinearProperties(outline, line);
                const gp_Pnt middle = line.CentreOfMass();
                is_hole(middle.Translated(gp_Vec(into) * 0.05));
                // The walls are the faces along the outline; the hole is as long as they reach.
                TopoDS_Compound walls;
                BRep_Builder    builder;
                builder.MakeCompound(walls);
                double length = 0.;
                for (TopExp_Explorer x(outline, TopAbs_EDGE); x.More(); x.Next())
                    for (const TopoDS_Shape& side : faces_of_edge.FindFromKey(x.Current()))
                        if (!side.IsSame(face)) {
                            builder.Add(walls, side);
                            for (TopExp_Explorer v(side, TopAbs_VERTEX); v.More(); v.Next())
                                length = std::max(length, gp_Vec(middle, BRep_Tool::Pnt(TopoDS::Vertex(v.Current()))).Dot(gp_Vec(into)));
                        }
                if (length < 1e-3)
                    throw ParametricError("not_a_hole");
                BRepExtrema_DistShapeShape nearest(BRepBuilderAPI_MakeEdge(middle, middle.Translated(gp_Vec(into) * length)).Edge(), walls);
                if (!nearest.IsDone() || nearest.Value() < 0.1)
                    throw ParametricError("not_a_hole");
                // A round hole is one whose walls are all one cylinder about its axis.
                double radius = -1.;
                for (TopExp_Explorer x(walls, TopAbs_FACE); x.More() && radius != 0.; x.Next()) {
                    const BRepAdaptor_Surface side(TopoDS::Face(x.Current()));
                    const bool round = side.GetType() == GeomAbs_Cylinder && gp_Lin(side.Cylinder().Axis()).Distance(middle) < 1e-3 &&
                                       side.Cylinder().Axis().Direction().IsParallel(into, 1e-6) &&
                                       (radius < 0. || std::abs(side.Cylinder().Radius() - radius) < 1e-6);
                    radius = round ? side.Cylinder().Radius() : 0.;
                }
                radius = std::max(radius, 0.);
                return { gp_Ax1(middle, into), length, radius > 0. ? radius : nearest.Value(), radius };
            }
        }
    }
    const BRepAdaptor_Surface surface(wall);
    // One that does not open on a flat face is known by its wall, if that is round.
    if (surface.GetType() == GeomAbs_Cylinder) {
        const gp_Cylinder cylinder = surface.Cylinder();
        const gp_Ax1      axis     = cylinder.Axis();
        double            u0, u1, v0, v1;
        BRepTools::UVBounds(wall, u0, u1, v0, v1);
        // Just inside the wall, towards the axis, there is nothing in a hole and material in a boss.
        const gp_Pnt on   = surface.Value((u0 + u1) / 2., (v0 + v1) / 2.);
        const gp_Pnt foot = ElCLib::Value(ElCLib::Parameter(gp_Lin(axis), on), gp_Lin(axis));
        is_hole(on.Translated(gp_Vec(on, foot).Normalized() * std::min(0.05, cylinder.Radius() / 10.)));
        return { gp_Ax1(axis.Location().Translated(gp_Vec(axis.Direction()) * v0), axis.Direction()), v1 - v0, cylinder.Radius(), cylinder.Radius() };
    }

    throw ParametricError("hole_not_flat");
}

// An internal thread cut along the whole length of a hole. `start` screw, for a round hole: the hole is
// filled first, so that its diameter does not matter, and the thread of a screw of diameter `d` is cut,
// `c` wider all round. `start` wall, and any hole that is not round: the thread starts where the walls
// come nearest to the axis, such as the teeth of a gear, and is cut `depth` into them.
Named tap(const json& f, const Named& solid, const std::string& id, double& fits)
{
    const std::string ref  = str(f, "face");
    const TopoDS_Face wall = TopoDS::Face(pick(faces_of(solid), ref.empty() ? std::vector<std::string>{} : std::vector<std::string>{ ref }).front());
    const HoleShape   hole = hole_of(solid.shape, wall);
    const bool        fill = hole.radius > 0. && str(f, "start", "screw") == "screw";
    const ThreadSize  t    = fill ? thread_size(f) : thread_size(f, 2. * (hole.reach + positive(f, "depth")));
    const double      c    = std::max(0.001, num(f, "c"));
    fits                   = t.d;
    gp_Trsf along;
    along.SetDisplacement(gp_Ax3(), gp_Ax3(hole.axis.Location(), hole.axis.Direction()));
    Named filled = solid;
    if (fill) {
        Named plug;
        plug.shape = BRepPrimAPI_MakeCylinder(gp_Ax2(), hole.radius, hole.length).Shape();
        name_primitive(plug, id + ".fill");
        filled = boolean("add", solid, { transformed(plug, along) });
    }
    // Where the ends of the helix meet the flat faces of the body, the cut comes out invalid for some
    // lengths. The thread can start anywhere round, so it is turned a little and cut again. Where the
    // exact one is not cut at all, as by flat walls, the faceted one is.
    const double before = volume_of(filled.shape);
    Named        out;
    for (const bool faceted : { false, true }) {
        const Named rod = threaded_rod(t, hole.length, c, id, faceted);
        for (int attempt = 0; attempt < 6; ++attempt) {
            gp_Trsf turn;
            turn.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 0, 1)), 2. * PI_ * 0.17 * attempt);
            out = mended(boolean("cut", filled, { transformed(rod, along * turn) }));
            if (BRepCheck_Analyzer(out.shape).IsValid())
                break;
        }
        if (BRepCheck_Analyzer(out.shape).IsValid() && volume_of(out.shape) < before - 1e-3)
            break;
    }
    check_solid(out, "invalid_result");
    return out;
}

// Standing on z = 0, centred on the origin.
std::optional<Named> primitive(const std::string& type, const json& f, const std::string& id, State& state)
{
    Named n;
    if (type == "box") {
        const double l = positive(f, "l"), w = positive(f, "w"), h = positive(f, "h");
        n.shape = BRepPrimAPI_MakeBox(gp_Pnt(-l / 2., -w / 2., 0.), l, w, h).Shape();
    } else if (type == "cylinder") {
        const double d = positive(f, "d"), h = positive(f, "h");
        // An open end goes on into what it ends in, so that no skin is left between them.
        const std::string open = str(f, "open");
        const double      low = open == "both" || open == "start" ? 0.01 : 0., high = open == "both" || open == "end" ? 0.01 : 0.;
        n.shape = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0., 0., -low), gp_Dir(0, 0, 1)), d / 2., h + low + high).Shape();
    } else if (type == "cone") {
        const double d1 = num(f, "d1"), d2 = num(f, "d2"), h = positive(f, "h");
        if (d1 < 0. || d2 < 0. || std::max(d1, d2) < 1e-3)
            throw ParametricError("must_be_positive", d1 < 1e-3 ? "d1" : "d2");
        n.shape = std::abs(d1 - d2) < 1e-4 ? BRepPrimAPI_MakeCylinder(d1 / 2., h).Shape() : BRepPrimAPI_MakeCone(d1 / 2., d2 / 2., h).Shape();
    } else if (type == "sphere") {
        const double r = positive(f, "d") / 2.;
        n.shape = BRepPrimAPI_MakeSphere(gp_Pnt(0., 0., r), r).Shape();
    } else if (type == "torus") {
        const double ring = positive(f, "d") / 2., tube = positive(f, "t") / 2.;
        if (tube >= ring)
            throw ParametricError("torus_shape");
        n.shape = BRepPrimAPI_MakeTorus(gp_Ax2(gp_Pnt(0., 0., tube), gp_Dir(0, 0, 1)), ring, tube).Shape();
    } else if (type == "tube") {
        const double d = positive(f, "d"), di = positive(f, "di"), h = positive(f, "h");
        if (di >= d - 1e-3)
            throw ParametricError("tube_shape");
        Named outer, inner;
        outer.shape = BRepPrimAPI_MakeCylinder(d / 2., h).Shape();
        inner.shape = BRepPrimAPI_MakeCylinder(di / 2., h).Shape();
        name_primitive(outer, id);
        name_rest(inner, id + ".inner");
        n = boolean("cut", outer, { inner });
    } else if (type == "prism") {
        const int          sides = count_of(f, "n", 3, 200);
        const double       r = positive(f, "d") / 2., h = positive(f, "h");
        std::vector<Vec2d> corners;
        for (int i = 0; i < sides; ++i) {
            const double a = PI_ / 2. + 2. * PI_ * i / sides;
            corners.emplace_back(r * std::cos(a), r * std::sin(a));
        }
        n = prism(polygon(corners), gp_Vec(0., 0., h), id);
    } else if (type == "wedge") {
        const double l = positive(f, "l"), w = positive(f, "w"), h = positive(f, "h");
        const double top = num(f, "t");
        if (top < 0.)
            throw ParametricError("must_be_positive", "t");
        std::vector<Vec2d> corners{ { -l / 2., 0. }, { l / 2., 0. } };
        // Upright at the left, sloping at the right.
        corners.emplace_back(-l / 2. + top, h);
        if (top > 1e-3)
            corners.emplace_back(-l / 2., h);
        n = prism(polygon(corners), gp_Vec(0., 0., w), id);
        gp_Trsf stand, centre;
        stand.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(1, 0, 0)), PI_ / 2.);
        centre.SetTranslation(gp_Vec(0., w / 2., 0.));
        n = transformed(n, centre * stand);
    } else if (type == "thread")
        n = thread(f, id);
    else if (type == "mesh")
        n = from_mesh(f, id, *state.meshes);
    else
        return std::nullopt;
    name_primitive(n, id);
    return transformed(n, placement(f));
}

// How far a cut has to reach to leave a body, from a plane near it.
double reach(const TopoDS_Shape& shape, const gp_Pnt& from)
{
    const Bnd_Box box = bounds(shape);
    return diagonal(box) + from.Distance(box_center(box)) + 1.;
}

Named extrude(const json& f, State& state, const std::string& id)
{
    const Sketch&     sketch  = state.sketch(str(f, "sketch"));
    const Named       region  = sketch.region();
    const std::string dir     = str(f, "dir", "up");
    const bool        through = flag(f, "through") && str(f, "op") != "new";
    const double      length  = through ? reach(state.solid_body(str(f, "target")).solid.shape, sketch.frame.Location()) : positive(f, "h");
    const gp_Vec      n(sketch.frame.Direction());

    Named solid;
    if (dir == "both") {
        gp_Trsf back;
        const double half = through ? length : length / 2.;
        back.SetTranslation(n * -half);
        solid = prism(transformed(region, back), n * (2. * half), id);
    } else
        solid = prism(region, n * (dir == "down" ? -length : length), id);

    const double taper = num(f, "taper");
    if (std::abs(taper) < 1e-6)
        return solid;
    if (std::abs(taper) > 80.)
        throw ParametricError("out_of_range", "taper");
    const gp_Dir            pull = dir == "down" ? sketch.frame.Direction().Reversed() : sketch.frame.Direction();
    BRepOffsetAPI_DraftAngle op(solid.shape);
    for (Names::Iterator it(solid.names); it.More(); it.Next()) {
        if (it.Value().compare(0, id.size() + 3, id + ".s.") != 0)
            continue;
        op.Add(TopoDS::Face(it.Key()), pull, taper * PI_ / 180., gp_Pln(sketch.frame));
        if (!op.AddDone())
            throw ParametricError("taper_failed");
    }
    op.Build();
    if (!op.IsDone())
        throw ParametricError("taper_failed");
    Named out;
    out.shape = op.Shape();
    carry_names(solid.names, op, out.names);
    name_rest(out, id + ".f");
    check_solid(out, "taper_failed");
    return out;
}

Named revolve(const json& f, State& state, const std::string& id)
{
    const Sketch& sketch   = state.sketch(str(f, "sketch"));
    const bool    vertical = str(f, "axis", "y") == "y";
    const double  offset   = num(f, "offset"), angle = num(f, "angle", 360.);
    if (std::abs(angle) < 0.01 || std::abs(angle) > 360.)
        throw ParametricError("out_of_range", "angle");
    bool before = false, after = false;
    for (const Contour& c : sketch.contours)
        for (const Vec2d& p : c.points) {
            const double d = (vertical ? p.x() : p.y()) - offset;
            before |= d < -1e-3;
            after |= d > 1e-3;
        }
    if (before && after)
        throw ParametricError("revolve_axis");
    const gp_Dir along  = vertical ? sketch.frame.YDirection() : sketch.frame.XDirection();
    const gp_Dir across = vertical ? sketch.frame.XDirection() : sketch.frame.YDirection();
    const gp_Ax1 axis(sketch.frame.Location().Translated(gp_Vec(across) * offset), along);
    const Named  region = sketch.region();
    if (std::abs(angle) > 360. - 1e-6) {
        BRepPrimAPI_MakeRevol op(region.shape, axis);
        return swept(op, region, id);
    }
    BRepPrimAPI_MakeRevol op(region.shape, axis, angle * PI_ / 180.);
    return swept(op, region, id);
}

Named loft(const json& f, State& state, const std::string& id)
{
    const std::vector<std::string> sections = strings(f, "sketches");
    if (sections.size() < 2)
        throw ParametricError("loft_sections");
    BRepOffsetAPI_ThruSections op(true, flag(f, "ruled"), 1e-6);
    for (const std::string& s : sections) {
        const Named     region = state.sketch(s).region();
        TopExp_Explorer face(region.shape, TopAbs_FACE);
        op.AddWire(BRepTools::OuterWire(TopoDS::Face(face.Current())));
        face.Next();
        if (face.More())
            throw ParametricError("loft_outline");
    }
    op.Build();
    if (!op.IsDone())
        throw ParametricError("loft_failed");
    Named out;
    out.shape = op.Shape();
    out.names.Bind(op.FirstShape(), id + ".base");
    out.names.Bind(op.LastShape(), id + ".end");
    name_rest(out, id + ".s");
    orient_outwards(out.shape);
    check_solid(out, "loft_failed");
    return out;
}

// The profile is carried to the start of the path and turned square to it, its origin on the path,
// so it can be drawn anywhere.
Named sweep(const json& f, State& state, const std::string& id)
{
    const Sketch& profile = state.sketch(str(f, "sketch"));
    const Sketch& guide   = state.sketch(str(f, "path"));
    if (guide.contours.empty())
        throw ParametricError("sketch_empty");
    const TopoDS_Wire&      spine = guide.contours.front().wire;
    BRepTools_WireExplorer  first(spine);
    const TopoDS_Edge       edge = first.Current();
    const BRepAdaptor_Curve curve(edge);
    const bool              backwards = edge.Orientation() == TopAbs_REVERSED;
    gp_Pnt                  start;
    gp_Vec                  tangent;
    curve.D1(backwards ? curve.LastParameter() : curve.FirstParameter(), start, tangent);
    if (backwards)
        tangent.Reverse();
    const gp_Dir up = guide.frame.Direction();
    gp_Trsf      carry;
    carry.SetDisplacement(profile.frame, gp_Ax3(start, gp_Dir(tangent), up.Crossed(gp_Dir(tangent))));
    const Named region = transformed(profile.region(), carry);

    // Sharp corners are mitred; where a curve meets one this may fail, and the corner is rounded.
    auto along = [&](const TopoDS_Wire& outline, const std::string& name) {
        for (BRepBuilderAPI_TransitionMode corner : { BRepBuilderAPI_RightCorner, BRepBuilderAPI_RoundCorner }) {
            try {
                BRepOffsetAPI_MakePipeShell op(spine);
                op.SetMode(up);
                op.SetTransitionMode(corner);
                op.Add(outline, false, false);
                op.Build();
                if (!op.IsDone() || !op.MakeSolid())
                    continue;
                Named n;
                n.shape = op.Shape();
                for (const auto& [end, end_name] : { std::pair(op.FirstShape(), ".base"), std::pair(op.LastShape(), ".end") })
                    if (!end.IsNull() && end.ShapeType() == TopAbs_FACE)
                        n.names.Bind(end, id + end_name);
                name_rest(n, name);
                orient_outwards(n.shape);
                check_solid(n, "sweep_failed");
                return n;
            } catch (const std::exception&) {
                // The other corner may still work.
            }
        }
        throw ParametricError("sweep_failed");
    };
    std::vector<Named> pieces;
    for (TopExp_Explorer face(region.shape, TopAbs_FACE); face.More(); face.Next()) {
        const TopoDS_Wire outer = BRepTools::OuterWire(TopoDS::Face(face.Current()));
        std::vector<Named> holes;
        for (TopExp_Explorer w(face.Current(), TopAbs_WIRE); w.More(); w.Next())
            if (!w.Current().IsSame(outer))
                holes.push_back(along(TopoDS::Wire(w.Current()), id + ".inner"));
        Named piece = along(outer, id + ".s");
        pieces.push_back(holes.empty() ? std::move(piece) : boolean("cut", piece, holes));
    }
    Named out = pieces.front();
    pieces.erase(pieces.begin());
    if (!pieces.empty())
        out = boolean("add", out, pieces);
    check_solid(out, "sweep_failed");
    return out;
}

// The box around a body or around what a feature made.
Extents extents(const Body& body);
Extents extents(const TopoDS_Shape& shape)
{
    const Bnd_Box box = bounds(shape);
    if (box.IsVoid())
        throw ParametricError("empty_result");
    const gp_Pnt lo = box.CornerMin(), hi = box.CornerMax();
    return { { lo.X(), lo.Y(), lo.Z() }, { hi.X(), hi.Y(), hi.Z() } };
}
Extents extents(const Place& place)
{
    Extents e = extents(place.shape);
    if (place.through) {
        const Extents host = extents(place.host);
        const gp_XYZ  way  = place.through->XYZ();
        for (int i = 0; i < 3; ++i)
            if (std::abs(way.Coord(i + 1)) > 0.01) {
                e.min[i] = std::max(e.min[i], host.min[i]);
                e.max[i] = std::min(e.max[i], host.max[i]);
            }
    }
    return e;
}
Extents reference(const State& state, const From& from)
{
    if (!from.step)
        for (const Body& b : state.bodies)
            if (b.id == from.ref)
                return extents(b);
    const auto it = state.places.find(from.ref);
    if (it == state.places.end())
        throw ParametricError("no_reference");
    return extents(it->second);
}

// Where the axis of a hole meets its face. Positioned from an object, it keeps two of the three axes:
// the one that points most out of the face follows from them.
gp_Pnt hole_point(const json& f, const State& state, const gp_Ax3& face, double radius, std::vector<int>& axes)
{
    const gp_XYZ n   = face.Direction().XYZ();
    int          out = 0;
    for (int i = 1; i < 3; ++i)
        if (std::abs(n.Coord(i + 1)) > std::abs(n.Coord(out + 1)) + 1e-9)
            out = i;
    for (int i = 0; i < 3; ++i)
        if (i != out)
            axes.push_back(i);
    const From from(f);
    if (!from)
        return face.Location().Translated(gp_Vec(face.XDirection()) * num(f, "x") + gp_Vec(face.YDirection()) * num(f, "y"));
    const Extents ref  = reference(state, from);
    gp_XYZ        p    = face.Location().XYZ();
    double        rise = 0.;
    for (int i : axes) {
        const double c = p.Coord(i + 1), half = radius * std::sqrt(std::max(0., 1. - n.Coord(i + 1) * n.Coord(i + 1)));
        const double shift = shift_to(from.side[i], num(f, AXES[i]), c - half, c + half, ref.min[i], ref.max[i]);
        p.SetCoord(i + 1, c + shift);
        rise -= shift * n.Coord(i + 1) / n.Coord(out + 1);
    }
    p.SetCoord(out + 1, p.Coord(out + 1) + rise);
    return gp_Pnt(p);
}

struct Hole
{
    Named            tool;
    gp_Dir           way;
    gp_Pnt           at;
    std::vector<int> axes;
};

Hole hole(const json& f, State& state, const std::string& id)
{
    const Named&              solid = state.solid_body(str(f, "target")).solid;
    const std::string         ref   = str(f, "face");
    const std::vector<TopoDS_Shape> faces = pick(faces_of(solid), ref.empty() ? std::vector<std::string>{} : std::vector<std::string>{ ref });
    const std::optional<gp_Ax3> frame = face_frame(TopoDS::Face(faces.front()));
    if (!frame)
        throw ParametricError("face_not_flat");
    const double      d     = positive(f, "d");
    const std::string style = str(f, "style");
    const bool        headed = style == "cbore" || style == "csink";
    std::vector<int>  axes;
    const gp_Pnt      at = hole_point(f, state, *frame, (headed ? std::max(d, num(f, "d2")) : d) / 2., axes);
    const gp_Ax2      down(at, frame->Direction().Reversed());

    auto part = [](const TopoDS_Shape& shape, const std::string& name) {
        Named n;
        n.shape = shape;
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next())
            n.names.Bind(it.Current(), name + (BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType() == GeomAbs_Plane ? ".floor" : ".wall"));
        return n;
    };
    Named tool = part(BRepPrimAPI_MakeCylinder(down, d / 2., flag(f, "through", true) ? reach(solid.shape, at) : positive(f, "depth")).Shape(), id);
    if (headed) {
        const double head = positive(f, "d2");
        if (head <= d)
            throw ParametricError("hole_head");
        // A countersink is the usual 90 degree one.
        tool = boolean("add", tool, { style == "cbore" ?
            part(BRepPrimAPI_MakeCylinder(down, head / 2., positive(f, "depth2")).Shape(), id + ".head") :
            part(BRepPrimAPI_MakeCone(down, head / 2., d / 2., (head - d) / 2.).Shape(), id + ".head") });
    }
    return { std::move(tool), down.Direction(), at, std::move(axes) };
}

Named round_edges(const json& f, const Named& solid, const std::string& id, bool chamfer)
{
    const std::vector<SubShape> edges = edges_of(solid);
    std::vector<std::string>    refs  = strings(f, "edges");
    if (flag(f, "all")) {
        refs.clear();
        for (const SubShape& e : edges)
            if (!e.smooth)
                refs.push_back(e.ref);
    }
    const std::vector<TopoDS_Shape> picked = pick(edges, refs);
    const char*  failed = chamfer ? "chamfer_failed" : "fillet_failed";
    const double size   = positive(f, chamfer ? "d" : "r");

    auto finish = [&](auto& op) {
        try {
            op.Build();
        } catch (const std::exception&) {
            throw ParametricError(failed);
        }
        if (!op.IsDone())
            throw ParametricError(failed);
        Named out;
        out.shape = op.Shape();
        carry_names(solid.names, op, out.names);
        for (const SubShape& e : edges)
            name_generated(op, e.shape, id + ".r(" + nested(e.base) + ")", out.names);
        name_rest(out, id + ".corner");
        check_solid(out, failed);
        return out;
    };
    // Adding one edge takes the edges that run on smoothly from it, so a later one may be in already.
    if (chamfer) {
        BRepFilletAPI_MakeChamfer op(solid.shape);
        for (const TopoDS_Shape& e : picked)
            if (op.Contour(TopoDS::Edge(e)) == 0)
                op.Add(size, TopoDS::Edge(e));
        return finish(op);
    }
    BRepFilletAPI_MakeFillet op(solid.shape);
    for (const TopoDS_Shape& e : picked)
        if (op.Contour(TopoDS::Edge(e)) == 0)
            op.Add(size, TopoDS::Edge(e));
    return finish(op);
}

Named shell(const json& f, const Named& solid, const std::string& id)
{
    const double                   wall = positive(f, "t");
    const std::vector<std::string> open = strings(f, "faces");
    // The hollow alone, which is then let out through the flat faces to open.
    auto hollow = [&](const ShapeList& openings) {
        BRepOffsetAPI_MakeOffsetShape op;
        op.PerformByJoin(solid.shape, -wall, 1e-3);
        if (!op.IsDone())
            throw ParametricError("shell_failed");
        std::vector<Named> tools(1);
        tools.front().shape = op.Shape();
        name_rest(tools.front(), id + ".inner");
        orient_outwards(tools.front().shape);
        check_solid(tools.front(), "shell_failed");
        for (const TopoDS_Shape& face : openings) {
            const std::optional<gp_Ax3> frame = face_frame(TopoDS::Face(face));
            if (!frame || op.Generated(face).IsEmpty())
                throw ParametricError("shell_failed");
            for (const TopoDS_Shape& inner : op.Generated(face)) {
                Named way;
                way.shape = BRepPrimAPI_MakePrism(inner, gp_Vec(frame->Direction()) * (1.001 * wall)).Shape();
                name_rest(way, id + ".rim");
                orient_outwards(way.shape);
                tools.push_back(std::move(way));
            }
        }
        return boolean("cut", solid, tools);
    };
    if (open.empty())
        return hollow({});
    ShapeList removed;
    for (const TopoDS_Shape& face : pick(faces_of(solid), open))
        removed.Append(face);
    try {
        BRepOffsetAPI_MakeThickSolid op;
        op.MakeThickSolidByJoin(solid.shape, removed, -wall, 1e-3);
        if (op.IsDone()) {
            Named out;
            out.shape = op.Shape();
            carry_names(solid.names, op, out.names);
            for (Names::Iterator it(solid.names); it.More(); it.Next())
                name_generated(op, it.Key(), id + ".in(" + nested(it.Value()) + ")", out.names);
            name_rest(out, id + ".rim");
            orient_outwards(out.shape);
            check_solid(out, "shell_failed");
            // When it cannot offset the faces, the kernel may hand back the body as it was.
            if (volume_of(out.shape) < volume_of(solid.shape) * (1. - 1e-6))
                return out;
        }
    } catch (const std::exception&) {
        // The hollow may still work. The kernel's other way of joining the faces can take minutes.
    }
    Named out = hollow(removed);
    check_solid(out, "shell_failed");
    return out;
}

// The transforms of the copies a pattern or a mirror adds, the original not included.
std::vector<gp_Trsf> copies_of(const std::string& type, const json& f)
{
    std::vector<gp_Trsf> out;
    if (type == "mirror") {
        const gp_Ax3 plane = base_plane(str(f, "plane", "YZ"), num(f, "offset"));
        gp_Trsf      t;
        t.SetMirror(gp_Ax2(plane.Location(), plane.Direction()));
        out.push_back(t);
        return out;
    }
    const int n = count_of(f, "n", 1, 500);
    if (type == "lpattern") {
        const int    rows = f.contains("p") && f["p"].contains("n2") ? count_of(f, "n2", 1, 500) : 1;
        const gp_Vec step(num(f, "dx"), num(f, "dy"), num(f, "dz")), row(num(f, "dx2"), num(f, "dy2"), num(f, "dz2"));
        if (n * rows > 1000)
            throw ParametricError("out_of_range", "n");
        if ((n > 1 && step.Magnitude() < 1e-3) || (rows > 1 && row.Magnitude() < 1e-3))
            throw ParametricError("pattern_step");
        for (int j = 0; j < rows; ++j)
            for (int i = 0; i < n; ++i)
                if (i + j > 0) {
                    gp_Trsf t;
                    t.SetTranslation(step * i + row * j);
                    out.push_back(t);
                }
        return out;
    }
    const std::string axis  = str(f, "axis", "z");
    const double      angle = num(f, "angle", 360.);
    // A full turn is divided evenly; less than that is spanned from the first copy to the last.
    const double step = std::abs(angle) > 360. - 1e-6 ? angle / n : n > 1 ? angle / (n - 1) : 0.;
    if (n > 1 && std::abs(step) < 1e-3)
        throw ParametricError("out_of_range", "angle");
    const gp_Ax1 about(gp_Pnt(num(f, "cx"), num(f, "cy"), num(f, "cz")), axis == "x" ? gp_Dir(1, 0, 0) : axis == "y" ? gp_Dir(0, 1, 0) : gp_Dir(0, 0, 1));
    for (int i = 1; i < n; ++i) {
        gp_Trsf t;
        t.SetRotation(about, step * i * PI_ / 180.);
        out.push_back(t);
    }
    return out;
}

// ---- Features --------------------------------------------------------------------------------

gp_Trsf translation(const Vec3d& v)
{
    gp_Trsf t;
    t.SetTranslation(gp_Vec(v.x(), v.y(), v.z()));
    return t;
}

// What moves a feature from where it is to where its distances put it, along the axes it can move.
Vec3d shift_from(const State& state, const json& f, const Extents& own, const std::vector<int>& axes)
{
    Vec3d      shift = Vec3d::Zero();
    const From from(f);
    if (!from)
        return shift;
    const Extents ref = reference(state, from);
    for (int i : axes)
        shift[i] = shift_to(from.side[i], num(f, AXES[i]), own.min[i], own.max[i], ref.min[i], ref.max[i]);
    return shift;
}

// Starts a body with a solid, or joins it to, cuts it from or intersects it with the target. `through` is
// the way of one that goes through everything, along which it has no position. A hole is already in place.
// `nominal` is the solid to measure, when that is not the one to build with.
void place(State& state, const json& f, const std::string& id, Named solid, const std::optional<gp_Dir>& through = {}, const Hole* drilled = nullptr,
           TopoDS_Shape nominal = {})
{
    const std::string op = str(f, "op", "new");
    check_solid(solid, "invalid_result");
    if (nominal.IsNull())
        nominal = solid.shape;
    Placed placed;
    if (drilled != nullptr) {
        placed.at   = Vec3d(drilled->at.X(), drilled->at.Y(), drilled->at.Z());
        placed.axes = drilled->axes;
    } else {
        // Scaled about the middle of its foot, so that it stays where it stands. A mesh is scaled as it is read.
        const double scale = str(f, "type") == "mesh" ? 1. : num(f, "s", 100.) / 100.;
        if (scale < 1e-3)
            throw ParametricError("must_be_positive", "s");
        if (std::abs(scale - 1.) > 1e-9) {
            const Extents e = extents(nominal);
            gp_Trsf       size;
            size.SetScale(gp_Pnt(0.5 * (e.min.x() + e.max.x()), 0.5 * (e.min.y() + e.max.y()), e.min.z()), scale);
            solid   = transformed(solid, size);
            nominal = transformed({ nominal, {} }, size).shape;
        }
        for (int i = 0; i < 3; ++i)
            if (!through || std::abs(through->XYZ().Coord(i + 1)) < 0.01)
                placed.axes.push_back(i);
        const Vec3d shift = From(f) ? shift_from(state, f, extents(nominal), placed.axes) : Vec3d(Vec3d::Zero());
        if (shift.norm() > 1e-9) {
            solid   = transformed(solid, translation(shift));
            nominal = nominal.Moved(TopLoc_Location(translation(shift)));
        }
        placed.at = coordinates(f) + shift;
    }
    Place where{ nominal, op == "new" ? id : str(f, "target"), through, {} };
    if (through)
        where.host = state.solid_body(where.body).solid.shape;
    const Extents e = extents(where);
    placed.min      = e.min;
    placed.max      = e.max;
    if (op == "new") {
        state.bodies.push_back({ id, std::move(solid), {} });
        state.places[id] = std::move(where);
        state.placed[id] = std::move(placed);
        return;
    }
    Body& target = state.solid_body(str(f, "target"));
    Named result = op == "add" && flag(f, "unify") ? welded(op, target.solid, { solid }) : boolean(op, target.solid, { solid });
    check_solid(result, "invalid_result");
    target.solid    = std::move(result);
    state.tools[id] = { std::move(solid), op, target.id };
    state.places[id] = std::move(where);
    state.placed[id] = std::move(placed);
}

void repeat(State& state, const std::string& type, const json& f, const std::string& id)
{
    const std::vector<gp_Trsf> moves  = copies_of(type, f);
    const std::string          source = str(f, "source");
    const auto                 tool   = state.tools.find(source);
    const Named&               solid  = tool != state.tools.end() ? tool->second.solid : state.solid_body(source).solid;
    std::vector<Named>         copies;
    for (size_t i = 0; i < moves.size(); ++i)
        copies.push_back(transformed(solid, moves[i], id + "." + std::to_string(i + 1)));
    if (copies.empty())
        return;
    if (tool == state.tools.end() && flag(f, "separate")) {
        for (size_t i = 0; i < copies.size(); ++i)
            state.bodies.push_back({ moves.size() == 1 ? id : id + "." + std::to_string(i + 1), std::move(copies[i]), {} });
        return;
    }
    Body& target = state.solid_body(tool != state.tools.end() ? tool->second.target : source);
    Named result = boolean(tool != state.tools.end() ? tool->second.op : "add", target.solid, copies);
    check_solid(result, "invalid_result");
    target.solid = std::move(result);
}

void move(State& state, const json& f, const std::string& id)
{
    const std::string target = str(f, "target");
    Body&        body  = state.body(target);
    const gp_Pnt pivot = box_center(bounds(body.solid.shape));
    const double scale = num(f, "s", 100.) / 100.;
    if (scale < 1e-3)
        throw ParametricError("must_be_positive", "s");
    // Turns and scales about the middle of the body, then moves.
    gp_Trsf to_origin, back, size;
    to_origin.SetTranslation(gp_Vec(pivot, gp_Pnt()));
    back.SetTranslation(gp_Vec(gp_Pnt(), pivot));
    size.SetScale(gp_Pnt(), scale);
    gp_Trsf     t = back * placement(f) * size * to_origin;
    auto        moved_by = [&](const gp_Trsf& by) {
        Body moved = body;
        if (moved.modifiers.empty())
            moved.solid = transformed(body.solid, by);
        else
            moved.modifiers.push_back({ id, "move", 0., 0., by });
        return extents(moved);
    };
    Placed placed;
    placed.axes       = { 0, 1, 2 };
    Extents     own   = moved_by(t);
    const Vec3d shift = shift_from(state, f, own, placed.axes);
    t                 = translation(shift) * t;
    placed.min        = own.min + shift;
    placed.max        = own.max + shift;
    placed.at         = coordinates(f) + shift;
    state.placed[id]  = placed;
    const bool copy   = flag(f, "copy");
    if (!copy)
        for (auto& [feature, where] : state.places)
            if (where.body == target) {
                where.shape = transformed({ where.shape, {} }, t).shape;
                if (where.through) {
                    where.through = where.through->Transformed(t);
                    where.host    = transformed({ where.host, {} }, t).shape;
                }
            }
    if (!body.modifiers.empty()) {
        Body moved = body;
        moved.modifiers.push_back({ id, "move", 0., 0., t });
        if (copy) {
            moved.id = id;
            state.bodies.push_back(std::move(moved));
        } else
            body = std::move(moved);
    } else if (copy)
        state.bodies.push_back({ id, transformed(body.solid, t, id), {} });
    else
        body.solid = transformed(body.solid, t);
}

// ---- Pulling a face --------------------------------------------------------------------------

// Whether moving along `way` keeps a face on itself.
bool runs_along(const TopoDS_Face& face, const gp_Dir& way)
{
    const BRepAdaptor_Surface surface(face);
    switch (surface.GetType()) {
    case GeomAbs_Plane: return std::abs(surface.Plane().Axis().Direction().Dot(way)) < 3.5e-3; // a mesh is not exact
    case GeomAbs_Cylinder: return surface.Cylinder().Axis().Direction().IsParallel(way, 1e-4);
    case GeomAbs_SurfaceOfExtrusion: return surface.Direction().IsParallel(way, 1e-4);
    default: return false;
    }
}

// What is known of a face to tell where the body behind the pulled one can be cut.
struct Behind
{
    double  lo, hi;   // the depths it spans
    double  joined;   // the depth from which on it hangs together with the pulled face
    bool    along;
    double  facing;   // the area of a flat one seen along the way, negative when it faces inwards
    Bnd_Box box;      // seen along the way
};

// The faces of the solid the pulled one is on, or none when that is not found.
std::vector<Behind> faces_behind(const TopoDS_Shape& solid, const TopoDS_Face& picked, const gp_Pnt& origin, const gp_Dir& way)
{
    gp_Trsf local; // the face on z = 0, what is behind it below
    local.SetTransformation(gp_Ax3(origin, way));
    const TopLoc_Location there(local);

    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(solid, TopAbs_FACE, faces);
    std::vector<Behind> out;
    for (int i = 1; i <= faces.Extent(); ++i) {
        const TopoDS_Face face = TopoDS::Face(faces(i));
        const Bnd_Box     box  = bounds(face.Moved(there));
        Behind            b{ -box.CornerMax().Z(), -box.CornerMin().Z(), 1e30, runs_along(face, way), 0., box };
        if (const std::optional<gp_Ax3> frame = face_frame(face)) {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(face, props);
            b.facing = props.Mass() * frame->Direction().Dot(way);
        }
        out.push_back(b);
    }

    // The least depth at which a way along the faces leads to each one.
    NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapesAndUniqueAncestors(solid, TopAbs_EDGE, TopAbs_FACE, edges);
    std::vector<std::vector<std::pair<int, double>>> next(out.size());
    for (int i = 1; i <= edges.Extent(); ++i) {
        if (edges(i).Extent() != 2)
            continue;
        const int    a = faces.FindIndex(edges(i).First()) - 1, b = faces.FindIndex(edges(i).Last()) - 1;
        const double depth = -bounds(edges.FindKey(i).Moved(there)).CornerMax().Z();
        next[a].emplace_back(b, depth);
        next[b].emplace_back(a, depth);
    }
    const int start = faces.FindIndex(picked) - 1;
    if (start < 0)
        return {};
    std::set<std::pair<double, int>> open{ { -1e30, start } };
    out[start].joined = -1e30;
    while (!open.empty()) {
        const auto [depth, at] = *open.begin();
        open.erase(open.begin());
        if (depth > out[at].joined)
            continue;
        for (const auto& [to, edge] : next[at])
            if (const double d = std::max(depth, edge); d < out[to].joined) {
                out[to].joined = d;
                open.emplace(d, to);
            }
    }
    for (Behind& b : out)
        if (b.joined > 1e29) // the surface of a void inside
            b.joined = b.lo;
    return out;
}

// The depths between which every side of the body runs along the way of the pull.
std::vector<std::array<double, 2>> straight_depths(const std::vector<Behind>& faces)
{
    std::vector<double> stops{ 0. };
    for (const Behind& b : faces)
        for (double d : { b.lo, b.hi })
            if (d > 0. && b.joined < d + 1e-3)
                stops.push_back(d);
    std::sort(stops.begin(), stops.end());
    std::vector<std::array<double, 2>> out;
    for (size_t i = 1; i < stops.size(); ++i) {
        const double lo = stops[i - 1], hi = stops[i], middle = 0.5 * (lo + hi);
        if (hi - lo < UNEVEN)
            continue;
        bool any = false, all = true;
        for (const Behind& b : faces)
            if (b.lo < middle && b.hi > middle && b.joined < middle) {
                any = true;
                all &= b.along;
            }
        if (any && all)
            out.push_back({ lo, hi });
    }
    return out;
}

// Where to cut a body whose face is pulled, as an index into `cuts`, or -1 for at the face itself. A thin
// wall in front of something hollow is moved whole; anything else grows or shrinks right behind the face.
// To make the body shorter, the place needs `room_needed`.
int usual_cut(const std::vector<std::array<double, 2>>& cuts, const std::vector<Behind>& faces, double area, double room_needed)
{
    if (cuts.empty())
        return -1;
    auto over = [](const Behind& a, const Behind& b) { // seen along the way
        const gp_Pnt p = box_center(a.box), lo = b.box.CornerMin(), hi = b.box.CornerMax();
        return p.X() > lo.X() - UNEVEN && p.X() < hi.X() + UNEVEN && p.Y() > lo.Y() - UNEVEN && p.Y() < hi.Y() + UNEVEN;
    };
    const Behind* picked = nullptr;
    for (const Behind& b : faces)
        if (b.joined < -1e29)
            picked = &b;
    double wall = 1e30, end = 0.;
    for (const Behind& b : faces)
        end = std::max(end, b.hi);
    for (const Behind& b : faces) {
        if (picked == nullptr || b.facing > -0.2 * area || b.hi - b.lo > UNEVEN || b.lo < UNEVEN || b.hi > end - UNEVEN || b.joined > b.hi + 1e-3 || !over(b, *picked))
            continue;
        double room = 1e30; // up to the other side of the hollow
        for (const Behind& o : faces)
            if (o.facing > 0. && o.hi - o.lo < UNEVEN && o.lo > b.hi && (over(b, o) || over(o, b)))
                room = std::min(room, o.lo - b.hi);
        if (b.hi < 0.4 * room)
            wall = std::min(wall, b.hi);
    }
    if (wall > 1e29)
        return cuts.front()[0] < UNEVEN ? -1 : 0;

    // The section of the body at a depth: what was seen of it so far.
    auto section = [&](const std::array<double, 2>& cut) {
        const double middle = 0.5 * (cut[0] + cut[1]);
        double       sum    = 0.;
        for (const Behind& b : faces)
            if (b.hi < middle && b.joined < middle)
                sum += b.facing;
        return sum;
    };
    int found = -1;
    for (int i = 0; i < int(cuts.size()); ++i) {
        if (cuts[i][0] < wall - UNEVEN || cuts[i][1] - cuts[i][0] < room_needed)
            continue;
        if (found >= 0 && section(cuts[i]) > 1.1 * section(cuts[found]))
            break;
        if (found < 0 || section(cuts[i]) < 0.9 * section(cuts[found]))
            found = i;
    }
    if (found < 0 && room_needed > 0.)
        return usual_cut(cuts, faces, area, 0.); // where it would be, to be told that it does not fit
    return found >= 0 || cuts.front()[0] < UNEVEN ? found : 0;
}

// Joining sides that are nearly in one plane may leave an outline that crosses itself by a hair.
Named mended(const Named& n)
{
    if (BRepCheck_Analyzer(n.shape).IsValid())
        return n;
    ShapeFix_Shape fix(n.shape);
    fix.Perform();
    Named out;
    out.shape = fix.Shape();
    for (Names::Iterator it(n.names); it.More(); it.Next())
        if (const TopoDS_Shape now = fix.Context()->Apply(it.Key()); !now.IsNull())
            for (TopExp_Explorer f(now, TopAbs_FACE); f.More(); f.Next())
                if (!out.names.IsBound(f.Current()))
                    out.names.Bind(f.Current(), it.Value());
    return out;
}

// How far apart the sides of two solids may be for them to be welded into one face.
constexpr double WELD = 1e-2;

// Faces on one surface become one face, and edges on one curve one edge, so that what was joined or welded
// leaves no seam to split a wall. Strips narrower than WELD between faces that nearly meet, as a seam of a
// mesh leaves them, go first. Each merged face keeps the name of one of the faces it was made of. A body
// that would not come out sound is kept as it was: this only tidies it.
Named unified(const Named& n)
{
    ShapeUpgrade_UnifySameDomain op(n.shape, true, true, true);
    op.SetLinearTolerance(WELD);
    op.SetAngularTolerance(0.25 * PI_ / 180.);
    op.AllowInternalEdges(false);
    try {
        op.Build();
    } catch (const std::exception&) {
        return n;
    }
    // The operation keeps its history apart, with another word for deleted.
    struct History
    {
        occ::handle<BRepTools_History> h;
        ShapeList Modified(const TopoDS_Shape& s) const { return h->Modified(s); }
        bool      IsDeleted(const TopoDS_Shape& s) const { return h->IsRemoved(s); }
    } history{ op.History() };
    Named out;
    out.shape = op.Shape();
    if (history.h.IsNull() || out.shape.IsNull())
        return n;
    carry_names(n.names, history, out.names);
    try {
        out = mended(out);
        check_solid(out, "invalid_result");
    } catch (const std::exception&) {
        return n;
    }
    const double before = volume_of(n.shape);
    if (std::abs(volume_of(out.shape) - before) > 1e-3 * std::abs(before) || its_num_open_edges(triangles_of(out)) > 0)
        return n;
    return out;
}

Named consolidated(const Named& n)
{
    Named stripped;
    try {
        ShapeFix_FixSmallFace fix;
        fix.Init(n.shape);
        fix.SetPrecision(WELD);
        fix.SetMaxTolerance(WELD);
        fix.Perform();
        stripped.shape = fix.FixShape();
        for (Names::Iterator it(n.names); it.More(); it.Next())
            if (const TopoDS_Shape now = fix.Context()->Apply(it.Key()); !now.IsNull())
                for (TopExp_Explorer f(now, TopAbs_FACE); f.More(); f.Next())
                    if (!stripped.names.IsBound(f.Current()))
                        stripped.names.Bind(f.Current(), it.Value());
        check_solid(stripped, "invalid_result");
    } catch (const std::exception&) {
        return unified(n);
    }
    const double before = volume_of(n.shape);
    if (std::abs(volume_of(stripped.shape) - before) > 1e-3 * std::abs(before))
        return unified(n);
    Named out = unified(stripped);
    return out.shape.IsSame(stripped.shape) ? unified(n) : out;
}

// Joins solids into one with no seam: sides closer than WELD are taken as one, then merged.
Named welded(const std::string& mode, const Named& target, const std::vector<Named>& tools)
{
    try {
        Named out = boolean(mode, target, tools, WELD);
        check_solid(out, "invalid_result");
        return consolidated(out);
    } catch (const ParametricError&) {
        return consolidated(boolean(mode, target, tools));
    }
}

// The picked face and the flat faces joined to it on its plane, as a seam leaves them: the face up to its
// edges. A face on the same plane that is not joined to it, the top of a separate wall, is left alone.
std::vector<TopoDS_Face> coplanar_region(const TopoDS_Shape& solid, const TopoDS_Face& picked, const gp_Ax3& frame)
{
    NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapesAndUniqueAncestors(solid, TopAbs_EDGE, TopAbs_FACE, edges);
    gp_Trsf local; // the plane on z = 0
    local.SetTransformation(frame);
    const TopLoc_Location there(local);
    // On the plane, or a strip across it too low to be a wall, which a seam leaves between two faces.
    auto on_plane = [&](const TopoDS_Face& face, bool& strip) {
        const Bnd_Box box = bounds(face.Moved(there));
        strip             = box.CornerMax().Z() - box.CornerMin().Z() < WELD && box.CornerMax().Z() < WELD && box.CornerMin().Z() > -WELD;
        const std::optional<gp_Ax3> other = face_frame(face);
        return strip && other && other->Direction().Dot(frame.Direction()) > std::cos(0.5 * PI_ / 180.);
    };
    std::vector<TopoDS_Face> seen{ picked }, out{ picked };
    for (size_t at = 0; at < seen.size(); ++at)
        for (TopExp_Explorer e(seen[at], TopAbs_EDGE); e.More(); e.Next()) {
            const ShapeList* faces = edges.Seek(e.Current());
            if (faces == nullptr)
                continue;
            for (ShapeList::Iterator it(*faces); it.More(); it.Next()) {
                const TopoDS_Face face = TopoDS::Face(it.Value());
                bool              strip = false;
                if (std::any_of(seen.begin(), seen.end(), [&face](const TopoDS_Face& f) { return f.IsSame(face); }))
                    continue;
                if (on_plane(face, strip))
                    out.push_back(face);
                if (strip)
                    seen.push_back(face);
            }
        }
    return out;
}

// Moves a flat face. The body is cut behind it where its sides are straight, and what was cut off is moved
// and joined again by its own section, so holes, walls and roundings on both sides keep their shape.
void pull(State& state, const json& f, const std::string& id)
{
    Body&                       body = state.solid_body(str(f, "target"));
    const Named&                solid = body.solid;
    const std::vector<SubShape> faces = faces_of(solid);
    const std::string           ref   = str(f, "face");
    const TopoDS_Face           picked = TopoDS::Face(pick(faces, ref.empty() ? std::vector<std::string>{} : std::vector<std::string>{ ref }).front());
    const std::optional<gp_Ax3> frame = face_frame(picked);
    if (!frame)
        throw ParametricError("face_not_flat");
    const gp_Dir way    = frame->Direction();
    gp_Pnt       origin = frame->Location();
    std::string  name;
    for (const SubShape& s : faces)
        if (s.shape.IsSame(picked)) {
            origin = s.center;
            name   = s.base;
        }

    const double distance = num(f, "d"), length = std::abs(distance);
    Pulled&      pulled = state.pulled[id] = { origin, way, 0. }; // it stays there when this fails
    std::vector<Behind> behind;
    for (TopExp_Explorer s(solid.shape, TopAbs_SOLID); s.More() && behind.empty(); s.Next())
        behind = faces_behind(s.Current(), picked, origin, way);
    pulled.straight = straight_depths(behind);

    // Where to cut: -1 is at the face itself.
    const auto&       cuts  = pulled.straight;
    const std::string moves = str(f, "moves");
    int               cut   = -1;
    if (moves == "depth") {
        const double depth = num(f, "depth");
        const auto   off   = [depth](const std::array<double, 2>& c) { return std::max({ 0., c[0] - depth, depth - c[1] }); };
        for (int i = 0; i < int(cuts.size()); ++i)
            if (cut < 0 || off(cuts[i]) < off(cuts[cut]))
                cut = i;
    } else if (moves != "face") {
        GProp_GProps props;
        BRepGProp::SurfaceProperties(picked, props);
        cut = usual_cut(cuts, behind, props.Mass(), distance < 0. ? length + 0.02 : 0.);
    }
    if (cut >= 0 && cuts[cut][0] < UNEVEN)
        cut = -1;
    pulled.depth = cut < 0 ? 0. : cuts[cut][0];
    if (length < 1e-6)
        return;

    const gp_Vec by = gp_Vec(way) * distance;
    Named        result;
    if (cut < 0) {
        // The whole face, also where a seam divides it.
        std::vector<Named> blocks;
        for (const TopoDS_Face& face : coplanar_region(solid.shape, picked, *frame)) {
            BRepPrimAPI_MakePrism op(face, by);
            Named                 block;
            block.shape = op.Shape();
            const std::string* own = solid.names.Seek(face);
            block.names.Bind(op.LastShape(), own != nullptr ? *own : name); // it is the same face to those that use it
            name_rest(block, id + ".side");
            orient_outwards(block.shape);
            blocks.push_back(std::move(block));
        }
        result = mended(boolean(distance > 0. ? "add" : "cut", solid, blocks));
    } else {
        const auto [lo, hi] = cuts[cut];
        if (distance < 0. && length > hi - lo - 0.02)
            throw ParametricError("pull_room");
        const double size = 2. * reach(solid.shape, origin);
        // The body cut at a depth: the piece with the face, the rest behind, and other pieces in front.
        struct Halves { Named outer, inner; std::vector<Named> others; };
        auto halves = [&](double depth) {
            const gp_Ax2 corner(origin.Translated(gp_Vec(way) * -depth), way);
            Named        half;
            half.shape = BRepPrimAPI_MakeBox(gp_Ax2(corner.Location().Translated((gp_Vec(corner.XDirection()) + gp_Vec(corner.YDirection())) * (-0.5 * size)), way, corner.XDirection()),
                                             size, size, size).Shape();
            name_rest(half, id + ".cut");
            const Named part = boolean("intersect", solid, { half });
            auto        is_outer = [&](const TopoDS_Shape& piece) {
                for (TopExp_Explorer i(piece, TopAbs_FACE); i.More(); i.Next()) {
                    const std::string* own = part.names.Seek(i.Current());
                    if (own == nullptr || *own != name)
                        continue;
                    GProp_GProps props;
                    BRepGProp::SurfaceProperties(i.Current(), props);
                    if (props.CentreOfMass().Distance(origin) < UNEVEN)
                        return true;
                }
                return false;
            };
            Halves out;
            for (TopExp_Explorer s(part.shape, TopAbs_SOLID); s.More(); s.Next()) {
                if (out.outer.shape.IsNull() && is_outer(s.Current()))
                    out.outer = { s.Current(), part.names };
                else
                    out.others.push_back({ s.Current(), part.names });
            }
            if (out.outer.shape.IsNull())
                throw ParametricError("pull_failed");
            out.inner = boolean("cut", solid, { half });
            return out;
        };
        const double from  = 0.5 * (lo + hi - (distance < 0. ? length : 0.));
        const Halves front = halves(from);
        const Named& outer = front.outer;
        gp_Trsf      shift;
        shift.SetTranslation(by);
        std::vector<Named> pieces;
        if (distance > 0.) {
            TopoDS_Compound section;
            BRep_Builder    builder;
            builder.MakeCompound(section);
            for (TopExp_Explorer i(outer.shape, TopAbs_FACE); i.More(); i.Next())
                if (const std::string* own = outer.names.Seek(i.Current()); own != nullptr && *own == id + ".cut")
                    builder.Add(section, i.Current());
            for (TopExp_Explorer i(section, TopAbs_FACE); i.More(); i.Next()) {
                Named filling;
                filling.shape = BRepPrimAPI_MakePrism(i.Current(), by).Shape();
                name_rest(filling, id + ".side");
                orient_outwards(filling.shape);
                pieces.push_back(std::move(filling));
            }
        }
        pieces.push_back(transformed(outer, shift));
        const Halves        shorter = distance > 0. ? Halves() : halves(from + length);
        const Halves&       kept    = distance > 0. ? front : shorter;
        pieces.insert(pieces.end(), kept.others.begin(), kept.others.end());
        // Sides that are not quite straight miss each other by a little.
        for (double fuzzy : { 1e-5, 5e-3, 3e-2 }) {
            try {
                result = mended(boolean("add", kept.inner, pieces, fuzzy));
                check_solid(result, "pull_failed");
                if (its_num_open_edges(triangles_of(result)) == 0)
                    break;
            } catch (const ParametricError&) {
                if (fuzzy > 1e-2)
                    throw;
            }
        }

        // What was cut from or joined to the part that moved is now somewhere else.
        const Extents moved = extents(outer.shape);
        for (auto& [feature, where] : state.places) {
            if (where.body != body.id || feature == body.id)
                continue;
            const gp_Pnt middle = box_center(bounds(where.shape));
            bool         inside = gp_Vec(origin, middle).Dot(gp_Vec(way)) > -from;
            for (int i = 0; i < 3; ++i)
                inside &= middle.Coord(i + 1) > moved.min[i] - 1e-3 && middle.Coord(i + 1) < moved.max[i] + 1e-3;
            if (inside)
                where.shape = where.shape.Moved(TopLoc_Location(shift));
        }
    }
    check_solid(result, "pull_failed");
    if (its_num_open_edges(triangles_of(result)) > 0)
        throw ParametricError("pull_failed");
    body.solid      = std::move(result);
    pulled.at       = origin.Translated(by);
    pulled.distance = distance;
}

void combine(State& state, const json& f)
{
    const std::string              target = str(f, "target");
    const std::vector<std::string> tools  = strings(f, "tools");
    std::vector<Named>             solids;
    for (const std::string& t : tools)
        if (t != target)
            solids.push_back(state.solid_body(t).solid);
    if (solids.empty())
        throw ParametricError("nothing_selected");
    Body& body   = state.solid_body(target);
    const std::string op     = str(f, "op", "add");
    Named             result = op == "add" && flag(f, "unify") ? welded(op, body.solid, solids) : boolean(op, body.solid, solids);
    check_solid(result, "invalid_result");
    body.solid = std::move(result);
    if (!flag(f, "keep"))
        for (auto& [feature, where] : state.places)
            if (std::find(tools.begin(), tools.end(), where.body) != tools.end())
                where.body = target;
    if (!flag(f, "keep"))
        state.bodies.erase(std::remove_if(state.bodies.begin(), state.bodies.end(), [&](const Body& b) {
            return b.id != target && std::find(tools.begin(), tools.end(), b.id) != tools.end();
        }), state.bodies.end());
}

void sketch(State& state, const json& f, const std::string& id)
{
    Sketch            s;
    const json        none  = json::object();
    const json&       plane = f.contains("plane") ? f["plane"] : none;
    const std::string face  = str(plane, "face");
    if (face.empty())
        s.frame = base_plane(str(plane, "base", "XY"), num(f, "offset"));
    else {
        const std::vector<TopoDS_Shape> faces = pick(faces_of(state.solid_body(str(plane, "body")).solid), { face });
        const std::optional<gp_Ax3>     frame = face_frame(TopoDS::Face(faces.front()));
        if (!frame)
            throw ParametricError("face_not_flat");
        s.frame = *frame;
        s.frame.Translate(gp_Vec(frame->Direction()) * num(f, "offset"));
    }
    for (const json& e : array_of(f, "entities"))
        add_contours(s.frame, e, s.contours);
    state.sketches[id] = std::move(s);
}

void apply(State& state, const json& f)
{
    const std::string type = str(f, "type"), id = str(f, "id");
    if (type == "sketch")
        return sketch(state, f, id);
    if (type == "extrude") {
        std::optional<gp_Dir> through;
        if (flag(f, "through") && str(f, "op", "new") != "new")
            through = state.sketch(str(f, "sketch")).frame.Direction();
        return place(state, f, id, extrude(f, state, id), through);
    }
    if (type == "revolve")
        return place(state, f, id, revolve(f, state, id));
    if (type == "loft")
        return place(state, f, id, loft(f, state, id));
    if (type == "sweep")
        return place(state, f, id, sweep(f, state, id));
    if (type == "hole") {
        json cut  = f;
        cut["op"] = "cut";
        const Hole drilled = hole(f, state, id);
        return place(state, cut, id, drilled.tool, flag(f, "through", true) ? std::optional<gp_Dir>(drilled.way) : std::nullopt, &drilled);
    }
    if (type == "lpattern" || type == "cpattern" || type == "mirror")
        return repeat(state, type, f, id);
    if (type == "move")
        return move(state, f, id);
    if (type == "combine")
        return combine(state, f);
    if (type == "pull")
        return pull(state, f, id);
    if (type == "consolidate") {
        Body& b = state.solid_body(str(f, "target"));
        b.solid = consolidated(b.solid);
        return;
    }
    if (type == "tap") {
        Body& b = state.solid_body(str(f, "target"));
        b.solid = tap(f, b.solid, id, state.threads[id]);
        return;
    }
    if (type == "fillet" || type == "chamfer" || type == "shell") {
        Body& b = state.solid_body(str(f, "target"));
        b.solid = type == "shell" ? shell(f, b.solid, id) : round_edges(f, b.solid, id, type == "chamfer");
        return;
    }
    if (type == "twist" || type == "bend" || type == "taper") {
        Modifier m;
        m.id        = id;
        m.type      = type;
        m.amount    = num(f, type == "taper" ? "scale" : "angle");
        m.direction = num(f, "dir");
        if (type == "taper" ? m.amount < 1. || m.amount > 1000. : std::abs(m.amount) > (type == "bend" ? 360. : 3600.))
            throw ParametricError("out_of_range", type == "taper" ? "scale" : "angle");
        state.body(str(f, "target")).modifiers.push_back(m);
        return;
    }
    const bool open = f.contains("open");
    json       closed;
    if (open) {
        closed = f;
        closed.erase("open");
    }
    if (std::optional<Named> solid = primitive(type, open && str(f, "op", "new") == "new" ? closed : f, id, state))
        return place(state, f, id, std::move(*solid), {}, nullptr, open ? primitive(type, closed, id, state)->shape : TopoDS_Shape());
    throw ParametricError("unknown_type", type);
}

// ---- Meshes ----------------------------------------------------------------------------------

struct Mesh
{
    std::vector<Vec3d>              vertices; // shared between faces, so the surface is closed
    std::vector<std::array<int, 3>> triangles;
    std::vector<int>                face;     // of each triangle, an index into faces_of()
    std::vector<std::vector<Vec3d>> edges;    // in the order of edges_of()
};

Vec3d to_vec(const gp_Pnt& p) { return { p.X(), p.Y(), p.Z() }; }

Mesh tessellate(const Named& solid, const std::vector<SubShape>& faces, const std::vector<SubShape>& edges, bool fine)
{
    const double size = diagonal(bounds(solid.shape));
    BRepMesh_IncrementalMesh(solid.shape, fine ? std::clamp(size * 2e-4, 0.002, 0.02) : std::clamp(size * 1e-3, 0.005, 0.2),
                             false, fine ? 0.1 : 0.25, true);
    Mesh mesh;
    // Faces share the points of the edge between them, up to rounding.
    struct Hash { size_t operator()(const std::array<int64_t, 3>& k) const { return size_t(k[0] * 73856093) ^ size_t(k[1] * 19349663) ^ size_t(k[2] * 83492791); } };
    std::unordered_map<std::array<int64_t, 3>, int, Hash> index;
    auto vertex = [&](const gp_Pnt& p) {
        // The offset keeps round coordinates away from the borders of the cells.
        const std::array<int64_t, 3> key{ std::llround(p.X() * 1e5 + 0.237), std::llround(p.Y() * 1e5 + 0.237), std::llround(p.Z() * 1e5 + 0.237) };
        const auto [it, added] = index.emplace(key, int(mesh.vertices.size()));
        if (added)
            mesh.vertices.push_back(to_vec(p));
        return it->second;
    };
    for (size_t f = 0; f < faces.size(); ++f) {
        TopLoc_Location                       location;
        const occ::handle<Poly_Triangulation> part = BRep_Tool::Triangulation(TopoDS::Face(faces[f].shape), location);
        if (part.IsNull())
            continue;
        std::vector<int> map(part->NbNodes());
        for (int i = 1; i <= part->NbNodes(); ++i)
            map[i - 1] = vertex(part->Node(i).Transformed(location.Transformation()));
        for (int i = 1; i <= part->NbTriangles(); ++i) {
            int a, b, c;
            part->Triangle(i).Get(a, b, c);
            if (faces[f].shape.Orientation() == TopAbs_REVERSED)
                std::swap(b, c);
            const std::array<int, 3> t{ map[a - 1], map[b - 1], map[c - 1] };
            if (t[0] != t[1] && t[1] != t[2] && t[2] != t[0]) {
                mesh.triangles.push_back(t);
                mesh.face.push_back(int(f));
            }
        }
    }
    for (const SubShape& e : edges) {
        std::vector<Vec3d>                          line;
        occ::handle<Poly_PolygonOnTriangulation>    polygon;
        occ::handle<Poly_Triangulation>             part;
        TopLoc_Location                             location;
        BRep_Tool::PolygonOnTriangulation(TopoDS::Edge(e.shape), polygon, part, location);
        if (!polygon.IsNull() && !part.IsNull())
            for (int i = 1; i <= polygon->NbNodes(); ++i)
                line.push_back(to_vec(part->Node(polygon->Node(i)).Transformed(location.Transformation())));
        mesh.edges.push_back(std::move(line));
    }
    return mesh;
}

indexed_triangle_set to_triangles(const Mesh& mesh)
{
    indexed_triangle_set its;
    for (const Vec3d& v : mesh.vertices)
        its.vertices.emplace_back(v.cast<float>());
    for (const std::array<int, 3>& t : mesh.triangles)
        its.indices.emplace_back(t[0], t[1], t[2]);
    return its;
}

indexed_triangle_set triangles_of(const Named& solid)
{
    std::vector<SubShape> faces;
    for (TopExp_Explorer it(solid.shape, TopAbs_FACE); it.More(); it.Next()) {
        faces.emplace_back();
        faces.back().shape = it.Current();
    }
    return to_triangles(tessellate(solid, faces, {}, false));
}

// Splits every edge longer than `length`. Both triangles of an edge split it alike, so the surface
// stays closed.
void subdivide(Mesh& mesh, double length)
{
    constexpr size_t LIMIT = 600000;
    for (int pass = 0; pass < 12 && mesh.triangles.size() < LIMIT; ++pass) {
        std::unordered_map<uint64_t, int> middles;
        auto middle = [&](int a, int b) {
            if ((mesh.vertices[a] - mesh.vertices[b]).norm() <= length)
                return -1;
            const uint64_t key = (uint64_t(std::min(a, b)) << 32) | uint32_t(std::max(a, b));
            const auto [it, added] = middles.emplace(key, int(mesh.vertices.size()));
            if (added)
                mesh.vertices.push_back(0.5 * (mesh.vertices[a] + mesh.vertices[b]));
            return it->second;
        };
        std::vector<std::array<int, 3>> triangles;
        std::vector<int>                face;
        for (size_t i = 0; i < mesh.triangles.size(); ++i) {
            std::array<int, 3> t = mesh.triangles[i];
            std::array<int, 3> m{ middle(t[0], t[1]), middle(t[1], t[2]), middle(t[2], t[0]) };
            auto add = [&](int a, int b, int c) {
                triangles.push_back({ a, b, c });
                face.push_back(mesh.face[i]);
            };
            const int splits = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
            if (splits == 0)
                add(t[0], t[1], t[2]);
            else if (splits == 3) {
                add(t[0], m[0], m[2]);
                add(m[0], t[1], m[1]);
                add(m[2], m[1], t[2]);
                add(m[0], m[1], m[2]);
            } else {
                // Turned so that the first side is split and, of two, the second one as well.
                while (m[0] < 0 || (splits == 2 && m[1] < 0)) {
                    std::rotate(t.begin(), t.begin() + 1, t.end());
                    std::rotate(m.begin(), m.begin() + 1, m.end());
                }
                if (splits == 1) {
                    add(t[0], m[0], t[2]);
                    add(m[0], t[1], t[2]);
                } else {
                    add(m[0], t[1], m[1]);
                    add(t[0], m[0], m[1]);
                    add(t[0], m[1], t[2]);
                }
            }
        }
        mesh.triangles = std::move(triangles);
        mesh.face      = std::move(face);
        if (middles.empty())
            break;
    }
    for (std::vector<Vec3d>& line : mesh.edges) {
        std::vector<Vec3d> split;
        for (size_t i = 0; i < line.size(); ++i) {
            if (i > 0) {
                const int n = std::min(1000, int(std::ceil((line[i] - line[i - 1]).norm() / length)));
                for (int k = 1; k < n; ++k)
                    split.push_back(line[i - 1] + (line[i] - line[i - 1]) * (double(k) / n));
            }
            split.push_back(line[i]);
        }
        line = std::move(split);
    }
}

void apply_modifier(Mesh& mesh, const Modifier& m, bool fine)
{
    auto each = [&mesh](const std::function<Vec3d(const Vec3d&)>& change) {
        for (Vec3d& v : mesh.vertices)
            v = change(v);
        for (std::vector<Vec3d>& line : mesh.edges)
            for (Vec3d& v : line)
                v = change(v);
    };
    if (m.type == "move") {
        each([&m](const Vec3d& v) { return to_vec(gp_Pnt(v.x(), v.y(), v.z()).Transformed(m.move)); });
        return;
    }
    Vec3d lo = Vec3d::Constant(1e30), hi = -lo;
    for (const Vec3d& v : mesh.vertices) {
        lo = lo.cwiseMin(v);
        hi = hi.cwiseMax(v);
    }
    const double height = hi.z() - lo.z();
    const Vec3d  c(0.5 * (lo.x() + hi.x()), 0.5 * (lo.y() + hi.y()), lo.z());
    if (mesh.vertices.empty() || height < 1e-3)
        throw ParametricError("empty_result");
    if (m.type != "taper") {
        // Short enough for a chord to stay within the tolerance, both where it turns at the rim and
        // where a flat side warps between its ends.
        const double tolerance = fine ? 0.01 : 0.05, size = (hi - lo).norm(), turn = std::max(1e-3, std::abs(m.amount) * PI_ / 180.);
        const double rim = height / turn * std::sqrt(8. * tolerance / (0.5 * size)), warp = std::sqrt(8. * tolerance * height / turn);
        subdivide(mesh, std::clamp(std::min(rim, warp), size / 400., size / 8.));
    }

    const double angle = m.amount * PI_ / 180.;
    if (m.type == "taper")
        each([&](const Vec3d& v) {
            const double s = 1. + (m.amount / 100. - 1.) * (v.z() - lo.z()) / height;
            return Vec3d(c.x() + (v.x() - c.x()) * s, c.y() + (v.y() - c.y()) * s, v.z());
        });
    else if (m.type == "twist")
        each([&](const Vec3d& v) {
            const double a = angle * (v.z() - lo.z()) / height, x = v.x() - c.x(), y = v.y() - c.y();
            return Vec3d(c.x() + x * std::cos(a) - y * std::sin(a), c.y() + x * std::sin(a) + y * std::cos(a), v.z());
        });
    else if (std::abs(angle) > 1e-6) {
        // The centre line becomes an arc of its own length, leaning towards `direction`.
        const double d = m.direction * PI_ / 180. + (angle < 0. ? PI_ : 0.);
        const Vec3d  to(std::cos(d), std::sin(d), 0.), side(-to.y(), to.x(), 0.);
        const double radius = height / std::abs(angle);
        for (const Vec3d& v : mesh.vertices)
            if ((v - c).dot(to) >= radius)
                throw ParametricError("bend_too_tight");
        each([&](const Vec3d& v) {
            const Vec3d  r = v - c;
            const double a = std::abs(angle) * r.z() / height, arm = radius - r.dot(to);
            return Vec3d(c + to * (radius - arm * std::cos(a)) + side * r.dot(side) + Vec3d(0., 0., arm * std::sin(a)));
        });
    }
}

using Report = std::function<void(const std::string& id, const ParametricError&)>;

// One that cannot be applied is reported and skipped.
void apply_modifiers(Mesh& mesh, const Body& body, bool fine, const Report& report)
{
    for (const Modifier& m : body.modifiers) {
        try {
            apply_modifier(mesh, m, fine);
        } catch (const ParametricError& e) {
            report(m.id, e);
        }
    }
}

Extents extents(const Body& body)
{
    if (body.modifiers.empty())
        return extents(body.solid.shape);
    Mesh mesh = tessellate(body.solid, faces_of(body.solid), {}, false);
    apply_modifiers(mesh, body, false, [](const std::string&, const ParametricError&) {});
    if (mesh.vertices.empty())
        throw ParametricError("empty_result");
    Extents e{ mesh.vertices.front(), mesh.vertices.front() };
    for (const Vec3d& v : mesh.vertices) {
        e.min = e.min.cwiseMin(v);
        e.max = e.max.cwiseMax(v);
    }
    return e;
}

double volume_of(const Mesh& mesh)
{
    double v = 0.;
    for (const std::array<int, 3>& t : mesh.triangles)
        v += mesh.vertices[t[0]].dot(mesh.vertices[t[1]].cross(mesh.vertices[t[2]])) / 6.;
    return v;
}

// ---- The page's view of a body ---------------------------------------------------------------

json vec(const gp_XYZ& v) { return { v.X(), v.Y(), v.Z() }; }
json frame_json(const gp_Ax3& f)
{
    return { { "o", vec(f.Location().XYZ()) }, { "x", vec(f.XDirection().XYZ()) }, { "y", vec(f.YDirection().XYZ()) }, { "n", vec(f.Direction().XYZ()) } };
}

void append(std::vector<float>& out, const Vec3d& v)
{
    out.insert(out.end(), { float(v.x()), float(v.y()), float(v.z()) });
}

json display(const Body& body, const Report& report)
{
    const std::vector<SubShape> faces = faces_of(body.solid), edges = edges_of(body.solid);
    Mesh mesh = tessellate(body.solid, faces, edges, false);
    apply_modifiers(mesh, body, false, report);

    // Smooth within a face, sharp between faces: a vertex is repeated for every face it is on.
    std::unordered_map<uint64_t, uint32_t> corners;
    std::vector<uint32_t>                  indices;
    std::vector<Vec3d>                     normals;
    std::vector<int>                       source;
    for (size_t i = 0; i < mesh.triangles.size(); ++i) {
        const std::array<int, 3>& t = mesh.triangles[i];
        const Vec3d n = (mesh.vertices[t[1]] - mesh.vertices[t[0]]).cross(mesh.vertices[t[2]] - mesh.vertices[t[0]]);
        for (int v : t) {
            const auto [it, added] = corners.emplace((uint64_t(mesh.face[i]) << 32) | uint32_t(v), uint32_t(source.size()));
            if (added) {
                source.push_back(v);
                normals.push_back(Vec3d::Zero());
            }
            normals[it->second] += n;
            indices.push_back(it->second);
        }
    }
    std::vector<float> positions, directions;
    Vec3d              lo = Vec3d::Constant(1e30), hi = -lo;
    for (size_t i = 0; i < source.size(); ++i) {
        const Vec3d& v = mesh.vertices[source[i]];
        append(positions, v);
        append(directions, normals[i].normalized());
        lo = lo.cwiseMin(v);
        hi = hi.cwiseMax(v);
    }

    json out = {
        { "id", body.id }, { "modified", !body.modifiers.empty() }, { "volume", volume_of(mesh) },
        { "min", { lo.x(), lo.y(), lo.z() } }, { "max", { hi.x(), hi.y(), hi.z() } },
        { "pos", base64(positions) }, { "nrm", base64(directions) }, { "idx", base64(indices) }, { "face", base64(mesh.face) },
        { "faces", json::array() }, { "edges", json::array() }
    };
    for (const SubShape& f : faces) {
        json j = { { "ref", f.ref }, { "center", vec(f.center.XYZ()) } };
        const BRepAdaptor_Surface surface(TopoDS::Face(f.shape));
        if (surface.GetType() == GeomAbs_Cylinder)
            j["radius"] = surface.Cylinder().Radius();
        if (body.modifiers.empty())
            if (const std::optional<gp_Ax3> frame = face_frame(TopoDS::Face(f.shape)))
                j["frame"] = frame_json(*frame);
        out["faces"].push_back(std::move(j));
    }
    for (size_t i = 0; i < edges.size(); ++i) {
        std::vector<float> line;
        for (const Vec3d& v : mesh.edges[i])
            append(line, v);
        const BRepAdaptor_Curve curve(TopoDS::Edge(edges[i].shape));
        out["edges"].push_back({ { "ref", edges[i].ref }, { "smooth", edges[i].smooth }, { "length", GCPnts_AbscissaPoint::Length(curve) }, { "pts", base64(line) } });
    }
    return out;
}

json display(const Sketch& sketch)
{
    json curves = json::array();
    for (const Contour& c : sketch.contours) {
        std::vector<float> line;
        const size_t       n = c.points.size() + (c.closed ? 1 : 0);
        for (size_t i = 0; i < n; ++i) {
            const Vec2d& p = c.points[i % c.points.size()];
            const gp_XYZ v = sketch.frame.Location().XYZ() + sketch.frame.XDirection().XYZ() * p.x() + sketch.frame.YDirection().XYZ() * p.y();
            append(line, { v.X(), v.Y(), v.Z() });
        }
        curves.push_back(base64(line));
    }
    return { { "frame", frame_json(sketch.frame) }, { "curves", std::move(curves) } };
}

} // namespace

// ---- ParametricModel -------------------------------------------------------------------------

struct ParametricModel::Impl
{
    struct Step
    {
        std::string                    key; // the resolved feature
        State                          state;
        std::optional<ParametricError> error;
    };
    // The state after each feature of the last document. An edit rebuilds from the first feature it
    // changes.
    std::vector<Step> steps;

    const State& replay(const std::vector<json>& features)
    {
        static const State empty;
        size_t             kept = 0;
        for (const json& f : features) {
            json keyed = f;
            keyed.erase("name");
            std::string key = keyed.dump(-1, ' ', false, json::error_handler_t::replace);
            if (kept < steps.size() && steps[kept].key == key) {
                ++kept;
                continue;
            }
            steps.resize(kept);
            Step step{ std::move(key), kept > 0 ? steps.back().state : State(), std::nullopt };
            State next = step.state;
            try {
                if (const auto it = f.find("unresolved"); it != f.end())
                    throw ParametricError(str(*it, "err"), str(*it, "detail"));
                apply(next, f);
                step.state = std::move(next);
            } catch (const ParametricError& e) {
                step.error = e;
            } catch (const std::exception& e) {
                step.error = ParametricError("kernel", e.what());
            }
            // The face can still be moved to where it fits.
            if (step.error)
                step.state.pulled = std::move(next.pulled);
            steps.push_back(std::move(step));
            ++kept;
        }
        steps.resize(kept);
        return steps.empty() ? empty : steps.back().state;
    }
};

ParametricModel::ParametricModel() : m_impl(std::make_unique<Impl>()) {}
ParametricModel::~ParametricModel() = default;

json ParametricModel::mesh_data(const indexed_triangle_set& its)
{
    std::vector<float>    points;
    std::vector<uint32_t> corners;
    for (const Vec3f& v : its.vertices)
        points.insert(points.end(), { v.x(), v.y(), v.z() });
    for (const Vec3i32& t : its.indices)
        corners.insert(corners.end(), { uint32_t(t[0]), uint32_t(t[1]), uint32_t(t[2]) });
    return { { "v", base64(points) }, { "t", base64(corners) } };
}

indexed_triangle_set ParametricModel::feature_mesh(const json& feature)
{
    try {
        indexed_triangle_set its = stored_mesh(feature);
        const gp_Trsf        t   = placement(feature);
        for (Vec3f& v : its.vertices)
            v = to_vec(gp_Pnt(v.x(), v.y(), v.z()).Transformed(t)).cast<float>();
        return its;
    } catch (const ParametricError&) {
        return {};
    }
}

json ParametricModel::resolve(const json& document) { return resolve_document(document).report; }

json ParametricModel::build(const json& document)
{
    const Resolved resolved = resolve_document(document);
    const State&   state    = m_impl->replay(resolved.features);

    json out = { { "bodies", json::array() }, { "sketches", json::object() }, { "errors", json::object() }, { "placed", json::object() }, { "pulled", json::object() }, { "threads", state.threads } };
    const Report report = [&out](const std::string& id, const ParametricError& e) { out["errors"][id] = { { "err", e.code }, { "detail", e.detail } }; };
    for (size_t i = 0; i < resolved.features.size(); ++i)
        if (const std::optional<ParametricError>& e = m_impl->steps[i].error)
            report(str(resolved.features[i], "id"), *e);
    for (const Body& b : state.bodies) {
        try {
            out["bodies"].push_back(display(b, report));
        } catch (const std::exception& e) {
            report(b.id, ParametricError("kernel", e.what()));
        }
    }
    for (const auto& [id, sketch] : state.sketches)
        out["sketches"][id] = display(sketch);
    const auto point = [](const Vec3d& v) { return json{ v.x(), v.y(), v.z() }; };
    for (const auto& [id, p] : state.placed)
        out["placed"][id] = { { "min", point(p.min) }, { "max", point(p.max) }, { "at", point(p.at) }, { "axes", p.axes } };
    for (const auto& [id, p] : state.pulled)
        out["pulled"][id] = { { "at", vec(p.at.XYZ()) }, { "way", vec(p.way.XYZ()) }, { "distance", p.distance }, { "depth", p.depth }, { "straight", p.straight } };
    return out;
}

std::vector<ParametricModel::BodyMesh> ParametricModel::meshes(const json& document)
{
    const Resolved                     resolved = resolve_document(document);
    const State&                       state    = m_impl->replay(resolved.features);
    std::map<std::string, std::string> names;
    for (const json& f : resolved.features)
        names[str(f, "id")] = str(f, "name");

    std::vector<BodyMesh> out;
    for (const Body& b : state.bodies) {
        const std::vector<SubShape> faces = faces_of(b.solid);
        Mesh                        mesh  = tessellate(b.solid, faces, {}, true);
        apply_modifiers(mesh, b, true, [](const std::string&, const ParametricError&) {});
        const size_t dot = b.id.find('.'); // copies of a pattern: "f4.2"
        std::string  name = names[b.id.substr(0, dot)];
        if (dot != std::string::npos)
            name += " " + b.id.substr(dot + 1);
        out.push_back({ b.id, name, TriangleMesh(to_triangles(mesh)) });
    }
    return out;
}

bool ParametricModel::export_step(const json& document, const std::string& path)
{
    const State&    state = m_impl->replay(resolve_document(document).features);
    TopoDS_Compound compound;
    BRep_Builder    builder;
    builder.MakeCompound(compound);
    bool any = false;
    for (const Body& b : state.bodies)
        if (b.modifiers.empty()) {
            builder.Add(compound, b.solid.shape);
            any = true;
        }
    if (!any)
        return false;
    STEPControl_Writer writer;
    return writer.Transfer(compound, STEPControl_AsIs) == IFSelect_RetDone && writer.Write(path.c_str()) == IFSelect_RetDone;
}

} // namespace Slic3r

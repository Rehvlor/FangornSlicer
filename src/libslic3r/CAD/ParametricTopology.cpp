#include "ParametricTopology.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_BooleanOperation.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_Shape.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <tuple>
#include <utility>

namespace Slic3r::Parametric {

Bnd_Box bounds(const TopoDS_Shape& shape)
{
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    return box;
}

gp_Pnt box_center(const Bnd_Box& box)
{
    return gp_Pnt((box.CornerMin().XYZ() + box.CornerMax().XYZ()) * 0.5);
}

double diagonal(const Bnd_Box& box) { return box.IsVoid() ? 0. : box.CornerMin().Distance(box.CornerMax()); }

double volume_of(const TopoDS_Shape& shape)
{
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

void orient_outwards(TopoDS_Shape& shape)
{
    if (!shape.IsNull() && volume_of(shape) < 0.)
        shape.Reverse();
}

void check_solid(const Named& solid, const char* error)
{
    if (solid.shape.IsNull() || !TopExp_Explorer(solid.shape, TopAbs_SOLID).More())
        throw ParametricError("empty_result");
    if (!BRepCheck_Analyzer(solid.shape).IsValid())
        throw ParametricError(error);
    // Marks the edges between tangent faces, which are neither drawn nor rounded.
    BRepLib::EncodeRegularity(solid.shape);
}

std::string nested(std::string name)
{
    std::replace(name.begin(), name.end(), '|', '&');
    std::replace(name.begin(), name.end(), '#', '~');
    return name;
}

void name_rest(Named& n, const std::string& prefix, TopAbs_ShapeEnum type)
{
    for (TopExp_Explorer it(n.shape, type); it.More(); it.Next())
        if (!n.names.IsBound(it.Current()))
            n.names.Bind(it.Current(), prefix);
}

Named boolean(const std::string& mode, const Named& target, const std::vector<Named>& tools, double fuzzy)
{
    BRepAlgoAPI_Fuse              fuse;
    BRepAlgoAPI_Cut               cut;
    BRepAlgoAPI_Common            common;
    BRepAlgoAPI_BooleanOperation* op = &fuse;
    if (mode == "cut")
        op = &cut;
    else if (mode == "intersect")
        op = &common;

    ShapeList arguments, tool_list;
    arguments.Append(target.shape);
    for (const Named& t : tools)
        tool_list.Append(t.shape);
    op->SetArguments(arguments);
    op->SetTools(tool_list);
    op->SetRunParallel(true);
    op->SetNonDestructive(true);
    op->SetFuzzyValue(fuzzy);
    op->Build();
    if (op->HasErrors() || !op->IsDone())
        throw ParametricError("boolean_failed");
    op->SimplifyResult(true, true);

    Named out;
    out.shape = op->Shape();
    carry_names(target.names, *op, out.names);
    for (const Named& t : tools)
        carry_names(t.names, *op, out.names);
    return out;
}

Named transformed(const Named& n, const gp_Trsf& t, const std::string& prefix)
{
    auto renamed = [&prefix](const std::string& name) { return prefix.empty() ? name : prefix + "(" + nested(name) + ")"; };
    Named out;
    if (!t.IsNegative() && std::abs(t.ScaleFactor() - 1.) < 1e-12) {
        out.shape = n.shape.Moved(TopLoc_Location(t));
        // The same topology under another location, so the two walks run in step.
        for (TopAbs_ShapeEnum type : { TopAbs_FACE, TopAbs_EDGE })
            for (TopExp_Explorer a(n.shape, type), b(out.shape, type); a.More() && b.More(); a.Next(), b.Next())
                if (const std::string* name = n.names.Seek(a.Current()); name != nullptr && !out.names.IsBound(b.Current()))
                    out.names.Bind(b.Current(), renamed(*name));
        return out;
    }
    BRepBuilderAPI_Transform op(n.shape, t, true);
    out.shape = op.Shape();
    for (Names::Iterator it(n.names); it.More(); it.Next())
        out.names.Bind(op.ModifiedShape(it.Key()), renamed(it.Value()));
    return out;
}

// Numbers the pieces that share a name by position.
static void number_pieces(std::vector<SubShape>& subs)
{
    std::map<std::string, std::vector<size_t>> groups;
    for (size_t i = 0; i < subs.size(); ++i)
        groups[subs[i].base].push_back(i);
    auto key = [&subs](size_t i) {
        const gp_Pnt& p = subs[i].center;
        return std::make_tuple(std::llround(p.Z() * 1e3), std::llround(p.Y() * 1e3), std::llround(p.X() * 1e3));
    };
    for (auto& [base, members] : groups) {
        std::stable_sort(members.begin(), members.end(), [&key](size_t a, size_t b) { return key(a) < key(b); });
        for (size_t k = 0; k < members.size(); ++k)
            subs[members[k]].ref = members.size() > 1 ? base + "#" + std::to_string(k + 1) : base;
    }
}

std::vector<SubShape> faces_of(const Named& n)
{
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(n.shape, TopAbs_FACE, faces);
    std::vector<SubShape> out;
    for (int i = 1; i <= faces.Extent(); ++i) {
        const std::string* name = n.names.Seek(faces(i));
        GProp_GProps       props;
        BRepGProp::SurfaceProperties(faces(i), props);
        SubShape s;
        s.shape  = faces(i);
        s.base   = name != nullptr ? *name : "?";
        s.center = props.CentreOfMass();
        out.push_back(std::move(s));
    }
    number_pieces(out);
    return out;
}

std::vector<SubShape> edges_of(const Named& n)
{
    NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher> map;
    TopExp::MapShapesAndUniqueAncestors(n.shape, TopAbs_EDGE, TopAbs_FACE, map);
    auto name_of = [&n](const TopoDS_Shape& face) {
        const std::string* name = n.names.Seek(face);
        return name != nullptr ? *name : std::string("?");
    };
    std::vector<SubShape> out;
    for (int i = 1; i <= map.Extent(); ++i) {
        const TopoDS_Edge edge  = TopoDS::Edge(map.FindKey(i));
        const ShapeList&  faces = map(i);
        if (BRep_Tool::Degenerated(edge) || faces.Extent() != 2)
            continue;
        std::string a = name_of(faces.First()), b = name_of(faces.Last());
        if (b < a)
            std::swap(a, b);
        const BRepAdaptor_Curve curve(edge);
        SubShape s;
        s.shape  = edge;
        s.base   = a + "|" + b;
        s.center = curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter()));
        // The facets of a curved text outline or of a many-sided polygon count as one surface.
        s.smooth = BRepLib::ContinuityOfFaces(edge, TopoDS::Face(faces.First()), TopoDS::Face(faces.Last()), 0.26) >= GeomAbs_G1;
        out.push_back(std::move(s));
    }
    number_pieces(out);
    return out;
}

std::vector<TopoDS_Shape> pick(const std::vector<SubShape>& subs, const std::vector<std::string>& refs)
{
    if (refs.empty())
        throw ParametricError("nothing_selected");
    std::vector<TopoDS_Shape> out;
    for (const std::string& ref : refs) {
        const size_t before = out.size();
        for (const SubShape& s : subs)
            if (s.ref == ref || s.base == ref)
                out.push_back(s.shape);
        if (out.size() == before)
            throw ParametricError("ref_lost");
    }
    return out;
}

} // namespace Slic3r::Parametric

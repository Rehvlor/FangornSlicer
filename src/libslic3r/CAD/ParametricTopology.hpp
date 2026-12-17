#pragma once

// Solids whose faces carry names, for ParametricModel. A face is named after what made it
// ("f3.s.e1.l0": the side feature f3 swept from line l0 of sketch entity e1) and the name follows it
// through every later operation, so a reference to a face or an edge still finds it after an edit
// that renumbers the topology.

#include "ParametricExpr.hpp"

#include <Bnd_Box.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_List.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <string>
#include <vector>

namespace Slic3r::Parametric {

using ShapeList = NCollection_List<TopoDS_Shape>;
// Of faces for a solid, of edges for a sketch region.
using Names = NCollection_DataMap<TopoDS_Shape, std::string, TopTools_ShapeMapHasher>;

struct Named
{
    TopoDS_Shape shape;
    Names        names;
};

struct SubShape
{
    TopoDS_Shape shape;
    std::string  base;          // name shared by every piece of a split face or edge
    std::string  ref;           // unique: the base, with "#k" when there are several pieces
    gp_Pnt       center;
    bool         smooth{false}; // an edge between tangent faces
};

Bnd_Box bounds(const TopoDS_Shape& shape);
gp_Pnt  box_center(const Bnd_Box& box);
double  diagonal(const Bnd_Box& box);
double  volume_of(const TopoDS_Shape& shape);
// A prism swept against its face's normal comes out inside out.
void    orient_outwards(TopoDS_Shape& shape);
// Throws `error` unless the shape holds a sound solid.
void    check_solid(const Named& solid, const char* error);

// `name` as part of another one: the separators of a reference must not appear inside a name.
std::string nested(std::string name);
// Gives `prefix` to every face (or edge) that has no name yet.
void        name_rest(Named& n, const std::string& prefix, TopAbs_ShapeEnum type = TopAbs_FACE);

// Names of `before` carried onto the result of an operation that records its history.
template<class Op>
void carry_names(const Names& before, Op& op, Names& after)
{
    for (Names::Iterator it(before); it.More(); it.Next()) {
        const ShapeList modified = op.Modified(it.Key()); // a copy: the operation reuses its list
        if (modified.IsEmpty()) {
            if (!op.IsDeleted(it.Key()) && !after.IsBound(it.Key()))
                after.Bind(it.Key(), it.Value());
            continue;
        }
        for (ShapeList::Iterator m(modified); m.More(); m.Next())
            if (!after.IsBound(m.Value()))
                after.Bind(m.Value(), it.Value());
    }
}

// mode: "cut", "intersect", anything else joins. Coplanar faces and collinear edges are merged. What is
// closer than `fuzzy` counts as touching.
Named boolean(const std::string& mode, const Named& target, const std::vector<Named>& tools, double fuzzy = 1e-5);
// With a prefix, the names become "prefix(name)", which tells the copies of a pattern apart.
Named transformed(const Named& n, const gp_Trsf& t, const std::string& prefix = {});

std::vector<SubShape> faces_of(const Named& n);
// The edges worth picking: seams and degenerate edges are left out.
std::vector<SubShape> edges_of(const Named& n);
// The pieces the references stand for. One without "#k" means every piece: an edge rounded before a
// pocket cut it in two stays rounded on both sides. Throws when a reference finds nothing.
std::vector<TopoDS_Shape> pick(const std::vector<SubShape>& subs, const std::vector<std::string>& refs);

} // namespace Slic3r::Parametric


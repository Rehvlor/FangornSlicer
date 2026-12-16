#pragma once

// The document side of ParametricModel: reading it, evaluating its formulas, solving its sketches
// and turning sketch entities into outlines.

#include "ParametricTopology.hpp"
#include "libslic3r/Point.hpp"

#include <TopoDS_Face.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax3.hxx>

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Slic3r::Parametric {

// JSON access that tolerates whatever a project file holds: a missing or mistyped member reads as
// the fallback.
std::string              str(const nlohmann::json& j, const char* key, const std::string& fallback = {});
bool                     flag(const nlohmann::json& j, const char* key, bool fallback = false);
double                   number(const nlohmann::json& j, const char* key, double fallback = 0.);
const nlohmann::json&    array_of(const nlohmann::json& j, const char* key);
std::vector<std::string> strings(const nlohmann::json& j, const char* key);

// Resolved parameters, which live in the member "p" of a feature or of a sketch entity. positive()
// and count_of() throw ParametricError with the name of the parameter.
double num(const nlohmann::json& f, const char* key, double fallback = 0.);
double positive(const nlohmann::json& f, const char* key);
int    count_of(const nlohmann::json& f, const char* key, int lowest, int highest);

struct Resolved
{
    nlohmann::json              report;   // see ParametricModel::resolve
    std::vector<nlohmann::json> features; // the enabled ones, in order, with numbers for formulas
};
Resolved resolve_document(const nlohmann::json& document);

// One outline of a sketch, counter-clockwise when closed.
struct Contour
{
    TopoDS_Wire        wire;
    Names              names; // of its edges
    std::vector<Vec2d> points;
    bool               closed{true};
    std::string        mode; // "add" and "cut" override how nesting decides what is filled
    double             area{0.};
    Vec2d              lo{1e30, 1e30}, hi{-1e30, -1e30};
};

struct Sketch
{
    gp_Ax3               frame;
    std::vector<Contour> contours;

    // The filled area, as a compound of faces with named edges. An outline inside another is a
    // hole, one inside that is filled again, and outlines that overlap are welded.
    Named region() const;
};

gp_Ax3 base_plane(const std::string& base, double offset);
// Centred on a flat face, its normal outwards and its X axis level; nothing for a curved one.
std::optional<gp_Ax3> face_frame(const TopoDS_Face& face);

void add_contours(const gp_Ax3& frame, const nlohmann::json& entity, std::vector<Contour>& out);

} // namespace Slic3r::Parametric


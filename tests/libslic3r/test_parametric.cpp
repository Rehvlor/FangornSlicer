#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/CAD/ParametricExpr.hpp"
#include "libslic3r/CAD/ParametricModel.hpp"
#include "libslic3r/CAD/ParametricParts.hpp"
#include "libslic3r/MeshRepair.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using namespace Slic3r;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using json = nlohmann::json;

namespace {

constexpr double PI_ = 3.14159265358979323846;

double evaluate(const std::string& expression) { return ParametricVariables().evaluate(expression); }

std::string error_of(const std::string& expression)
{
    try {
        evaluate(expression);
    } catch (const ParametricError& e) {
        return e.code;
    }
    return {};
}

json document(const std::string& features, const std::string& vars = "[]")
{
    return { { "version", 1 }, { "vars", json::parse(vars) }, { "features", json::parse(features) } };
}

const json& body(const json& built, const std::string& id = "f1")
{
    INFO(built["errors"].dump());
    for (const json& b : built["bodies"])
        if (b["id"] == id)
            return b;
    FAIL("no body " << id);
    return built;
}

double volume(const json& built, const std::string& id = "f1") { return body(built, id)["volume"].get<double>(); }

// The reference of the edge whose two faces have these names.
std::string edge(const json& b, const std::string& a, const std::string& c)
{
    for (const json& e : b["edges"]) {
        const std::string ref = e["ref"];
        if (ref.find(a) != std::string::npos && ref.find(c) != std::string::npos)
            return ref;
    }
    FAIL("no edge between " << a << " and " << c);
    return {};
}

const std::string BOX = R"({"id":"f1","type":"box","p":{"l":"L","w":20,"h":10}})";

} // namespace

TEST_CASE("Formulas follow the usual precedence", "[Parametric]")
{
    CHECK_THAT(evaluate("2+3*4"), WithinAbs(14, 1e-12));
    CHECK_THAT(evaluate("-2^2"), WithinAbs(-4, 1e-12));
    CHECK_THAT(evaluate("2^3^2"), WithinAbs(512, 1e-9));
    CHECK_THAT(evaluate("(1+2)*-3"), WithinAbs(-9, 1e-12));
    CHECK_THAT(evaluate("sin(30)+cos(60)"), WithinAbs(1, 1e-12));
    CHECK_THAT(evaluate("max(1; 5, 3) % 3"), WithinAbs(2, 1e-12));
    CHECK_THAT(evaluate("2 > 1 ? 10 : 20"), WithinAbs(10, 1e-12));
}

TEST_CASE("A decimal comma is read outside parentheses and separates arguments inside them", "[Parametric]")
{
    CHECK_THAT(evaluate("12,5 + 0,5"), WithinAbs(13, 1e-12));
    CHECK_THAT(evaluate("min(3,5)"), WithinAbs(3, 1e-12));
}

TEST_CASE("A broken formula reports what is wrong with it", "[Parametric]")
{
    CHECK(error_of("") == "expr_empty");
    CHECK(error_of("2+") == "expr_syntax");
    CHECK(error_of("2 3") == "expr_syntax");
    CHECK(error_of("width") == "expr_unknown");
    CHECK(error_of("1/0") == "expr_div_zero");
    CHECK(error_of("sqrt(-1)") == "expr_not_finite");
    CHECK(error_of("foo(1)") == "expr_function");
    CHECK(error_of(std::string(100000, '(')) == "expr_syntax");
}

TEST_CASE("Variables may use one another in any order but not in a circle", "[Parametric]")
{
    const json r = ParametricModel::resolve(document("[]", R"([{"name":"a","expr":"b*2"},{"name":"b","expr":"diâmetro/2"},
        {"name":"diâmetro","expr":"30"},{"name":"x","expr":"y"},{"name":"y","expr":"x"}])"));
    CHECK_THAT(r["vars"]["a"]["v"].get<double>(), WithinAbs(30, 1e-12));
    CHECK(r["vars"]["x"]["err"] == "expr_cycle");
}

TEST_CASE("Each primitive has the volume of its formula", "[Parametric]")
{
    struct Case { const char* feature; double volume; };
    const Case c = GENERATE(
        Case{ R"({"id":"f1","type":"box","p":{"l":30,"w":20,"h":10}})", 6000. },
        Case{ R"({"id":"f1","type":"cylinder","p":{"d":20,"h":10}})", PI_ * 1000. },
        Case{ R"({"id":"f1","type":"cone","p":{"d1":20,"d2":0,"h":30}})", PI_ * 1000. },
        Case{ R"({"id":"f1","type":"sphere","p":{"d":20}})", 4. / 3. * PI_ * 1000. },
        Case{ R"({"id":"f1","type":"torus","p":{"d":40,"t":10}})", 2. * PI_ * PI_ * 20. * 25. },
        Case{ R"({"id":"f1","type":"tube","p":{"d":20,"di":10,"h":10}})", PI_ * 750. },
        Case{ R"({"id":"f1","type":"prism","p":{"n":4,"d":20,"h":10}})", 2000. },
        Case{ R"({"id":"f1","type":"wedge","p":{"l":20,"w":10,"h":10,"t":0}})", 1000. });
    INFO(c.feature);
    ParametricModel model;
    const json      built = model.build(document(std::string("[") + c.feature + "]"));
    CHECK_THAT(volume(built), WithinRel(c.volume, 0.02));
    CHECK_THAT(body(built)["min"][2].get<double>(), WithinAbs(0, 0.05));
    const auto meshes = model.meshes(document(std::string("[") + c.feature + "]"));
    REQUIRE(meshes.size() == 1);
    CHECK(its_num_open_edges(meshes.front().mesh.its) == 0);
}

TEST_CASE("A rounded edge stays the same edge when the dimensions change", "[Parametric]")
{
    ParametricModel model;
    const std::string vars30 = R"([{"name":"L","expr":"30"}])", vars60 = R"([{"name":"L","expr":"60"}])";
    const std::string top_right = edge(body(model.build(document("[" + BOX + "]", vars30))), ".top", ".right");
    const std::string fillet = R"({"id":"f2","type":"fillet","target":"f1","edges":[")" + top_right + R"("],"p":{"r":3}})";
    const double      removed = (9. - PI_ * 9. / 4.) * 20.;
    CHECK_THAT(volume(model.build(document("[" + BOX + "," + fillet + "]", vars30))), WithinAbs(6000. - removed, 3.));
    CHECK_THAT(volume(model.build(document("[" + BOX + "," + fillet + "]", vars60))), WithinAbs(12000. - removed, 3.));
}

TEST_CASE("A rounded edge survives a pocket added before it that splits the edge", "[Parametric]")
{
    ParametricModel   model;
    const std::string vars   = R"([{"name":"L","expr":"30"}])";
    const std::string top_right = edge(body(model.build(document("[" + BOX + "]", vars))), ".top", ".right");
    const std::string notch  = R"({"id":"f3","type":"box","op":"cut","target":"f1","p":{"l":10,"w":4,"h":10,"x":15,"z":5}})";
    const std::string fillet = R"({"id":"f2","type":"fillet","target":"f1","edges":[")" + top_right + R"("],"p":{"r":1}})";
    const json        built  = model.build(document("[" + BOX + "," + notch + "," + fillet + "]", vars));
    CHECK(built["errors"].empty());
    // 16 of the 20 mm are left, 8 on each side of the notch.
    CHECK_THAT(volume(built), WithinAbs(6000. - 5. * 4. * 5. - (1. - PI_ / 4.) * 16., 0.5));
}

TEST_CASE("A feature that fails is reported and the rest of the part is still built", "[Parametric]")
{
    ParametricModel model;
    const json built = model.build(document(R"([{"id":"f1","type":"box","p":{"l":20,"w":20,"h":10}},
        {"id":"f2","type":"fillet","target":"f1","edges":["gone|gone"],"p":{"r":1}},
        {"id":"f3","type":"fillet","target":"f1","all":true,"p":{"r":50}},
        {"id":"f4","type":"cylinder","op":"add","target":"f1","p":{"d":10,"h":20}},
        {"id":"f5","type":"box","p":{"l":"nope","w":1,"h":1}},
        {"id":"f6","type":"teapot"}])"));
    CHECK(built["errors"]["f2"]["err"] == "ref_lost");
    CHECK(built["errors"]["f3"]["err"] == "fillet_failed");
    CHECK(built["errors"]["f5"]["detail"] == "nope");
    CHECK(built["errors"]["f6"]["err"] == "unknown_type");
    CHECK(built["bodies"].size() == 1);
    CHECK_THAT(volume(built), WithinRel(4000. + PI_ * 250., 0.005));
}

TEST_CASE("Sketch outlines nest into holes and overlapping ones weld", "[Parametric]")
{
    const auto extruded = [](const std::string& entities) {
        ParametricModel model;
        const json built = model.build(document(R"([{"id":"s","type":"sketch","plane":{"base":"XY"},"entities":[)" + entities +
            R"(]},{"id":"f1","type":"extrude","sketch":"s","p":{"h":10}}])"));
        return volume(built);
    };
    const std::string rect = R"({"id":"e1","type":"rect","p":{"w":40,"h":20}})";
    CHECK_THAT(extruded(rect + R"(,{"id":"e2","type":"ellipse","p":{"w":10,"h":10}})"), WithinRel(8000. - PI_ * 250., 0.005));
    CHECK_THAT(extruded(rect + R"(,{"id":"e2","type":"ellipse","p":{"w":10,"h":10}},{"id":"e3","type":"rect","p":{"w":4,"h":4}})"),
               WithinRel(8000. - PI_ * 250. + 160., 0.005));
    CHECK_THAT(extruded(rect + R"(,{"id":"e2","type":"rect","p":{"x":20,"w":20,"h":10}})"), WithinAbs(9000., 0.1));
    CHECK_THAT(extruded(rect + R"(,{"id":"e2","type":"rect","mode":"cut","p":{"x":20,"w":20,"h":10}})"), WithinAbs(7000., 0.1));
    CHECK_THAT(extruded(R"({"id":"e1","type":"rect","p":{"w":40,"h":20,"r":5}})"), WithinRel((800. - 100. + PI_ * 25.) * 10., 0.005));
}

TEST_CASE("Sketches extrude on every plane, in every direction and with a taper", "[Parametric]")
{
    const std::string plane = GENERATE("XY", "XZ", "YZ");
    const std::string dir   = GENERATE("up", "down", "both");
    INFO(plane << " " << dir);
    const std::string sketch = R"([{"id":"s","type":"sketch","plane":{"base":")" + plane + R"("},"entities":[{"id":"e1","type":"rect","p":{"w":20,"h":20}}]},)";
    ParametricModel   model;
    CHECK_THAT(volume(model.build(document(sketch + R"({"id":"f1","type":"extrude","sketch":"s","dir":")" + dir + R"(","p":{"h":10}}])"))), WithinAbs(4000., 0.1));
    if (dir != "both") {
        // Narrows by h * tan(45) on each side: a frustum from 20 x 20 to 10 x 10.
        const double v = volume(model.build(document(sketch + R"({"id":"f1","type":"extrude","sketch":"s","dir":")" + dir + R"(","p":{"h":5,"taper":45}}])")));
        CHECK_THAT(v, WithinAbs(5. / 3. * (400. + 100. + 200.), 0.5));
    }
}

TEST_CASE("A sketch on a face follows the face", "[Parametric]")
{
    const std::string features = R"([{"id":"f1","type":"box","p":{"l":20,"w":20,"h":"H"}},
        {"id":"s","type":"sketch","plane":{"body":"f1","face":"f1.top"},"entities":[{"id":"e","type":"ellipse","p":{"w":10,"h":10}}]},
        {"id":"f3","type":"extrude","sketch":"s","op":"add","target":"f1","p":{"h":5}}])";
    ParametricModel model;
    for (int h : { 10, 25 }) {
        const json built = model.build(document(features, R"([{"name":"H","expr":")" + std::to_string(h) + R"("}])"));
        CHECK_THAT(body(built)["max"][2].get<double>(), WithinAbs(h + 5., 1e-4));
    }
}

TEST_CASE("Revolve, loft and sweep build sound solids", "[Parametric]")
{
    ParametricModel model;
    const json revolved = model.build(document(R"([{"id":"s","type":"sketch","plane":{"base":"XZ"},"entities":[{"id":"e","type":"rect","p":{"x":10,"y":5,"w":4,"h":10}}]},
        {"id":"f1","type":"revolve","sketch":"s","axis":"y","p":{"angle":360}}])"));
    CHECK_THAT(volume(revolved), WithinRel(2. * PI_ * 10. * 40., 0.005));
    const json lofted = model.build(document(R"([{"id":"a","type":"sketch","plane":{"base":"XY"},"entities":[{"id":"e","type":"rect","p":{"w":20,"h":20}}]},
        {"id":"b","type":"sketch","plane":{"base":"XY"},"p":{"offset":10},"entities":[{"id":"e","type":"rect","p":{"w":10,"h":10}}]},
        {"id":"f1","type":"loft","ruled":true,"sketches":["a","b"]}])"));
    CHECK_THAT(volume(lofted), WithinRel(10. / 3. * 700., 0.005));
    const json swept = model.build(document(R"([{"id":"a","type":"sketch","plane":{"base":"XY"},"entities":[{"id":"e","type":"ellipse","p":{"w":6,"h":6}},{"id":"i","type":"ellipse","p":{"w":4,"h":4}}]},
        {"id":"b","type":"sketch","plane":{"base":"XZ"},"entities":[{"id":"e","type":"path","closed":false,"nodes":[{"id":"1","x":0,"y":0},{"id":"2","x":0,"y":30},{"id":"3","x":40,"y":30}]}]},
        {"id":"f1","type":"sweep","sketch":"a","path":"b"}])"));
    CHECK_THAT(volume(swept), WithinRel(PI_ * 5. * 70., 0.02));
}

TEST_CASE("A sweep turns a sharp corner into a curve", "[Parametric]")
{
    ParametricModel model;
    const json      built = model.build(document(R"([{"id":"a","type":"sketch","plane":{"base":"XY"},"entities":[{"id":"e","type":"ellipse","p":{"w":6,"h":6}}]},
        {"id":"b","type":"sketch","plane":{"base":"XZ"},"entities":[{"id":"e","type":"path","closed":false,"nodes":[{"id":"1","x":0,"y":0},{"id":"2","x":0,"y":30},{"id":"3","x":30,"y":50,"ix":-15,"iy":0}]}]},
        {"id":"f1","type":"sweep","sketch":"a","path":"b"}])"));
    INFO(built["errors"].dump());
    // The path is 30 mm straight and a curve of some 37 mm.
    CHECK_THAT(volume(built), WithinRel(PI_ * 9. * 67., 0.03));
}

TEST_CASE("A loft between a square and a circle can be hollowed out", "[Parametric]")
{
    const std::string open = GENERATE("", R"("f1.end")", R"("f1.base","f1.end")");
    CAPTURE(open);
    ParametricModel   model;
    const std::string loft = R"([{"id":"a","type":"sketch","plane":{"base":"XY"},"entities":[{"id":"e","type":"rect","p":{"w":40,"h":40}}]},
        {"id":"b","type":"sketch","plane":{"base":"XY"},"p":{"offset":40},"entities":[{"id":"e","type":"ellipse","p":{"w":20,"h":20}}]},
        {"id":"f1","type":"loft","sketches":["a","b"]})";
    const double full  = volume(model.build(document(loft + "]")));
    const json   built = model.build(document(loft + R"(,{"id":"f2","type":"shell","target":"f1","faces":[)" + open + R"(],"p":{"t":2}}])"));
    INFO(built["errors"].dump());
    CHECK(volume(built) < 0.5 * full);
}

TEST_CASE("Holes, shells, patterns and mirrors change the volume by what they remove or add", "[Parametric]")
{
    ParametricModel   model;
    const std::string plate = R"([{"id":"f1","type":"box","p":{"l":100,"w":40,"h":10}},)";
    const double      bore  = PI_ * 9. * 10.;
    const std::string drilled = plate + R"({"id":"f2","type":"hole","target":"f1","face":"f1.top","through":true,"p":{"d":6,"x":-40}})";
    CHECK_THAT(volume(model.build(document(drilled + "]"))), WithinAbs(40000. - bore, 3.));
    CHECK_THAT(volume(model.build(document(drilled + R"(,{"id":"f3","type":"lpattern","source":"f2","p":{"n":5,"dx":20}}])"))), WithinAbs(40000. - 5. * bore, 15.));
    CHECK_THAT(volume(model.build(document(drilled + R"(,{"id":"f3","type":"mirror","source":"f2","plane":"YZ"}])"))), WithinAbs(40000. - 2. * bore, 6.));
    CHECK_THAT(volume(model.build(document(plate + R"({"id":"f2","type":"hole","target":"f1","face":"f1.top","style":"cbore","p":{"d":6,"d2":12,"depth2":4}}])"))),
               WithinAbs(40000. - PI_ * 9. * 6. - PI_ * 36. * 4., 6.));
    CHECK_THAT(volume(model.build(document(plate + R"({"id":"f2","type":"shell","target":"f1","faces":["f1.top"],"p":{"t":2}}])"))), WithinAbs(40000. - 96. * 36. * 8., 1.));
    CHECK_THAT(volume(model.build(document(plate + R"({"id":"f2","type":"shell","target":"f1","faces":[],"p":{"t":2}}])"))), WithinAbs(40000. - 96. * 36. * 6., 1.));
    const json ring = model.build(document(R"([{"id":"f1","type":"cylinder","p":{"d":10,"h":10,"x":30}},{"id":"f2","type":"cpattern","source":"f1","axis":"z","separate":true,"p":{"n":6,"angle":360}}])"));
    CHECK(ring["bodies"].size() == 6);
}

TEST_CASE("Modifiers keep the mesh closed and refuse solid features after them", "[Parametric]")
{
    const std::string modifier = GENERATE(R"("twist","target":"f1","p":{"angle":180})", R"("bend","target":"f1","p":{"angle":90,"dir":30})", R"("taper","target":"f1","p":{"scale":50})");
    INFO(modifier);
    const json doc = document(R"([{"id":"f1","type":"box","p":{"l":20,"w":20,"h":60}},{"id":"f2","type":)" + modifier +
        R"(},{"id":"f3","type":"fillet","target":"f1","all":true,"p":{"r":1}}])");
    ParametricModel model;
    const json      built = model.build(doc);
    CHECK(built["errors"]["f3"]["err"] == "body_modified");
    CHECK_FALSE(built["errors"].contains("f2"));
    const double expected = modifier.find("taper") != std::string::npos ? 60. / 3. * (400. + 100. + 200.) : 24000.;
    CHECK_THAT(volume(built), WithinRel(expected, 0.02));
    const auto meshes = model.meshes(doc);
    REQUIRE(meshes.size() == 1);
    CHECK(its_num_open_edges(meshes.front().mesh.its) == 0);
    CHECK_FALSE(model.export_step(doc, "unused.step"));
}

TEST_CASE("Path constraints drive the nodes from formulas", "[Parametric]")
{
    const std::string features = R"([{"id":"s","type":"sketch","entities":[{"id":"e","type":"path","closed":true,
        "nodes":[{"id":"a","x":0,"y":0},{"id":"b","x":28,"y":3},{"id":"c","x":31,"y":18},{"id":"d","x":-2,"y":21}],
        "constraints":[{"type":"fix","a":"a"},{"type":"h","a":"a"},{"type":"v","a":"b"},{"type":"h","a":"c"},{"type":"v","a":"d"},
                       {"type":"len","a":"a","v":"W"},{"type":"len","a":"b","v":"W/2"}]}]},
        {"id":"f1","type":"extrude","sketch":"s","p":{"h":10}}])";
    for (int w : { 40, 60 }) {
        const json      doc = document(features, R"([{"name":"W","expr":")" + std::to_string(w) + R"("}])");
        const json      r   = ParametricModel::resolve(doc);
        INFO(r.dump());
        CHECK(r["features"]["s"]["entities"]["e"]["dof"] == 0);
        CHECK_THAT(volume(ParametricModel().build(doc)), WithinRel(w * w / 2. * 10., 1e-3));
    }
}

TEST_CASE("A corner constraint sets the angle between two sides", "[Parametric]")
{
    const json doc = document(R"([{"id":"s","type":"sketch","entities":[{"id":"e","type":"path","closed":false,
        "nodes":[{"id":"a","x":0,"y":0},{"id":"b","x":30,"y":0},{"id":"c","x":20,"y":20}],
        "constraints":[{"type":"fix","a":"a"},{"type":"h","a":"a"},{"type":"len","a":"a","v":30},{"type":"len","a":"b","v":20},{"type":"angle","a":"a","b":"b","v":60}]}]}])");
    const json n = ParametricModel::resolve(doc)["features"]["s"]["entities"]["e"]["nodes"];
    CHECK_THAT(n[2]["x"].get<double>(), WithinAbs(30. - 20. * std::cos(PI_ / 3.), 1e-4));
    CHECK_THAT(n[2]["y"].get<double>(), WithinAbs(20. * std::sin(PI_ / 3.), 1e-4));
}

TEST_CASE("Gears of every size build a closed solid", "[Parametric]")
{
    const int teeth = GENERATE(6, 12, 24, 60);
    INFO(teeth);
    const json doc = document(R"([{"id":"s","type":"sketch","entities":[{"id":"e","type":"gear","p":{"m":2,"n":)" + std::to_string(teeth) +
        R"(,"pa":20,"bl":0.1}}]},{"id":"f1","type":"extrude","sketch":"s","p":{"h":5}}])");
    ParametricModel model;
    const double    rp = teeth; // half of module 2 times the teeth
    CHECK_THAT(volume(model.build(doc)), WithinRel(PI_ * rp * rp * 5., 0.15));
    CHECK(its_num_open_edges(model.meshes(doc).front().mesh.its) == 0);
}

TEST_CASE("A malformed document builds nothing and does not throw", "[Parametric]")
{
    const std::string text = GENERATE("null", "[]", "{}", R"({"features":3,"vars":"x"})", R"({"features":[null,3,{"id":7},{"id":"a"},{"id":"b","type":"sketch","entities":[1,null,{"type":"path","nodes":[1,2],"constraints":[{}]}]}]})");
    INFO(text);
    ParametricModel model;
    json            built;
    REQUIRE_NOTHROW(built = model.build(json::parse(text)));
    CHECK(built["bodies"].empty());
}

static json mesh_feature(const indexed_triangle_set& its)
{
    return { { "id", "f1" }, { "type", "mesh" }, { "mesh", ParametricModel::mesh_data(its) }, { "p", { { "s", 100 } } } };
}

TEST_CASE("A mesh from the plate becomes a solid that can be cut", "[Parametric]")
{
    ParametricModel model;
    json            doc = document("[]");
    SECTION("flat sides become single faces") {
        doc["features"] = json::array({ mesh_feature(its_make_cube(20., 20., 10.)) });
        const json built = model.build(doc);
        CHECK(body(built)["faces"].size() == 6);
        CHECK(body(built)["edges"].size() == 12);
        CHECK_THAT(volume(built), WithinAbs(4000., 0.1));
        for (const json& face : body(built)["faces"])
            if (face["frame"]["n"][2] > 0.9)
                doc["features"].push_back({ { "id", "f2" }, { "type", "hole" }, { "target", "f1" }, { "face", face["ref"] }, { "p", { { "d", 6 } } } });
        CHECK_THAT(volume(model.build(doc)), WithinAbs(4000. - PI_ * 90., 2.));
    }
    SECTION("scale") {
        doc["features"]              = json::array({ mesh_feature(its_make_cube(20., 20., 10.)) });
        doc["features"][0]["p"]["s"] = 50;
        CHECK_THAT(volume(model.build(doc)), WithinAbs(500., 0.1));
    }
    SECTION("separate pieces and a void inside one") {
        indexed_triangle_set its = its_make_cube(20., 20., 20.), hollow = its_make_cube(10., 10., 10.), apart = its_make_cube(5., 5., 5.);
        its_translate(hollow, Vec3f(5.f, 5.f, 5.f));
        its_flip_triangles(hollow);
        its_translate(apart, Vec3f(40.f, 0.f, 0.f));
        its_merge(its, hollow);
        its_merge(its, apart);
        doc["features"] = json::array({ mesh_feature(its) });
        CHECK_THAT(volume(model.build(doc)), WithinAbs(8000. - 1000. + 125., 0.1));
    }
    SECTION("a round one") {
        const indexed_triangle_set its = its_make_sphere(20., PI_ / 36.);
        CAPTURE(its.indices.size());
        doc["features"] = json::array({ mesh_feature(its), { { "id", "f2" }, { "type", "box" }, { "op", "cut" }, { "target", "f1" }, { "p", { { "l", 60 }, { "w", 60 }, { "h", 60 } } } } });
        CHECK_THAT(volume(model.build(doc)), WithinRel(2. / 3. * PI_ * 8000., 0.02));
    }
    SECTION("one with a hole in its surface is refused") {
        indexed_triangle_set its = its_make_cube(20., 20., 10.);
        its.indices.pop_back();
        doc["features"] = json::array({ mesh_feature(its) });
        CHECK(model.build(doc)["errors"]["f1"]["err"] == "mesh_open");
    }
    SECTION("damaged data is refused") {
        doc["features"] = json::array({ { { "id", "f1" }, { "type", "mesh" }, { "mesh", { { "v", "AAAA" }, { "t", "/////////////////////w==" } } }, { "p", { { "s", 100 } } } } });
        CHECK(model.build(doc)["errors"]["f1"]["err"] == "mesh_open");
    }
}

// Closed by its indices, which is what Fix Model leaves, though not by the positions of its vertices.
TEST_CASE("A closed mesh from the plate is a solid whatever its triangles look like", "[Parametric]")
{
    indexed_triangle_set its;
    double               expected = 0.;
    SECTION("pinched along an edge, after Fix Model")
    {
        // Two cubes that share only an edge, joined by three on top of them: the outer sides alone.
        const std::vector<Vec3i32> cubes{ { 0, 0, 0 }, { 1, 1, 0 }, { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 } };
        for (const Vec3i32& c : cubes)
            for (int axis = 0; axis < 3; ++axis)
                for (int side = 0; side < 2; ++side) {
                    Vec3i32 next = c;
                    next[axis] += side == 0 ? -1 : 1;
                    if (std::find(cubes.begin(), cubes.end(), next) != cubes.end())
                        continue;
                    Vec3i32 a = c, u = Vec3i32::Zero(), v = Vec3i32::Zero();
                    a[axis] += side;
                    u[(axis + (side == 0 ? 2 : 1)) % 3] = 1;
                    v[(axis + (side == 0 ? 1 : 2)) % 3] = 1;
                    const int first = int(its.vertices.size());
                    for (const Vec3i32& corner : { a, Vec3i32(a + u), Vec3i32(a + u + v), Vec3i32(a + v) })
                        its.vertices.emplace_back(10.f * corner.cast<float>());
                    its.indices.emplace_back(first, first + 1, first + 2);
                    its.indices.emplace_back(first, first + 2, first + 3);
                }
        its_merge_vertices(its);
        TriangleMesh mesh(its);
        REQUIRE(repair_mesh(mesh));
        its      = mesh.its;
        expected = 5000.;
    }
    SECTION("with a triangle that has no area")
    {
        its = its_make_cube(20., 20., 10.);
        // Splits the first side of the first triangle only, and closes the gap with a flat triangle.
        const Vec3i32 t = its.indices.front();
        const int     m = int(its.vertices.size());
        its.vertices.emplace_back(0.5f * (its.vertices[t[0]] + its.vertices[t[1]]));
        its.indices.front() = Vec3i32(t[0], m, t[2]);
        its.indices.emplace_back(m, t[1], t[2]);
        its.indices.emplace_back(t[0], t[1], m);
        expected = 4000.;
    }
    SECTION("with details below the resolution")
    {
        its = its_make_sphere(0.01, PI_ / 18.);
        its_translate(its, Vec3f(40.f, 0.f, 0.f));
        its_merge(its, its_make_cube(20., 20., 10.));
        expected = 4000.;
    }
    REQUIRE(its_num_open_edges(its) == 0);
    ParametricModel model;
    json            doc = document("[]");
    doc["features"]     = json::array({ mesh_feature(its) });
    CHECK_THAT(volume(model.build(doc)), WithinRel(expected, 1e-3));
}

// The middle of what a feature made or cut, on one axis.
static double middle(const json& built, const std::string& id, int axis)
{
    INFO(built["errors"].dump());
    REQUIRE(built["placed"].contains(id));
    return 0.5 * (built["placed"][id]["min"][axis].get<double>() + built["placed"][id]["max"][axis].get<double>());
}

// 100 x 40 x 10, its middle at 200, 50, 35.
static const std::string PLATE = R"({"id":"f1","type":"box","p":{"l":"L","w":40,"h":10,"x":200,"y":50,"z":30}})";
static const std::string LENGTH = R"([{"name":"L","expr":"100"}])";

TEST_CASE("A cut is positioned from the object it is in", "[Parametric]")
{
    struct Case { const char* side; double expected; };
    const Case c = GENERATE(Case{ "c", 203. }, Case{ "min", 153. }, Case{ "max", 247. }, Case{ "inmin", 157. }, Case{ "inmax", 243. }, Case{ "before", 143. }, Case{ "after", 257. });
    CAPTURE(c.side);
    const std::string peg = R"({"id":"f2","type":"cylinder","op":"add","target":"f1","from":{"ref":"f1","x":")" + std::string(c.side) +
        R"(","y":"min","z":"inmax"},"p":{"d":8,"h":6,"x":3,"y":12,"z":1}})";
    ParametricModel model;
    const json      built = model.build(document("[" + PLATE + "," + peg + "]", LENGTH));
    CHECK_THAT(middle(built, "f2", 0), WithinAbs(c.expected, 1e-4));
    CHECK_THAT(middle(built, "f2", 1), WithinAbs(42., 1e-4));
    CHECK_THAT(built["placed"]["f2"]["max"][2].get<double>(), WithinAbs(39., 1e-4));
    CHECK_THAT(built["placed"]["f2"]["at"][2].get<double>(), WithinAbs(33., 1e-4));
}

TEST_CASE("A hole keeps its distance to a side when the object grows or moves, and stays on its face", "[Parametric]")
{
    const std::string hole = R"({"id":"f2","type":"hole","target":"f1","face":"f1.right","from":{"ref":"f1","x":"c","y":"max","z":"min"},"p":{"d":4,"x":99,"y":10,"z":3}})";
    const std::string move = R"({"id":"f3","type":"move","target":"f1","p":{"x":7,"s":100}})";
    const std::string next = R"({"id":"f4","type":"cylinder","op":"cut","target":"f1","from":{"ref":"f2","x":"c","y":"before","z":"c"},"p":{"d":4,"h":20,"x":0,"y":5,"z":0}})";
    ParametricModel   model;
    for (int l : { 100, 160 }) {
        const json built = model.build(document("[" + PLATE + "," + hole + "," + move + "," + next + "]", R"([{"name":"L","expr":")" + std::to_string(l) + R"("}])"));
        CHECK(built["errors"].empty());
        CHECK(built["placed"]["f2"]["axes"] == json({ 1, 2 }));
        CHECK_THAT(built["placed"]["f2"]["at"][0].get<double>(), WithinAbs(200. + l / 2., 1e-4));
        CHECK_THAT(middle(built, "f2", 1), WithinAbs(60., 1e-4));
        CHECK_THAT(middle(built, "f2", 2), WithinAbs(33., 1e-4));
        // The hole goes through the body, whose middle it therefore has, and moved along with it.
        CHECK_THAT(middle(built, "f4", 0), WithinAbs(207., 1e-4));
        CHECK_THAT(built["placed"]["f4"]["max"][1].get<double>(), WithinAbs(53., 1e-4));
    }
}

TEST_CASE("A body is kept at a distance from another one", "[Parametric]")
{
    const std::string other = R"({"id":"f2","type":"sphere","p":{"d":20}})";
    const std::string notch = R"({"id":"f3","type":"box","op":"cut","target":"f2","p":{"l":30,"w":4,"h":10}})";
    const std::string apart = R"({"id":"f4","type":"move","target":"f2","from":{"ref":"f1","x":"after","y":"c","z":"inmin"},"p":{"x":5,"y":0,"z":0,"s":100}})";
    ParametricModel   model;
    json              doc   = document("[" + PLATE + "," + other + "," + notch + "," + apart + "]", LENGTH);
    const json        built = model.build(doc);
    CHECK(built["errors"].empty());
    CHECK_THAT(body(built, "f2")["min"][0].get<double>(), WithinAbs(255., 0.05));
    CHECK_THAT(middle(built, "f4", 1), WithinAbs(50., 1e-3));
    CHECK_THAT(built["placed"]["f4"]["min"][2].get<double>(), WithinAbs(30., 1e-3));
    doc["features"][3]["from"]["ref"] = "gone";
    CHECK(model.build(doc)["errors"]["f4"]["err"] == "no_reference");
}

TEST_CASE("A cut through everything has no position along its way", "[Parametric]")
{
    ParametricModel model;
    const json built = model.build(document("[" + PLATE + R"(,{"id":"s","type":"sketch","plane":{"base":"XY"},"entities":[{"id":"e","type":"rect","p":{"w":10,"h":10}}]},
        {"id":"f3","type":"extrude","sketch":"s","op":"cut","target":"f1","through":true,"from":{"ref":"f1","x":"min","y":"c","z":"c"},"p":{"x":20}}])", LENGTH));
    CHECK(built["errors"].empty());
    CHECK(built["placed"]["f3"]["axes"] == json({ 0, 1 }));
    CHECK_THAT(middle(built, "f3", 0), WithinAbs(170., 1e-4));
    CHECK_THAT(volume(built), WithinAbs(39000., 0.1));
}

// ---- Pulling a face --------------------------------------------------------------------------

// The steps before it, then one that pulls the face of `f1` that has this name.
static json pulled(const std::string& before, const std::string& face, double distance, const json& extra = json::object())
{
    json doc  = document("[" + before + "]");
    json pull = { { "id", "p1" }, { "type", "pull" }, { "target", "f1" }, { "face", face }, { "p", { { "d", distance } } } };
    pull.update(extra);
    doc["features"].push_back(pull);
    return doc;
}

static double extent(const json& b, int axis) { return b["max"][axis].get<double>() - b["min"][axis].get<double>(); }

// The round faces of a body by the middle of each on X.
static std::vector<double> rounds(const json& b)
{
    std::vector<double> out;
    for (const json& f : b["faces"])
        if (f.contains("radius"))
            out.push_back(f["center"][0].get<double>());
    std::sort(out.begin(), out.end());
    return out;
}

static const std::string DRILLED = R"({"id":"f1","type":"box","p":{"l":40,"w":30,"h":10}},
    {"id":"f2","type":"cylinder","op":"cut","target":"f1","p":{"d":6,"h":10,"x":10}})";
static const std::string FRAME = R"({"id":"f1","type":"box","p":{"l":40,"w":30,"h":10}},
    {"id":"f2","type":"box","op":"cut","target":"f1","p":{"l":34,"w":24,"h":10}})";

TEST_CASE("Pulling a face makes the body longer and leaves its holes as they are", "[Parametric]")
{
    ParametricModel model;
    const double    distance = GENERATE(10., -5., -30.);
    CAPTURE(distance);
    const json built = model.build(pulled(DRILLED, "f1.left", distance));
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinAbs((40. + distance) * 300. - (distance < -29. ? 0. : PI_ * 90.), distance < -29. ? 200. : 1.));
    CHECK_THAT(extent(body(built), 0), WithinAbs(40. + distance, 1e-3));
    if (distance > -29.) {
        REQUIRE(rounds(body(built)).size() == 1);
        CHECK_THAT(rounds(body(built)).front(), WithinAbs(10., 1e-3));
        CHECK(body(built)["faces"].size() == 7);
    }
}

TEST_CASE("A hole along the pull goes on through what is added", "[Parametric]")
{
    ParametricModel model;
    CHECK_THAT(volume(model.build(pulled(DRILLED, "f1.top", 10.))), WithinAbs(2. * (12000. - PI_ * 90.), 2.));
}

TEST_CASE("The wall of a hollow body moves whole and keeps its thickness", "[Parametric]")
{
    ParametricModel model;
    const double    distance = GENERATE(20., -20.);
    CAPTURE(distance);
    const json built = model.build(pulled(FRAME, "f1.right", distance));
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinAbs((40. + distance) * 300. - (34. + distance) * 240., 1e-2));
    CHECK_THAT(extent(body(built), 0), WithinAbs(40. + distance, 1e-3));
    CHECK(body(built)["faces"].size() == 10);
    CHECK_THAT(built["pulled"]["p1"]["depth"].get<double>(), WithinAbs(3., 1e-3));
    SECTION("or only its outside, when told to")
    {
        if (distance > 0.)
            CHECK_THAT(volume(model.build(pulled(FRAME, "f1.right", distance, { { "moves", "face" } }))), WithinAbs(3840. + 6000., 1e-2));
    }
    SECTION("and cannot move past the opposite one")
    {
        const json refused = model.build(pulled(FRAME, "f1.right", -34.5));
        CHECK(refused["errors"]["p1"]["err"] == "pull_room");
        // The page still knows where the face is, to pull it less far.
        CHECK_THAT(refused["pulled"]["p1"]["at"][0].get<double>(), WithinAbs(20., 1e-3));
    }
}

TEST_CASE("A face of a mesh that is not exactly square can be pulled", "[Parametric]")
{
    ParametricModel      model;
    indexed_triangle_set its = model.meshes(document("[" + FRAME + "]")).front().mesh.its;
    for (size_t i = 0; i < its.vertices.size(); ++i)
        for (int axis = 0; axis < 3; ++axis)
            its.vertices[i][axis] += 0.002f * float(int((i * 7 + size_t(axis) * 3) % 5) - 2);
    json doc        = document("[]");
    doc["features"] = json::array({ mesh_feature(its) });
    std::string right;
    const json  before = model.build(doc);
    for (const json& face : body(before)["faces"])
        if (face.contains("frame") && face["frame"]["n"][0] > 0.99 && face["center"][0] > 19.)
            right = face["ref"];
    REQUIRE(!right.empty());
    const double distance = GENERATE(20., -5.);
    CAPTURE(distance);
    const json built = model.build(pulled(doc["features"][0].dump(), right, distance));
    INFO(built["errors"].dump());
    CHECK_THAT(volume(built) - volume(before), WithinAbs(distance * 60., 5.));
    CHECK_THAT(extent(body(built), 0) - extent(body(before), 0), WithinAbs(distance, 0.02));
}

TEST_CASE("A hole behind the pulled face can move with it", "[Parametric]")
{
    ParametricModel model;
    const json      built = model.build(pulled(DRILLED, "f1.right", 10., { { "moves", "depth" }, { "p", { { "d", 10 }, { "depth", 14 } } } }));
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinAbs(15000. - PI_ * 90., 1.));
    REQUIRE(rounds(body(built)).size() == 1);
    CHECK_THAT(rounds(body(built)).front(), WithinAbs(20., 1e-3));
}

TEST_CASE("Rounded edges around the pulled face move with it", "[Parametric]")
{
    ParametricModel   model;
    const std::string box = R"({"id":"f1","type":"box","p":{"l":40,"w":30,"h":10}})";
    const std::string top = edge(body(model.build(document("[" + box + "]"))), ".top", ".right");
    const std::string rounded = box + R"(,{"id":"f2","type":"fillet","target":"f1","edges":[")" + top + R"("],"p":{"r":3}})";
    const double      before = volume(model.build(document("[" + rounded + "]")));
    CHECK_THAT(volume(model.build(pulled(rounded, "f1.right", 10.))), WithinAbs(before + 3000., 1.));
}

TEST_CASE("Only the arm with the pulled face gets longer", "[Parametric]")
{
    ParametricModel model;
    // Two arms along X on a bar; the one at the back has a hole across, where the other is cut.
    const std::string fork = R"({"id":"f1","type":"box","p":{"l":10,"w":50,"h":10}},
        {"id":"f2","type":"box","op":"add","target":"f1","p":{"l":40,"w":10,"h":10,"x":25,"y":-20}},
        {"id":"f3","type":"box","op":"add","target":"f1","p":{"l":40,"w":10,"h":10,"x":25,"y":20}},
        {"id":"f4","type":"cylinder","op":"cut","target":"f1","p":{"d":6,"h":10,"x":25,"y":20}})";
    const double before = volume(model.build(document("[" + fork + "]")));
    const json   built  = model.build(pulled(fork, "f2.right", 15., { { "moves", "depth" }, { "p", { { "d", 15 }, { "depth", 20 } } } }));
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinAbs(before + 1500., 1.));
}

// ---- Objects taken apart ---------------------------------------------------------------------

// A cuboid of the mesh under test, by its middle on X and Y and its lower side.
static std::string block(const char* id, const char* op, double l, double w, double h, double x, double y, double z)
{
    json f = { { "id", id }, { "type", "box" }, { "op", op }, { "p", { { "l", l }, { "w", w }, { "h", h }, { "x", x }, { "y", y }, { "z", z } } } };
    if (f["op"] != "new")
        f["target"] = "f1";
    return f.dump();
}

static json rod(const char* id, const char* op, double d, double h, double x, double y, double z)
{
    return { { "id", id }, { "type", "cylinder" }, { "op", op }, { "target", "f1" }, { "p", { { "d", d }, { "h", h }, { "x", x }, { "y", y }, { "z", z } } } };
}

// The parts as the steps of a drawing, the way the page adds them.
static json steps_of(const std::vector<MeshPart>& parts)
{
    json doc = document("[]");
    for (size_t i = 0; i < parts.size(); ++i) {
        const MeshPart& p = parts[i];
        json            f;
        if (p.round) {
            f = { { "type", "cylinder" }, { "p", { { "d", p.round->diameter }, { "h", p.round->height }, { "x", p.round->start.x() }, { "y", p.round->start.y() }, { "z", p.round->start.z() },
                                                   { "rx", -std::asin(p.round->axis.y()) * 180. / PI_ }, { "ry", std::atan2(p.round->axis.x(), p.round->axis.z()) * 180. / PI_ } } } };
            f["open"] = p.round->open_start && p.round->open_end ? "both" : p.round->open_start ? "start" : p.round->open_end ? "end" : "none";
        } else
            f = mesh_feature(p.mesh);
        f["id"] = "f" + std::to_string(i + 1);
        f["op"] = i == 0 ? "new" : p.cut ? "cut" : "add";
        if (i > 0)
            f["target"] = "f1";
        doc["features"].push_back(f);
    }
    return doc;
}

TEST_CASE("The holes and parts of a mesh come apart and make it again", "[Parametric]")
{
    ParametricModel model;
    json            doc = document("[" + block("f1", "new", 60., 40., 10., 0., 0., 0.) + "]");
    size_t          cuts = 0, joined = 0, cylinders = 0;
    SECTION("round holes, one across")
    {
        doc["features"].push_back(rod("f2", "cut", 6., 10., 15., 5., 0.));
        doc["features"].push_back(rod("f3", "cut", 8., 4., -15., 5., 6.));
        json across            = rod("f4", "cut", 4., 40., 0., 20., 5.);
        across["p"]["rx"]      = 90.;
        doc["features"].push_back(across);
        cuts = cylinders = 3;
    }
    SECTION("a counterbore")
    {
        doc["features"].push_back(rod("f2", "cut", 6., 10., 0., 0., 0.));
        doc["features"].push_back(rod("f3", "cut", 12., 4., 0., 0., 6.));
        cuts = cylinders = 2;
    }
    SECTION("a window, and a part inside a pocket")
    {
        doc["features"].push_back(json::parse(block("f2", "cut", 10., 10., 10., 20., 0., 0.)));
        doc["features"].push_back(json::parse(block("f3", "cut", 20., 20., 5., -10., 0., 5.)));
        doc["features"].push_back(json::parse(block("f4", "add", 6., 6., 12., -10., 0., 5.)));
        cuts   = 2;
        joined = 1;
    }
    SECTION("a part with a hole through it and the body")
    {
        doc["features"].push_back(rod("f2", "add", 20., 10., 0., 0., 10.));
        doc["features"].push_back(rod("f3", "cut", 8., 20., 0., 0., 0.));
        cuts      = 1;
        joined    = 1;
        cylinders = 2;
    }
    SECTION("a void, reached through a hole")
    {
        doc["features"].push_back(json::parse(block("f2", "cut", 30., 20., 4., 0., 0., 3.)));
        doc["features"].push_back(rod("f3", "cut", 6., 5., 0., 0., 5.));
        cuts      = 2;
        cylinders = 1;
    }
    SECTION("a frame")
    {
        doc["features"].push_back(json::parse(block("f2", "cut", 54., 34., 10., 0., 0., 0.)));
        cuts = 1;
    }
    const indexed_triangle_set  its   = model.meshes(doc).front().mesh.its;
    const std::vector<MeshPart> parts = separate_parts(its);
    CHECK(size_t(std::count_if(parts.begin(), parts.end(), [](const MeshPart& p) { return p.cut; })) == cuts);
    CHECK(parts.size() == 1 + cuts + joined);
    CHECK(size_t(std::count_if(parts.begin(), parts.end(), [](const MeshPart& p) { return p.round.has_value(); })) == cylinders);
    for (const MeshPart& p : parts) {
        CHECK(its_num_open_edges(p.mesh) == 0);
        CHECK(its_volume(p.mesh) > 0.f);
    }
    const json built = model.build(steps_of(parts));
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinRel(double(its_volume(its)), 2e-3));
}

TEST_CASE("A mesh without holes or parts stays whole", "[Parametric]")
{
    const indexed_triangle_set its = GENERATE(its_make_cube(20., 20., 10.), its_make_sphere(10., PI_ / 18.), its_make_cylinder(10., 20.));
    const std::vector<MeshPart> parts = separate_parts(its);
    REQUIRE(parts.size() == 1);
    CHECK(parts.front().mesh.indices.size() == its.indices.size());
}

TEST_CASE("What is measured from the solid of a step stays there when others join it", "[Parametric]")
{
    ParametricModel model;
    json            doc = document("[" + block("f1", "new", 60., 40., 10., 0., 0., 0.) + "," + block("f2", "add", 20., 20., 10., 35., 0., 0.) + "]");
    json            cut = rod("f3", "cut", 6., 10., 5., 0., 0.);
    cut["open"]         = "both";
    cut["from"]         = { { "ref", "f1" }, { "step", true }, { "x", "c" }, { "y", "c" }, { "z", "c" } };
    doc["features"].push_back(cut);
    const json built = model.build(doc);
    CHECK_THAT(middle(built, "f3", 0), WithinAbs(5., 1e-6));
    CHECK_THAT(built["placed"]["f3"]["max"][2].get<double>(), WithinAbs(10., 1e-6)); // without what it goes on past its end
}

TEST_CASE("A thread makes a screw and the inside of a nut", "[Parametric]")
{
    ParametricModel model;
    const std::string screw = R"({"id":"f1","type":"thread","kind":"external","head":"none","p":{"d":8,"h":20,"pitch":1.25,"depth":0.75,"w":1.1}})";
    const auto        began = std::chrono::steady_clock::now();
    const json        built = model.build(document("[" + screw + "]"));
    INFO(built["errors"].dump());
    REQUIRE(built["errors"].empty());
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    CHECK(seconds < 5.);
    // Between the core and the full cylinder, and about half of the ridges.
    const double core = PI_ * 3.25 * 3.25 * 20., full = PI_ * 4. * 4. * 20.;
    CHECK(volume(built) > core + 0.3 * (full - core));
    CHECK(volume(built) < core + 0.8 * (full - core));
    CHECK_THAT(extent(body(built), 2), WithinAbs(20., 1e-3));
    CHECK_THAT(extent(body(built), 0), WithinAbs(8., 0.01));
    CHECK(its_num_open_edges(model.meshes(document("[" + screw + "]")).front().mesh.its) == 0);

    SECTION("with a head")
    {
        json headed = document("[" + screw + "]");
        headed["features"][0]["head"] = "hex";
        headed["features"][0]["p"].update(json{ { "hd", 13 }, { "hh", 5 } });
        const json b = model.build(headed);
        INFO(b["errors"].dump());
        CHECK_THAT(extent(body(b), 2), WithinAbs(25., 1e-3));
        CHECK_THAT(volume(b) - volume(built), WithinAbs(5. * 6. * 6.5 * 6.5 * std::tan(PI_ / 6.) , 1.)); // a hexagon 13 across its flats
    }
    SECTION("a wider tip makes more of the ridge")
    {
        json blunt = document("[" + screw + "]");
        blunt["features"][0]["p"]["crest"] = 0.8;
        const json b = model.build(blunt);
        INFO(b["errors"].dump());
        REQUIRE(b["errors"].empty());
        CHECK(volume(b) > volume(built) + 1.);
        blunt["features"][0]["p"]["crest"] = 1.2; // wider than the root
        CHECK(model.build(blunt)["errors"]["f1"]["err"] == "out_of_range");
    }
    SECTION("a ridge as thick as the pitch is refused")
    {
        json wide = document("[" + screw + "]");
        wide["features"][0]["p"]["w"] = 1.25;
        CHECK(model.build(wide)["errors"]["f1"]["err"] == "out_of_range");
    }
}

TEST_CASE("An internal thread is cut into any round hole", "[Parametric]")
{
    ParametricModel model;
    // A block with a hole of 6 mm through it, along z and along x.
    const std::string block = R"({"id":"f1","type":"box","p":{"l":20,"w":20,"h":10}},
        {"id":"f2","type":"cylinder","op":"cut","target":"f1","p":{"d":6,"h":30,"z":-10}})";
    const json holed = model.build(document("[" + block + "]"));
    REQUIRE(holed["errors"].empty());
    std::string wall;
    for (const json& face : body(holed)["faces"])
        if (face.contains("radius"))
            wall = face["ref"];
    REQUIRE(!wall.empty());

    const std::string tap = R"({"id":"f3","type":"tap","target":"f1","face":")" + wall +
                            R"(","p":{"d":8,"pitch":1.25,"depth":0.75,"w":1.1,"crest":0.3,"c":0.2}})";
    const json tapped = model.build(document("[" + block + "," + tap + "]"));
    INFO(tapped["errors"].dump());
    REQUIRE(tapped["errors"].empty());
    // The hole was filled and the thread cut: between the core of the nut and its outside.
    const double box = 20. * 20. * 10.;
    CHECK(volume(tapped) < box - PI_ * 3.45 * 3.45 * 10.);
    CHECK(volume(tapped) > box - PI_ * 4.2 * 4.2 * 10.);
    CHECK_THAT(extent(body(tapped), 2), WithinAbs(10., 1e-3));

    SECTION("whatever the length of the hole")
        for (const char* tall : { "8", "9", "12.5", "15" }) {
            json other = document("[" + block + "," + tap + "]");
            other["features"][0]["p"]["h"] = std::stod(tall);
            const json b = model.build(other);
            INFO(tall << ": " << b["errors"].dump());
            CHECK(b["errors"].empty());
        }

    SECTION("the outside of a cylinder is not a hole")
    {
        const std::string rod = R"({"id":"f1","type":"cylinder","p":{"d":10,"h":10}})";
        const json        built = model.build(document("[" + rod + "]"));
        std::string       side;
        for (const json& face : body(built)["faces"])
            if (face.contains("radius"))
                side = face["ref"];
        const json t = model.build(document("[" + rod + R"(,{"id":"f2","type":"tap","target":"f1","face":")" + side +
                                            R"(","p":{"d":8,"pitch":1.25,"depth":0.75,"w":1.1,"c":0.2}}])"));
        CHECK(t["errors"]["f2"]["err"] == "not_a_hole");
    }
}


TEST_CASE("An internal thread starts at the walls of a hole of any shape", "[Parametric]")
{
    ParametricModel   model;
    const std::string shape = GENERATE(R"({"id":"g","type":"gear","p":{"m":2,"n":12}})", R"({"id":"r","type":"rect","p":{"w":10,"h":10}})");
    INFO(shape);
    const std::string holed = R"({"id":"f1","type":"box","p":{"l":40,"w":40,"h":10}},
        {"id":"s","type":"sketch","plane":{"body":"f1","face":"f1.top"},"entities":[)" + shape + R"(]},
        {"id":"f3","type":"extrude","sketch":"s","op":"cut","target":"f1","dir":"down","through":true,"p":{"h":10}})";
    const json before = model.build(document("[" + holed + "]"));
    REQUIRE(before["errors"].empty());
    // A wall: halfway down, near the middle.
    std::string wall;
    for (const json& face : body(before)["faces"]) {
        const json& c = face["center"];
        if (std::abs(c[2].get<double>() - 5.) < 1. && std::hypot(c[0].get<double>(), c[1].get<double>()) < 15.)
            wall = face["ref"];
    }
    REQUIRE(!wall.empty());
    const json tapped = model.build(document("[" + holed + R"(,{"id":"f4","type":"tap","target":"f1","face":")" + wall +
                                             R"(","p":{"d":8,"pitch":1.5,"depth":0.9,"w":1.3,"crest":0.3,"c":0.2}}])"));
    INFO(tapped["errors"].dump());
    REQUIRE(tapped["errors"].empty());
    CHECK(volume(tapped) < volume(before) - 10.);
    // From where the walls come nearest: the root of the teeth, or the middle of the sides of the square.
    const double nearest = shape.find("gear") != std::string::npos ? 2. * (12. / 2. - 1.25) : 5.;
    CHECK_THAT(tapped["threads"]["f4"].get<double>(), WithinAbs(2. * (nearest + 0.9), 0.3));
}

TEST_CASE("A body is cut by several bodies that overlap each other", "[Parametric]")
{
    ParametricModel model;
    const json      built = model.build(document(R"([{"id":"f1","type":"box","p":{"l":40,"w":40,"h":10}},
        {"id":"f2","type":"cylinder","p":{"d":10,"h":30,"z":-10}},
        {"id":"f3","type":"cylinder","p":{"d":10,"h":30,"x":4,"z":-10}},
        {"id":"f4","type":"box","p":{"l":6,"w":6,"h":6,"x":2,"z":4}},
        {"id":"f5","type":"combine","target":"f1","tools":["f2","f3","f4"],"op":"cut"}])"));
    INFO(built["errors"].dump());
    REQUIRE(built["errors"].empty());
    REQUIRE(built["bodies"].size() == 1);
    // Two circles of 5 apart 4 overlap: the union is less than both and more than one.
    CHECK(volume(built) < 16000. - PI_ * 25. * 10.);
    CHECK(volume(built) > 16000. - 2. * PI_ * 25. * 10.);
}

// ---- Size and consolidation ------------------------------------------------------------------

TEST_CASE("A solid is scaled about its foot and stays where it stands", "[Parametric]")
{
    ParametricModel model;
    const json      built = model.build(document(R"([{"id":"f1","type":"box","p":{"l":40,"w":30,"h":10,"x":5,"s":200}}])"));
    CHECK_THAT(volume(built), WithinAbs(12000. * 8., 1e-2));
    CHECK_THAT(body(built)["min"][2].get<double>(), WithinAbs(0., 1e-6));
    CHECK_THAT(0.5 * (body(built)["min"][0].get<double>() + body(built)["max"][0].get<double>()), WithinAbs(5., 1e-6));
}

TEST_CASE("A mesh takes a scale along each axis", "[Parametric]")
{
    ParametricModel model;
    json            f = mesh_feature(model.meshes(document(R"([{"id":"f1","type":"box","p":{"l":40,"w":30,"h":10}}])")).front().mesh.its);
    f["id"]           = "f1";
    f["p"]["sx"]      = 50;
    f["p"]["sz"]      = 300;
    json doc          = document("[]");
    doc["features"].push_back(f);
    const json built = model.build(doc);
    CHECK_THAT(extent(body(built), 0), WithinAbs(20., 1e-2));
    CHECK_THAT(extent(body(built), 1), WithinAbs(30., 1e-2));
    CHECK_THAT(extent(body(built), 2), WithinAbs(30., 1e-2));
}

// Two blocks side by side, the second a hair higher, so that their tops are two faces with a seam between.
static const std::string WELDED = R"({"id":"f1","type":"box","p":{"l":20,"w":20,"h":10,"x":-10}},
    {"id":"f2","type":"box","op":"add","target":"f1","p":{"l":20,"w":20,"h":10.004,"x":10}})";

TEST_CASE("Consolidating a welded body leaves one face where the seam was", "[Parametric]")
{
    ParametricModel model;
    const json      seamed = model.build(document("[" + WELDED + "]"));
    REQUIRE(body(seamed)["faces"].size() > 6);
    const json joined = model.build(document("[" + WELDED + R"(,{"id":"f3","type":"consolidate","target":"f1","p":{}}])"));
    INFO(joined["errors"].dump());
    CHECK(joined["errors"].empty());
    CHECK(body(joined)["faces"].size() == 6);
    CHECK_THAT(volume(joined), WithinRel(volume(seamed), 1e-3));
    SECTION("also when the join asks for it")
    {
        std::string unified = WELDED;
        unified.replace(unified.find(R"("op":"add")"), 10, R"("op":"add","unify":true)");
        CHECK(body(model.build(document("[" + unified + "]")))["faces"].size() == 6);
    }
}

TEST_CASE("A pulled face moves up to its edges, across a seam", "[Parametric]")
{
    ParametricModel model;
    const double    before = volume(model.build(document("[" + WELDED + "]")));
    const json      built  = model.build(pulled(WELDED, "f1.top", 5., { { "moves", "face" } }));
    INFO(built["errors"].dump());
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinAbs(before + 40. * 20. * 5., 1.));
}

TEST_CASE("Of two separate walls on one plane only the pulled one moves", "[Parametric]")
{
    ParametricModel   model;
    const std::string fork = R"({"id":"f1","type":"box","p":{"l":10,"w":50,"h":10}},
        {"id":"f2","type":"box","op":"add","target":"f1","p":{"l":40,"w":10,"h":10,"x":25,"y":-20}},
        {"id":"f3","type":"box","op":"add","target":"f1","p":{"l":40,"w":10,"h":10,"x":25,"y":20}})";
    const double before = volume(model.build(document("[" + fork + "]")));
    const json   built  = model.build(pulled(fork, "f2.right", 5., { { "moves", "face" } }));
    CHECK(built["errors"].empty());
    CHECK_THAT(volume(built), WithinAbs(before + 5. * 10. * 10., 1.));
}

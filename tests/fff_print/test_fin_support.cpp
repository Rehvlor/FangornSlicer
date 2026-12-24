#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "test_helpers.hpp"

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace Slic3r;
using namespace Slic3r::Test;

namespace {

// A 10 mm column 20 mm tall under a 30 mm plate 2 mm thick: the plate overhangs 10 mm on every side at z = 20.
TriangleMesh table_mesh()
{
    TriangleMesh mesh = make_cube(10., 10., 20.);
    mesh.translate(10.f, 10.f, 0.f);
    TriangleMesh top = make_cube(30., 30., 2.);
    top.translate(0.f, 0.f, 20.f);
    mesh.merge(top);
    return mesh;
}

// An upside-down cone 20 mm wide at the top and 12 mm tall on a 3 mm column: its underside rises at 31 degrees,
// so each layer steps out only a little past the one below.
TriangleMesh inverted_cone_mesh()
{
    TriangleMesh cone = make_cone(20., 12.);
    cone.mirror_z();
    cone.translate(20.f, 20.f, 14.f);
    TriangleMesh mesh = make_cylinder(3., 3.);
    mesh.translate(20.f, 20.f, 0.f);
    mesh.merge(cone);
    return mesh;
}

// A 10 x 50 x 50 mm block tipped 45 degrees about X onto one edge: the first layer is a sliver too thin to print.
TriangleMesh block_on_edge_mesh()
{
    TriangleMesh mesh = make_cube(10., 50., 50.);
    mesh.rotate_x(float(PI / 4.));
    mesh.translate(0.f, 0.f, -float(mesh.bounding_box().min.z()));
    return mesh;
}

// A 10 x 10 mm block 40 mm tall, sheared so that one wall leans out at 75 degrees, steeper than the threshold.
TriangleMesh leaning_block_mesh()
{
    indexed_triangle_set its = make_cube(10., 10., 40.).its;
    for (stl_vertex &v : its.vertices)
        v.y() += v.z() * float(std::tan(PI / 12.));
    TriangleMesh mesh(its);
    mesh.translate(20.f, 20.f, 0.f);
    return mesh;
}

// The lowest layer on which a support island comes within `distance` mm of the object, above the first few layers.
double lowest_support_near(const Print &print, double distance)
{
    const PrintObject &object = *print.objects().front();
    for (const SupportLayer *support : object.support_layers())
        if (support->print_z > 2.)
            for (const Layer *layer : object.layers())
                if (std::abs(layer->print_z - support->print_z) < 1e-3 &&
                    !intersection_ex(support->support_islands, offset_ex(layer->lslices, scaled<float>(distance))).empty())
                    return support->print_z;
    return 0.;
}

// The layers on which a support island reaches the object, as runs of consecutive layers.
int touching_runs(const Print &print)
{
    const PrintObject &object = *print.objects().front();
    int                runs   = 0;
    bool               last   = false;
    for (const SupportLayer *support : object.support_layers()) {
        const Layer *layer = nullptr;
        for (const Layer *l : object.layers())
            if (std::abs(l->print_z - support->print_z) < 1e-3)
                layer = l;
        const bool touches = layer != nullptr && !intersection_ex(support->support_islands, offset_ex(layer->lslices, scaled<float>(0.1))).empty();
        if (touches && !last)
            ++runs;
        last = touches;
    }
    return runs;
}

DynamicPrintConfig fin_config(const char *support_type, std::initializer_list<std::pair<std::string, std::string>> extra = {})
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "enable_support",             1 },
        { "support_type",               support_type },
        { "layer_height",               0.2 },
        { "initial_layer_print_height", 0.2 },
        { "support_top_z_distance",     0.2 },
        { "fin_support_thickness",      0.8 },
        { "fin_support_spacing",        5 },
        { "fin_support_angle",          45 },
        { "fin_support_base_width",     3 },
        { "skirt_loops",                0 },
        { "brim_type",                  "no_brim" },
    });
    for (const auto &[key, value] : extra)
        config.set_deserialize_strict(key, value);
    return config;
}

const SupportLayer *support_layer_at(const Print &print, double z)
{
    for (const SupportLayer *layer : print.objects().front()->support_layers())
        if (std::abs(layer->print_z - z) < 1e-3)
            return layer;
    return nullptr;
}

double support_area_at(const Print &print, double z)
{
    const SupportLayer *layer = support_layer_at(print, z);
    double              area  = 0.;
    if (layer != nullptr)
        for (const ExPolygon &island : layer->support_islands)
            area += island.area();
    return unscale<double>(unscale<double>(area));
}

double highest_support_z(const Print &print)
{
    double z = 0.;
    for (const SupportLayer *layer : print.objects().front()->support_layers())
        if (!layer->support_fills.entities.empty())
            z = std::max(z, layer->print_z);
    return z;
}

} // namespace

TEST_CASE("Automatic fins are thin walls from the plate to a gap under the overhang", "[FinSupport]")
{
    Print print;
    init_and_process_print({ table_mesh() }, print, fin_config("fin(auto)"));

    // The plate's underside is at z = 20 and the top Z distance is 0.2: the fins end at 19.8.
    CHECK_THAT(highest_support_z(print), Catch::Matchers::WithinAbs(19.8, 1e-6));
    CHECK(support_area_at(print, 0.2) > 0.);
    // Every island under the plate is a fin 0.8 mm thick: shrinking it by more than half that leaves nothing.
    const SupportLayer *layer = support_layer_at(print, 10.);
    REQUIRE(layer != nullptr);
    REQUIRE(!layer->support_islands.empty());
    CHECK(offset_ex(layer->support_islands, -scaled<float>(0.5)).empty());
}

TEST_CASE("Fins narrow towards the wall they start from going down", "[FinSupport]")
{
    Print print;
    init_and_process_print({ table_mesh() }, print, fin_config("fin(auto)", { { "fin_support_break_points", "0" } }));

    // At 45 degrees a fin is about 8 mm long 2 mm under the 10 mm overhang and down to its 3 mm base 7 mm or more under it.
    const double high = support_area_at(print, 18.);
    const double low  = support_area_at(print, 6.);
    REQUIRE(high > 0.);
    REQUIRE(low > 0.);
    CHECK(low < 0.6 * high);
    CHECK_THAT(support_area_at(print, 6.), Catch::Matchers::WithinRel(support_area_at(print, 2.), 0.05));
}

TEST_CASE("Break points print the top of each fin as teeth", "[FinSupport]")
{
    Print solid;
    init_and_process_print({ table_mesh() }, solid, fin_config("fin(auto)", { { "fin_support_break_points", "0" } }));
    Print teeth;
    init_and_process_print({ table_mesh() }, teeth, fin_config("fin(auto)", { { "fin_support_break_points", "1" },
                                                                            { "fin_support_break_height", "0.6" },
                                                                            { "fin_support_tooth_length", "1" } }));

    // 1 mm teeth with 1 mm gaps hold about half of the top layer's fin length; under the teeth the fins are whole.
    CHECK(support_area_at(teeth, 19.8) < 0.7 * support_area_at(solid, 19.8));
    CHECK_THAT(support_area_at(teeth, 18.), Catch::Matchers::WithinRel(support_area_at(solid, 18.), 0.02));
}

TEST_CASE("Manual fins are placed only on support enforcers", "[FinSupport]")
{
    Print print;
    init_and_process_print({ table_mesh() }, print, fin_config("fin(manual)"));
    CHECK(highest_support_z(print) == 0.);
}

TEST_CASE("Fins hold a gently sloping underside", "[FinSupport]")
{
    Print print;
    // A 31 degree slope at 0.2 mm layers steps out about 0.33 mm a layer, under 0.1 mm more than a 40 degree threshold allows.
    init_and_process_print({ inverted_cone_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" } }));

    CHECK(support_area_at(print, 4.) > 0.);
    // The slope runs from z = 2 at the tip to z = 14 at the rim, and the fins follow it up.
    CHECK(highest_support_z(print) > 10.);
}

TEST_CASE("Fins hold an object that touches the plate only along an edge", "[FinSupport]")
{
    Print print;
    init_and_process_print({ block_on_edge_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" } }));

    // The block's faces rise at 45 degrees, steeper than the threshold, but its first layer cannot hold it: the fins
    // stand on the plate under it.
    CHECK(support_area_at(print, 0.2) > 0.);
}

TEST_CASE("Fins brace a leaning wall up to a share of the object's height", "[FinSupport]")
{
    Print print;
    init_and_process_print({ leaning_block_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" },
                                                                                   { "fin_support_brace_height", "30%" } }));

    // 30% of 40 mm: the braces stand from the plate to 12 mm and are widest on the plate.
    CHECK(support_area_at(print, 0.2) > support_area_at(print, 8.));
    CHECK(support_area_at(print, 8.) > 0.);
    CHECK(highest_support_z(print) < 12.);
    CHECK(highest_support_z(print) > 10.);
}

TEST_CASE("No braces at a brace height of 0%", "[FinSupport]")
{
    Print print;
    init_and_process_print({ leaning_block_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" },
                                                                                   { "fin_support_brace_height", "0%" } }));
    CHECK(highest_support_z(print) == 0.);
}

TEST_CASE("A brace touches its wall only at its pins", "[FinSupport]")
{
    Print print;
    init_and_process_print({ leaning_block_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" },
                                                                                   { "fin_support_brace_height", "30%" },
                                                                                   { "fin_support_pins", "3" } }));
    CHECK(touching_runs(print) == 3);
}

TEST_CASE("A pin is at right angles to its leaning wall", "[FinSupport]")
{
    Print print;
    init_and_process_print({ leaning_block_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" },
                                                                                   { "fin_support_brace_height", "30%" },
                                                                                   { "fin_support_pins", "1" },
                                                                                   { "support_object_xy_distance", "2" } }));
    // Over a 2 mm gap a pin square to a wall 15 degrees off the vertical rises about 0.5 mm from the brace to the wall.
    const double leaves_brace = lowest_support_near(print, 1.7);
    const double meets_wall   = lowest_support_near(print, 0.1);
    REQUIRE(leaves_brace > 0.);
    CHECK(meets_wall > leaves_brace + 0.3);
    CHECK(meets_wall < leaves_brace + 0.8);
    CHECK(touching_runs(print) == 1);
}

TEST_CASE("A brace keeps its thickness up to its top", "[FinSupport]")
{
    Print print;
    init_and_process_print({ leaning_block_mesh() }, print, fin_config("fin(auto)", { { "support_threshold_angle", "40" },
                                                                                   { "fin_support_brace_height", "30%" } }));
    const SupportLayer *layer = support_layer_at(print, highest_support_z(print));
    REQUIRE(layer != nullptr);
    REQUIRE(!layer->support_islands.empty());
    // Fins 0.8 mm thick and no narrower the other way: each island is still there after shrinking it by 0.35 mm.
    for (const ExPolygon &island : layer->support_islands)
        CHECK(!offset_ex(island, -scaled<float>(0.35)).empty());
}

TEST_CASE("The first layer under fins keeps the first layer expansion", "[FinSupport]")
{
    Print narrow;
    init_and_process_print({ leaning_block_mesh() }, narrow, fin_config("fin(auto)", { { "raft_layers", "0" },
                                                                                    { "raft_first_layer_expansion", "0" } }));
    Print wide;
    init_and_process_print({ leaning_block_mesh() }, wide, fin_config("fin(auto)", { { "raft_layers", "0" },
                                                                                  { "raft_first_layer_expansion", "2" } }));

    // 2 mm around 0.8 mm fins a few millimetres apart joins their feet into one firm pad on the plate; above the first
    // layer the fins are unchanged.
    REQUIRE(support_area_at(narrow, 0.2) > 0.);
    CHECK(support_area_at(wide, 0.2) > 2. * support_area_at(narrow, 0.2));
    CHECK_THAT(support_area_at(wide, 4.), Catch::Matchers::WithinRel(support_area_at(narrow, 4.), 0.01));
}

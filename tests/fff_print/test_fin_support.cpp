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

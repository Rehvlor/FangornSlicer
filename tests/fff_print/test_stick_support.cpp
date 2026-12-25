#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "test_helpers.hpp"

#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Support/StickSupportPoint.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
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

// The print_z of every support layer that extrudes something.
std::vector<double> extruding_support_layers(const Print &print)
{
    std::vector<double> out;
    for (const SupportLayer *layer : print.objects().front()->support_layers())
        if (!layer->support_fills.entities.empty())
            out.push_back(layer->print_z);
    return out;
}

DynamicPrintConfig stick_config(const char *support_type)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "enable_support",           1 },
        { "support_type",             support_type },
        { "layer_height",             0.2 },
        { "initial_layer_print_height", 0.2 },
        { "support_top_z_distance",   0.2 },
        { "stick_support_spacing",    5 },
        { "stick_support_root_diameter", 5 },
        { "raft_first_layer_expansion", 1 },
        { "skirt_loops",              0 },
        { "brim_type",                "no_brim" },
    });
    return config;
}

// The number of printed support islands, above the first layer, with neither support nor object right under them.
size_t floating_islands(const Print &print)
{
    const PrintObject                  &object = *print.objects().front();
    std::map<int64_t, Polygons>         support;
    for (const SupportLayer *layer : object.support_layers()) {
        // The walls of a stick are hollow; what is inside them counts as held.
        Polygons &outlines = support[int64_t(std::lround(layer->print_z * 1000.))];
        for (const ExPolygon &island : union_ex(layer->support_fills.polygons_covered_by_width()))
            outlines.emplace_back(island.contour);
    }
    size_t   floating = 0;
    Polygons below;
    for (const Layer *layer : object.layers()) {
        const Polygons &here = support[int64_t(std::lround(layer->print_z * 1000.))];
        if (layer != object.layers().front())
            for (const ExPolygon &island : union_ex(here))
                if (area(intersection_ex(ExPolygons { island }, union_ex(below))) < 0.05 * island.area())
                    ++floating;
        below = to_polygons(layer->lslices);
        append(below, here);
    }
    return floating;
}

} // namespace

TEST_CASE("Automatic stick supports stand on the plate and stop a gap under the overhang", "[StickSupport]")
{
    Print print;
    init_and_process_print({ table_mesh() }, print, stick_config("stick(auto)"));

    const std::vector<double> zs = extruding_support_layers(print);
    REQUIRE(!zs.empty());
    // The roots are printed on the first layer.
    CHECK_THAT(*std::min_element(zs.begin(), zs.end()), Catch::Matchers::WithinAbs(0.2, 1e-6));
    // The plate's underside is at z = 20 and the top Z distance is 0.2: the highest stick layer ends at 19.8.
    CHECK(*std::max_element(zs.begin(), zs.end()) <= 19.8 + 1e-6);
    CHECK(*std::max_element(zs.begin(), zs.end()) >= 19.6 - 1e-6);
}

TEST_CASE("Manual stick supports are placed only at the points the user set", "[StickSupport]")
{
    const DynamicPrintConfig config = stick_config("stick(manual)");
    Print print;
    Model model;
    init_print({ table_mesh() }, print, model, config);
    print.process();
    CHECK(extruding_support_layers(print).empty());

    // One contact under the plate, 2 mm in from a corner: 8 mm off the column, clear to the plate.
    ModelObject     *object = model.objects.front();
    const BoundingBoxf3 bbox = object->raw_mesh_bounding_box();
    object->stick_support_points = { StickSupportPoint((bbox.min + Vec3d(2., 2., 20.)).cast<float>()) };
    print.apply(model, config);
    print.process();

    const std::vector<double> zs = extruding_support_layers(print);
    REQUIRE(!zs.empty());
    CHECK(*std::max_element(zs.begin(), zs.end()) <= 19.8 + 1e-6);
    // A single stick: its first layer is its root, a 5 mm disk grown by the 1 mm first layer expansion on each side.
    const SupportLayer *first = print.objects().front()->support_layers().front();
    REQUIRE(!first->support_islands.empty());
    const double root_width = unscale<double>(get_extents(first->support_islands).size().x());
    CHECK(root_width <= 5. + 2. * 1. + 0.1);
    CHECK(root_width >= 5. - 0.1);
}

TEST_CASE("Sticks over the object stand on it, on flat, sloping and stepped ground", "[StickSupport]")
{
    // A plate held by a column over a floor that reaches past it, so that no stick finds a way to the bed.
    TriangleMesh mesh = make_cube(50., 50., 3.);
    TriangleMesh column = make_cube(6., 6., 27.);
    column.translate(12.f, 12.f, 3.f);
    TriangleMesh top = make_cube(30., 30., 2.);
    top.translate(10.f, 10.f, 30.f);
    mesh.merge(column);
    mesh.merge(top);
    const std::string ground = GENERATE("flat", "sloping", "stepped");
    CAPTURE(ground);
    if (ground == "sloping") {
        TriangleMesh sphere = make_sphere(9.);
        sphere.translate(28.f, 28.f, 4.f);
        mesh.merge(sphere);
    } else if (ground == "stepped") {
        // Narrow posts: most sticks near one pass beside its top, not over it.
        for (int i = 0; i < 3; ++i) {
            TriangleMesh post = make_cube(3., 3., 5. + 4. * i);
            post.translate(21.f + 6.3f * i, 24.f + 4.1f * i, 3.f);
            mesh.merge(post);
        }
    }

    DynamicPrintConfig config = stick_config("stick(auto)");
    config.set_deserialize_strict({ { "support_on_build_plate_only", 0 }, { "support_object_xy_distance", 0.8 },
                                    { "support_bottom_z_distance", 0.2 }, { "stick_support_branch_distance", 2 } });
    Print print;
    init_and_process_print({ mesh }, print, config);

    const std::vector<double> zs = extruding_support_layers(print);
    REQUIRE(!zs.empty());
    CHECK(*std::max_element(zs.begin(), zs.end()) >= 29.6 - 1e-6);
    CHECK(floating_islands(print) == 0);
}

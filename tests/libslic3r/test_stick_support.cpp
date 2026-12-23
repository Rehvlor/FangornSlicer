#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/Geometry.hpp"
#include "libslic3r/Support/StickSupport.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <vector>

using namespace Slic3r;

TEST_CASE("Stick contacts cover a flat underside with a ring and a grid at the set spacing", "[StickSupport]")
{
    // A 20 mm square plate whose underside floats at z = 10.
    indexed_triangle_set plate = its_make_cube(20., 20., 2.);
    its_transform(plate, Geometry::translation_transform(Vec3d(0., 0., 10.)), true);

    StickSupport::ContactSettings settings;
    settings.overhang_angle_deg = 30.;
    settings.spacing            = 5.;
    settings.min_z              = 0.2;
    const std::vector<Vec3f> contacts = StickSupport::contact_points(plate, settings);

    // Only the underside needs support; every contact sits on it.
    REQUIRE(!contacts.empty());
    for (const Vec3f &c : contacts) {
        CHECK_THAT(c.z(), Catch::Matchers::WithinAbs(10., 1e-4));
        CHECK(c.x() >= 0.f);
        CHECK(c.x() <= 20.f);
    }
    // 400 mm² at 5 mm spacing: the ring alone is about 80 mm / 5 = 16 contacts, the grid adds the inside.
    CHECK(contacts.size() >= 16);
    // No two contacts hold the same spot.
    for (size_t i = 0; i < contacts.size(); ++i)
        for (size_t j = i + 1; j < contacts.size(); ++j)
            CHECK((contacts[i] - contacts[j]).norm() >= 0.45f * 5.f - 1e-3f);
}

TEST_CASE("Stick contacts skip a part that rests on the plate", "[StickSupport]")
{
    StickSupport::ContactSettings settings;
    settings.min_z = 0.2;
    CHECK(StickSupport::contact_points(its_make_cube(20., 20., 20.), settings).empty());
}

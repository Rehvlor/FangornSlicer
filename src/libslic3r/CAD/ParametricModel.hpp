#pragma once

#include "libslic3r/TriangleMesh.hpp"

#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Slic3r {

// Builds the solids of an Object Design tab document. The document is the JSON the page edits and the
// project stores (docs/HLSD/parametrics-tab.md); nothing derived from it is kept in it. A feature
// that cannot be built reports why and is skipped, so the rest of the part is still shown.
//
// Not thread safe: one thread uses an instance at a time.
class ParametricModel
{
public:
    struct BodyMesh
    {
        std::string  id;   // id of the feature that started the body; stable across edits
        std::string  name;
        TriangleMesh mesh;
    };

    ParametricModel();
    ~ParametricModel();
    ParametricModel(const ParametricModel&)            = delete;
    ParametricModel& operator=(const ParametricModel&) = delete;

    // A mesh as the `mesh` of a feature of that type keeps it.
    static nlohmann::json mesh_data(const indexed_triangle_set& its);

    // The triangles of a `mesh` feature as it stands in the drawing. Empty when its data is damaged.
    static indexed_triangle_set feature_mesh(const nlohmann::json& feature);

    // The numbers behind every formula and the solved sketches, without building any geometry:
    // { vars: {name: {v | err, detail}}, features: {id: {p, entities, err, detail}} }.
    static nlohmann::json resolve(const nlohmann::json& document);

    // Display meshes, the references of every face and edge, the features that failed, where each
    // feature ended up and the axes it can move along, and for a pulled face where it is, how much moved
    // with it and the depths where the body behind it can be lengthened:
    // { bodies: [...], sketches: {id: {frame, curves}}, errors: {id: {err, detail}},
    //   placed: {id: {min, max, at, axes}}, pulled: {id: {at, way, distance, depth, straight}} }.
    nlohmann::json build(const nlohmann::json& document);

    // The bodies at printing quality.
    std::vector<BodyMesh> meshes(const nlohmann::json& document);

    // Exact solids. Bodies changed by a mesh modifier (twist, bend, taper) have none and are left
    // out; false when that leaves nothing or the file cannot be written.
    bool export_step(const nlohmann::json& document, const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace Slic3r


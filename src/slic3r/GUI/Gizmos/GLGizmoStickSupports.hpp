#pragma once

#include "GLGizmoBase.hpp"
#include "slic3r/GUI/GLSelectionRectangle.hpp"
#include "slic3r/GUI/MeshUtils.hpp"
#include "slic3r/GUI/SceneRaycaster.hpp"
#include "libslic3r/Config.hpp"
#include "libslic3r/ObjectID.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Support/StickSupportPoint.hpp"

#include <cereal/archives/binary.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <wx/string.h>

namespace Slic3r {
namespace GUI {

enum class SLAGizmoEventType : unsigned char;

// Places, moves and removes the contacts of stick supports on one object. A contact is drawn as a ball on the
// surface with the stick it gets running straight down to the plate.
class GLGizmoStickSupports : public GLGizmoBase
{
public:
    GLGizmoStickSupports(GLCanvas3D &parent, const std::string &icon_filename, unsigned int sprite_id);

    void data_changed(bool is_serializing) override;
    bool on_mouse(const wxMouseEvent &mouse_event) override;
    bool gizmo_event(SLAGizmoEventType action, const Vec2d &mouse_position, bool shift_down, bool alt_down, bool control_down);
    void update_model_object();

    bool is_selection_rectangle_dragging() const override { return m_selection_rectangle.is_dragging(); }
    bool wants_enter_leave_snapshots() const override { return true; }
    std::string get_gizmo_entering_text() const override { return _u8L("Entering Stick Supports"); }
    std::string get_gizmo_leaving_text() const override { return _u8L("Leaving Stick Supports"); }

    struct Entry
    {
        StickSupportPoint point;
        bool              selected { false };

        template<class Archive> void serialize(Archive &ar) { ar(point, selected); }
    };

protected:
    bool on_init() override;
    void on_render() override;
    void on_dragging(const UpdateData &data) override;
    void on_set_state() override;
    void on_set_hover_id() override
    {
        if (int(m_points.size()) <= m_hover_id)
            m_hover_id = -1;
    }
    void on_start_dragging() override;
    void on_stop_dragging() override;
    void on_render_input_window(float x, float y, float bottom_limit) override;
    std::string on_get_name() const override;
    bool on_is_activable() const override;
    bool render_follows_cursor() const override { return m_hover_point.has_value(); }
    CommonGizmosDataID on_get_requirements() const override;
    void on_load(cereal::BinaryInputArchive &ar) override;
    void on_save(cereal::BinaryOutputArchive &ar) const override;
    void on_register_raycasters_for_picking() override;
    void on_unregister_raycasters_for_picking() override;

private:
    // The point of the object's surface under the mouse, in the object's coordinates.
    std::optional<Vec3f> unproject_on_object(const Vec2d &mouse_pos);
    void render_points();
    void register_mesh_raycasters();
    void update_raycasters();
    void reload_points();
    void select_all(bool select);
    void delete_selected();
    void auto_generate();
    // The object's settings over the edited process preset.
    DynamicPrintConfig support_config() const;
    bool               uses_stick_supports() const;

    std::vector<Entry>  m_points;
    std::optional<Vec3f> m_hover_point;
    Entry               m_point_before_drag;
    ObjectID            m_loaded_object_id;
    bool                m_wait_for_up_event { false };
    EState              m_old_state { Off };

    PickingModel m_sphere;
    GLModel      m_stick;
    std::map<GLVolume *, std::shared_ptr<SceneRaycasterItem>> m_mesh_raycasters;

    GLSelectionRectangle m_selection_rectangle;
    std::vector<std::pair<wxString, wxString>> m_shortcuts;
};

} // namespace GUI
} // namespace Slic3r

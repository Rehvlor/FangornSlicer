#include "GLGizmoStickSupports.hpp"

#include "GLGizmoUtils.hpp"
#include "GLGizmosCommon.hpp"
#include "slic3r/GUI/3DScene.hpp"
#include "slic3r/GUI/Camera.hpp"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GLModel.hpp"
#include "slic3r/GUI/GLShader.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/ImGuiWrapper.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/Selection.hpp"
#include "slic3r/GUI/Shortcuts.hpp"
#include "libslic3r/Color.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Support/StickSupport.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Utils.hpp"

#include <glad/gl.h>
#include <imgui.h>

#include <algorithm>
#include <limits>

namespace Slic3r { namespace GUI {

namespace {

const ColorRGBA POINT_COLOR    { 0.75f, 0.75f, 0.75f, 1.f };
const ColorRGBA SELECTED_COLOR { 0.12f, 0.53f, 0.90f, 1.f };
const ColorRGBA HOVER_COLOR    { 0.40f, 0.80f, 1.00f, 1.f };
const ColorRGBA STICK_COLOR    { 0.60f, 0.60f, 0.60f, 0.45f };
const ColorRGBA PREVIEW_COLOR  { 0.75f, 0.75f, 0.75f, 0.5f };

const ModelVolume *model_volume_of(const GLVolume &volume)
{
    const ModelObjectPtrs &objects = wxGetApp().model().objects;
    const auto            &cid     = volume.composite_id;
    if (cid.object_id < 0 || size_t(cid.object_id) >= objects.size())
        return nullptr;
    const ModelObject *mo = objects[cid.object_id];
    return cid.volume_id < 0 || size_t(cid.volume_id) >= mo->volumes.size() ? nullptr : mo->volumes[cid.volume_id];
}

} // namespace

GLGizmoStickSupports::GLGizmoStickSupports(GLCanvas3D &parent, const std::string &icon_filename, unsigned int sprite_id)
    : GLGizmoBase(parent, icon_filename, sprite_id)
{
    GLModel::Geometry sphere = smooth_sphere(16, 1.f);
    m_sphere.mesh_raycaster  = std::make_unique<MeshRaycaster>(std::make_shared<const TriangleMesh>(sphere.get_as_indexed_triangle_set()));
    m_sphere.model.init_from(std::move(sphere));
    m_stick.init_from(smooth_cylinder(12, 1.f, 1.f));
}

bool GLGizmoStickSupports::on_init()
{
    m_shortcut = Shortcut::GizmoStickSupports;
    m_shortcuts = {
        { _L("Left mouse button"), _L("Add or Select") },
        { _L("Right mouse button"), _L("Remove") },
        { _L("Shift + Left mouse button"), _L("Select by rectangle") },
    };
    return true;
}

DynamicPrintConfig GLGizmoStickSupports::support_config() const
{
    DynamicPrintConfig cfg = wxGetApp().preset_bundle->prints.get_edited_preset().config;
    if (const ModelObject *mo = m_c->selection_info() ? m_c->selection_info()->model_object() : nullptr)
        cfg.apply(mo->config.get(), true);
    return cfg;
}

bool GLGizmoStickSupports::uses_stick_supports() const
{
    const DynamicPrintConfig cfg = support_config();
    return cfg.opt_bool("enable_support") && is_stick(cfg.opt_enum<SupportType>("support_type"));
}

void GLGizmoStickSupports::data_changed(bool is_serializing)
{
    if (!m_c->selection_info())
        return;
    if (ModelObject *mo = m_c->selection_info()->model_object()) {
        m_mesh_raycasters.clear();
        register_mesh_raycasters();
        if (m_state == On && mo->id() != m_loaded_object_id) {
            reload_points();
            m_loaded_object_id = mo->id();
        }
    }
}

void GLGizmoStickSupports::reload_points()
{
    m_points.clear();
    if (const ModelObject *mo = m_c->selection_info()->model_object())
        for (const StickSupportPoint &p : mo->stick_support_points)
            m_points.push_back({ p, false });
    update_raycasters();
}

void GLGizmoStickSupports::update_model_object()
{
    if (ModelObject *mo = m_c->selection_info() ? m_c->selection_info()->model_object() : nullptr) {
        StickSupportPoints points;
        for (const Entry &e : m_points)
            points.push_back(e.point);
        if (points != mo->stick_support_points) {
            mo->stick_support_points = std::move(points);
            wxGetApp().plater()->set_plater_dirty(true);
        }
    }
    m_parent.post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
}

void GLGizmoStickSupports::register_mesh_raycasters()
{
    const Selection &selection = m_parent.get_selection();
    for (unsigned int idx : selection.get_volume_idxs()) {
        GLVolume          *v  = const_cast<GLVolume *>(selection.get_volume(idx));
        const ModelVolume *mv = model_volume_of(*v);
        if (mv == nullptr || !mv->is_model_part() || !v->mesh_raycaster)
            continue;
        const Transform3d world = (v->get_instance_transformation() * v->get_volume_transformation()).get_matrix();
        m_mesh_raycasters[v]    = std::make_shared<SceneRaycasterItem>(-1, *v->mesh_raycaster, world);
    }
}

std::optional<Vec3f> GLGizmoStickSupports::unproject_on_object(const Vec2d &mouse_pos)
{
    const Camera        &camera   = wxGetApp().plater()->get_camera();
    const double         clp_dist = m_c->object_clipper()->get_position();
    const ClippingPlane *clp      = m_c->object_clipper()->get_clipping_plane();
    std::optional<Vec3f> out;
    double               closest = std::numeric_limits<double>::max();
    for (const auto &[volume, item] : m_mesh_raycasters) {
        Vec3f hit, normal;
        if (!item->get_raycaster()->unproject_on_mesh(mouse_pos, item->get_transform(), camera, hit, normal, clp_dist != 0. ? clp : nullptr))
            continue;
        const double distance = (camera.get_position() - item->get_transform() * hit.cast<double>()).norm();
        if (distance < closest) {
            closest = distance;
            // From the volume's coordinates into the object's, where the points are kept.
            out = (volume->get_volume_transformation().get_matrix() * hit.cast<double>()).cast<float>();
        }
    }
    return out;
}

void GLGizmoStickSupports::on_render()
{
    ModelObject     *mo        = m_c->selection_info()->model_object();
    const Selection &selection = m_parent.get_selection();
    if (m_state == On && (mo != selection.get_model()->objects[selection.get_object_idx()] ||
                          m_c->selection_info()->get_active_instance() != selection.get_instance_idx())) {
        m_parent.post_event(SimpleEvent(EVT_GLCANVAS_RESETGIZMOS));
        return;
    }
    glsafe(::glEnable(GL_BLEND));
    glsafe(::glEnable(GL_DEPTH_TEST));
    if (selection.is_from_single_instance())
        render_points();
    m_selection_rectangle.render(m_parent);
    m_c->object_clipper()->render_cut();
    glsafe(::glDisable(GL_BLEND));
}

void GLGizmoStickSupports::render_points()
{
    const auto shader = wxGetApp().get_shader("gouraud_light");
    if (shader == nullptr)
        return;
    shader->start_using();
    ScopeGuard guard([shader]() { shader->stop_using(); });

    const Selection   &selection = m_parent.get_selection();
    const GLVolume    *vol       = selection.get_volume(*selection.get_volume_idxs().begin());
    const Transform3d  instance  = vol->get_instance_transformation().get_matrix();
    const Camera      &camera    = wxGetApp().plater()->get_camera();
    const Transform3d &view      = camera.get_view_matrix();
    shader->set_uniform("projection_matrix", camera.get_projection_matrix());
    shader->set_uniform("emission_factor", 0.5f);

    const DynamicPrintConfig cfg     = support_config();
    const double             shaft_r = 0.5 * cfg.opt_float("stick_support_shaft_diameter");
    const double             ball_r  = std::max(0.5 * cfg.opt_float("stick_support_tip_diameter"), 0.4) * 1.5;

    auto render_one = [&](const Vec3f &pos, const ColorRGBA &ball_color, const ColorRGBA &stick_color, int grabber) {
        const Vec3d world = instance * pos.cast<double>();
        // The stick the contact gets: straight down to the plate, as the generator first tries.
        if (world.z() > 0.) {
            m_stick.set_color(stick_color);
            shader->set_uniform("view_model_matrix", view * Geometry::translation_transform(Vec3d(world.x(), world.y(), 0.)) *
                                                         Geometry::scale_transform(Vec3d(shaft_r, shaft_r, world.z())));
            m_stick.render();
        }
        const Transform3d ball = Geometry::translation_transform(world) * Geometry::scale_transform(Vec3d::Constant(ball_r));
        if (grabber >= 0 && size_t(grabber) < m_grabbers.size())
            m_grabbers[grabber].raycasters[0]->set_transform(ball);
        m_sphere.model.set_color(ball_color);
        shader->set_uniform("view_model_matrix", view * ball);
        m_sphere.model.render();
    };

    for (size_t i = 0; i < m_points.size(); ++i) {
        const ColorRGBA &color = int(i) == m_hover_id ? HOVER_COLOR : m_points[i].selected ? SELECTED_COLOR : POINT_COLOR;
        render_one(m_points[i].point.pos, color, STICK_COLOR, int(i));
    }
    if (m_hover_point && m_hover_id < 0)
        render_one(*m_hover_point, PREVIEW_COLOR, PREVIEW_COLOR, -1);
}

bool GLGizmoStickSupports::on_mouse(const wxMouseEvent &mouse_event)
{
    const Vec2d mouse_pos(mouse_event.GetX(), mouse_event.GetY());
    const bool  control_down = mouse_event.CmdDown();
    if (mouse_event.Moving())
        gizmo_event(SLAGizmoEventType::Moving, mouse_pos, mouse_event.ShiftDown(), mouse_event.AltDown(), false);
    if (mouse_event.LeftDown()) {
        if ((!control_down || get_hover_id() != -1) &&
            gizmo_event(SLAGizmoEventType::LeftDown, mouse_pos, mouse_event.ShiftDown(), mouse_event.AltDown(), false))
            return true;
    } else if (mouse_event.RightDown()) {
        if (!control_down && gizmo_event(SLAGizmoEventType::RightDown, mouse_pos, false, false, false))
            return true;
    } else if (mouse_event.Dragging()) {
        if (m_parent.get_move_volume_id() != -1)
            return true;
        if (!control_down && gizmo_event(SLAGizmoEventType::Dragging, mouse_pos, mouse_event.ShiftDown(), mouse_event.AltDown(), false)) {
            m_parent.set_as_dirty();
            return true;
        }
    } else if (mouse_event.LeftUp()) {
        if (gizmo_event(SLAGizmoEventType::LeftUp, mouse_pos, mouse_event.ShiftDown(), mouse_event.AltDown(), control_down) &&
            !m_parent.is_mouse_dragging())
            return true;
    }
    return use_grabbers(mouse_event);
}

bool GLGizmoStickSupports::gizmo_event(SLAGizmoEventType action, const Vec2d &mouse_position, bool shift_down, bool alt_down, bool control_down)
{
    ModelObject *mo = m_c->selection_info()->model_object();
    if (mo == nullptr)
        return false;

    switch (action) {
    case SLAGizmoEventType::Moving:
        m_hover_point = unproject_on_object(mouse_position);
        return false;
    case SLAGizmoEventType::LeftDown:
        if (shift_down || alt_down) {
            if (m_hover_id == -1)
                m_selection_rectangle.start_dragging(mouse_position, shift_down ? GLSelectionRectangle::Select : GLSelectionRectangle::Deselect);
            else
                m_points[m_hover_id].selected = !alt_down;
            return true;
        }
        // A press on a point starts moving it, which the canvas handles.
        if (m_hover_id != -1)
            return false;
        if (std::any_of(m_points.begin(), m_points.end(), [](const Entry &e) { return e.selected; })) {
            select_all(false);
            return true;
        }
        if (const std::optional<Vec3f> pos = unproject_on_object(mouse_position)) {
            Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Add stick support");
            m_points.push_back({ StickSupportPoint(*pos), false });
            update_raycasters();
            update_model_object();
            m_wait_for_up_event = true;
            m_parent.set_as_dirty();
            return true;
        }
        return false;
    case SLAGizmoEventType::LeftUp:
    case SLAGizmoEventType::ShiftUp:
    case SLAGizmoEventType::AltUp:
        if (m_selection_rectangle.is_dragging()) {
            const GLSelectionRectangle::EState state = m_selection_rectangle.get_state();
            const Transform3d instance = mo->instances[m_c->selection_info()->get_active_instance()]->get_matrix();
            std::vector<Vec3d> world;
            for (const Entry &e : m_points)
                world.push_back(instance * e.point.pos.cast<double>());
            for (unsigned int idx : m_selection_rectangle.contains(world))
                m_points[idx].selected = state != GLSelectionRectangle::Deselect;
            m_selection_rectangle.stop_dragging();
            return true;
        }
        if (action == SLAGizmoEventType::LeftUp) {
            m_wait_for_up_event = false;
            return true;
        }
        return false;
    case SLAGizmoEventType::Dragging:
        if (m_wait_for_up_event)
            return true;
        if (m_selection_rectangle.is_dragging()) {
            m_selection_rectangle.dragging(mouse_position);
            return true;
        }
        return false;
    case SLAGizmoEventType::Delete:
        delete_selected();
        return true;
    case SLAGizmoEventType::RightDown:
        if (m_hover_id == -1)
            return false;
        select_all(false);
        m_points[m_hover_id].selected = true;
        delete_selected();
        return true;
    case SLAGizmoEventType::SelectAll:
        select_all(true);
        return true;
    default:
        return false;
    }
}

void GLGizmoStickSupports::select_all(bool select)
{
    for (Entry &e : m_points)
        e.selected = select;
}

void GLGizmoStickSupports::delete_selected()
{
    if (std::none_of(m_points.begin(), m_points.end(), [](const Entry &e) { return e.selected; }))
        return;
    Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Delete stick support");
    m_points.erase(std::remove_if(m_points.begin(), m_points.end(), [](const Entry &e) { return e.selected; }), m_points.end());
    update_raycasters();
    update_model_object();
}

void GLGizmoStickSupports::auto_generate()
{
    const ModelObject *mo = m_c->selection_info()->model_object();
    if (mo == nullptr)
        return;
    const Transform3d  instance = mo->instances[m_c->selection_info()->get_active_instance()]->get_matrix();
    indexed_triangle_set its;
    for (const ModelVolume *volume : mo->volumes)
        if (volume->is_model_part()) {
            indexed_triangle_set part = volume->mesh().its;
            its_transform(part, instance * volume->get_matrix(), true);
            its_merge(its, part);
        }
    const DynamicPrintConfig     cfg = support_config();
    StickSupport::ContactSettings settings;
    const int                    angle = cfg.opt_int("support_threshold_angle");
    settings.overhang_angle_deg = angle > 0 ? angle : 30.;
    settings.spacing            = cfg.opt_float("stick_support_spacing");
    settings.min_z              = cfg.opt_float("initial_layer_print_height");

    Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Auto-generate stick supports");
    const Transform3d to_object = instance.inverse();
    const double      min_gap   = 0.45 * settings.spacing;
    for (const Vec3f &p : StickSupport::contact_points(its, settings)) {
        const Vec3f pos = (to_object * p.cast<double>()).cast<float>();
        // Keep the user's own points: a generated one next to one of them is dropped.
        if (std::none_of(m_points.begin(), m_points.end(),
                         [&](const Entry &e) { return ((instance * e.point.pos.cast<double>()) - p.cast<double>()).norm() < min_gap; }))
            m_points.push_back({ StickSupportPoint(pos), false });
    }
    update_raycasters();
    update_model_object();
}

void GLGizmoStickSupports::on_dragging(const UpdateData &data)
{
    if (m_hover_id == -1)
        return;
    if (const std::optional<Vec3f> pos = unproject_on_object(data.mouse_pos.cast<double>()))
        m_points[m_hover_id].point.pos = *pos;
}

void GLGizmoStickSupports::on_start_dragging()
{
    if (m_hover_id != -1) {
        select_all(false);
        m_points[m_hover_id].selected = true;
        m_point_before_drag           = m_points[m_hover_id];
    } else
        m_point_before_drag = Entry();
}

void GLGizmoStickSupports::on_stop_dragging()
{
    if (m_hover_id != -1 && m_point_before_drag.point.pos != m_points[m_hover_id].point.pos) {
        const Entry moved   = m_points[m_hover_id];
        m_points[m_hover_id] = m_point_before_drag;
        Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Move stick support");
        m_points[m_hover_id] = moved;
        update_model_object();
    }
    m_point_before_drag = Entry();
}

void GLGizmoStickSupports::on_set_state()
{
    if (m_state == m_old_state)
        return;
    if (m_state == On && m_old_state != On) {
        wxGetApp().plater()->enter_gizmos_stack();
        if (const ModelObject *mo = m_c->selection_info() ? m_c->selection_info()->model_object() : nullptr) {
            reload_points();
            m_loaded_object_id = mo->id();
        }
    }
    if (m_state == Off && m_old_state != Off) {
        Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Stick supports edit");
        update_model_object();
        wxGetApp().plater()->leave_gizmos_stack();
        m_hover_point.reset();
    }
    m_old_state = m_state;
}

void GLGizmoStickSupports::on_render_input_window(float x, float y, float bottom_limit)
{
    ModelObject *mo = m_c->selection_info()->model_object();
    if (mo == nullptr)
        return;

    const float win_h = ImGui::GetWindowHeight();
    GizmoImguiSetNextWIndowPos(x, std::min(y, bottom_limit - win_h), ImGuiCond_Always, 0.0f, 0.0f);
    const float scale = m_parent.get_scale();
    ImGuiWrapper::push_toolbar_style(scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 4.0f * scale));
    GizmoImguiBegin(get_name(), ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar);

    const int count = int(m_points.size());
    m_imgui->text(wxString::Format(_L_PLURAL("%d stick placed by hand", "%d sticks placed by hand", count), count));
    ImGui::Separator();

    if (m_imgui->button(_L("Auto-generate"), _L("Place contacts on the overhangs, with the stick support spacing and the support threshold angle")))
        auto_generate();
    ImGui::SameLine();
    const bool any_selected = std::any_of(m_points.begin(), m_points.end(), [](const Entry &e) { return e.selected; });
    m_imgui->disabled_begin(!any_selected);
    if (m_imgui->button(_L("Remove selected")))
        delete_selected();
    m_imgui->disabled_end();
    ImGui::SameLine();
    m_imgui->disabled_begin(m_points.empty());
    if (m_imgui->button(_L("Remove all"))) {
        select_all(true);
        delete_selected();
    }
    m_imgui->disabled_end();

    ImGui::Separator();
    GLGizmoUtils::render_tooltip_button(m_imgui, m_parent, m_shortcuts, x, y);
    ImGui::SameLine();
    GLGizmoUtils::begin_right_aligned_buttons({ _L("Done") });
    if (m_imgui->button(_L("Done")))
        m_parent.reset_all_gizmos();

    if (!uses_stick_supports()) {
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGuiWrapper::COL_WARNING);
        m_imgui->text_wrapped(_L("Warning: this object does not use stick supports, the sticks will not be printed."), ImGui::GetContentRegionAvail().x);
        ImGui::PopStyleColor(1);
        if (m_imgui->button(_L("Use stick supports for this object"))) {
            DynamicPrintConfig cfg = mo->config.get();
            cfg.set_key_value("enable_support", new ConfigOptionBool(true));
            cfg.set_key_value("support_type", new ConfigOptionEnum<SupportType>(stStick));
            mo->config.assign_config(cfg);
            wxGetApp().obj_list()->update_and_show_object_settings_item();
            update_model_object();
        }
    }

    GizmoImguiEnd();
    ImGui::PopStyleVar(1);
    ImGuiWrapper::pop_toolbar_style();
}

bool GLGizmoStickSupports::on_is_activable() const
{
    return m_parent.get_selection().is_single_full_instance();
}

std::string GLGizmoStickSupports::on_get_name() const
{
    if (!on_is_activable() && m_state == EState::Off)
        return _u8L("Stick Supports") + ":\n" + _u8L("Please select single object.");
    return _u8L("Stick Supports");
}

CommonGizmosDataID GLGizmoStickSupports::on_get_requirements() const
{
    return CommonGizmosDataID(int(CommonGizmosDataID::SelectionInfo) | int(CommonGizmosDataID::InstancesHider) |
                              int(CommonGizmosDataID::Raycaster) | int(CommonGizmosDataID::ObjectClipper));
}

void GLGizmoStickSupports::on_load(cereal::BinaryInputArchive &ar)
{
    ar(m_points);
    update_raycasters();
}

void GLGizmoStickSupports::on_save(cereal::BinaryOutputArchive &ar) const { ar(m_points); }

void GLGizmoStickSupports::on_register_raycasters_for_picking() { update_raycasters(); }

void GLGizmoStickSupports::on_unregister_raycasters_for_picking()
{
    m_parent.remove_raycasters_for_picking(SceneRaycaster::EType::Gizmo);
    m_grabbers.clear();
}

void GLGizmoStickSupports::update_raycasters()
{
    if (m_points.size() < m_grabbers.size()) {
        for (auto it = m_grabbers.begin() + m_points.size(); it != m_grabbers.end(); ++it)
            if (it->picking_id >= 0)
                it->unregister_raycasters_for_picking();
        m_grabbers.erase(m_grabbers.begin() + m_points.size(), m_grabbers.end());
    }
    while (m_grabbers.size() < m_points.size()) {
        const auto id = m_grabbers.size();
        auto      &g  = m_grabbers.emplace_back();
        g.register_raycasters_for_picking(id);
        g.raycasters[0] = m_parent.add_raycaster_for_picking(SceneRaycaster::EType::Gizmo, id, *m_sphere.mesh_raycaster, Transform3d::Identity());
    }
}

}} // namespace Slic3r::GUI

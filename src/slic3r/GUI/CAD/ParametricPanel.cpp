#include "ParametricPanel.hpp"
#include "FangornCadLink.hpp"

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/BuildVolume.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/MeshRepair.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/ObjectID.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/QuadricEdgeCollapse.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleSelector.hpp"

#include "slic3r/GUI/GUI.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/format.hpp"
#include "slic3r/GUI/MainFrame.hpp"
#include "slic3r/GUI/MsgDialog.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/Plater.hpp"

#include <wx/base64.h>
#include <wx/button.h>
#include <wx/filename.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/utils.h>

#include <boost/log/trivial.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <fstream>
#include <string>
#endif
#ifdef __WXGTK__
#include <gtk/gtk.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif
#endif

using json = nlohmann::json;

namespace Slic3r { namespace GUI {

static std::string text_of(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

static json value_of(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() ? *it : json();
}

// Wayland lets a window come forward only with an activation token from the program the user is in, so the
// messages that bring the other program's window to the front carry one. Empty where none is needed.
static std::string activation_token()
{
    std::string token;
#ifdef GDK_WINDOWING_WAYLAND
    GdkDisplay* display = gdk_display_get_default();
    if (GDK_IS_WAYLAND_DISPLAY(display)) {
        GdkAppLaunchContext* context = gdk_display_get_app_launch_context(display);
        // GIO refuses to give a token for no program.
        if (GAppInfo* program = g_app_info_create_from_commandline("fangorn-cad-design", nullptr, G_APP_INFO_CREATE_SUPPORTS_STARTUP_NOTIFICATION, nullptr)) {
            if (char* id = g_app_launch_context_get_startup_notify_id(G_APP_LAUNCH_CONTEXT(context), program, nullptr)) {
                token = id;
                g_free(id);
            }
            g_object_unref(program);
        }
        g_object_unref(context);
    }
#endif
    return token;
}

// The next Raise() of a window of this program uses `token`.
static void use_activation_token([[maybe_unused]] const std::string& token)
{
#ifdef GDK_WINDOWING_WAYLAND
    GdkDisplay* display = gdk_display_get_default();
    if (!token.empty() && GDK_IS_WAYLAND_DISPLAY(display))
        gdk_wayland_display_set_startup_notification_id(display, token.c_str());
#endif
}

// ---- The link ---------------------------------------------------------------------------------

// A mesh as the link carries it: { v: base64 of float32 x y z, f: base64 of int32 a b c }.
static json encode_mesh(const indexed_triangle_set& its)
{
    static_assert(sizeof(stl_vertex) == 12 && sizeof(stl_triangle_vertex_indices) == 12, "packed vectors");
    return { { "v", into_u8(wxBase64Encode(its.vertices.data(), its.vertices.size() * sizeof(stl_vertex))) },
             { "f", into_u8(wxBase64Encode(its.indices.data(), its.indices.size() * sizeof(stl_triangle_vertex_indices))) } };
}

static indexed_triangle_set decode_mesh(const json& j)
{
    indexed_triangle_set its;
    const std::string v = text_of(j, "v"), f = text_of(j, "f");
    const wxMemoryBuffer vertices = wxBase64Decode(from_u8(v)), indices = wxBase64Decode(from_u8(f));
    its.vertices.resize(vertices.GetDataLen() / sizeof(stl_vertex));
    its.indices.resize(indices.GetDataLen() / sizeof(stl_triangle_vertex_indices));
    std::memcpy(static_cast<void*>(its.vertices.data()), vertices.GetData(), its.vertices.size() * sizeof(stl_vertex));
    std::memcpy(static_cast<void*>(its.indices.data()), indices.GetData(), its.indices.size() * sizeof(stl_triangle_vertex_indices));
    for (const stl_triangle_vertex_indices& t : its.indices)
        for (int i = 0; i < 3; ++i)
            if (t[i] < 0 || size_t(t[i]) >= its.vertices.size())
                return {};
    return its;
}

// ---- Panel ------------------------------------------------------------------------------------

wxString ParametricPanel::program_path()
{
#ifdef _WIN32
    // Its installer writes where it is, for the user or for all users.
    for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE }) {
        wchar_t path[MAX_PATH];
        DWORD   size = sizeof(path);
        if (RegGetValueW(root, L"Software\\Fangorn\\CAD Design", L"InstallPath", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS) {
            const wxString program = wxString(path) + "\\FangornCAD.exe";
            if (wxFileName::FileExists(program))
                return program;
        }
    }
#else
    // There is no installer: the program writes where it is each time it starts on its own.
#ifdef __APPLE__
    const wxString folder = wxGetHomeDir() + "/Library/Application Support/Fangorn";
#else
    wxString config;
    if (!wxGetEnv("XDG_CONFIG_HOME", &config) || config.empty())
        config = wxGetHomeDir() + "/.config";
    const wxString folder = config + "/Fangorn";
#endif
    std::ifstream written(into_u8(folder + "/cad-design.path"));
    std::string   path;
    if (std::getline(written, path) && wxFileName::IsFileExecutable(from_u8(path)))
        return from_u8(path);
#ifdef __APPLE__
    for (const wxString& applications : { wxString("/Applications"), wxGetHomeDir() + "/Applications" })
        if (const wxString program = applications + "/Fangorn CAD Design.app/Contents/MacOS/Fangorn CAD Design"; wxFileName::IsFileExecutable(program))
            return program;
#endif
#endif
    return {};
}

ParametricPanel::ParametricPanel(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxCLIP_CHILDREN)
{
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    m_note      = new wxStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxALIGN_CENTRE_HORIZONTAL);
    m_restart   = new wxButton(this, wxID_ANY, _L("Open Fangorn CAD Design again"));
    m_restart->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (m_link)
            show_own_window();
        else
            start();
    });
    sizer->AddStretchSpacer();
    sizer->Add(m_note, wxSizerFlags().Center().Border(wxALL, FromDIP(10)));
    sizer->Add(m_restart, wxSizerFlags().Center());
    sizer->AddStretchSpacer();
    SetSizer(sizer);
    m_restart->Hide();
    Bind(wxEVT_SIZE, &ParametricPanel::on_size, this);
}

ParametricPanel::~ParametricPanel()
{
    m_alive.reset();
    shutdown();
}

void ParametricPanel::shutdown() { m_link.reset(); }

bool ParametricPanel::Show(bool show)
{
    const bool changed = wxPanel::Show(show);
    if (show) {
        if (!m_link)
            start();
        else
            show_own_window();
        sync_project();
        fit_child();
    }
    return changed;
}

// Starts the program in the panel. It is started the first time the tab is shown, not with the application.
void ParametricPanel::start()
{
    m_link.reset();
    m_child = nullptr;
    m_ready = false;
    m_restart->Hide();
    m_restart->SetLabel(_L("Open Fangorn CAD Design again"));
    m_note->SetLabel(_L("Opening Fangorn CAD Design…"));
    m_note->Show();
    Layout();
    const wxString program = program_path();
    auto           link    = std::make_unique<FangornCadLink>();
    // The messages are handled after the link and the panel may be gone.
    const std::weak_ptr<int> alive   = m_alive;
    FangornCadLink*          current = link.get();
    const bool               started = !program.empty() &&
                         link->start(into_u8(program), GetHandle(),
                                     [this, alive, current](json message) {
                                         wxGetApp().CallAfter([this, alive, current, message] {
                                             if (!alive.expired() && m_link.get() == current)
                                                 handle(message);
                                         });
                                     },
                                     [this, alive, current] {
                                         wxGetApp().CallAfter([this, alive, current] {
                                             if (!alive.expired() && m_link.get() == current)
                                                 ended();
                                         });
                                     });
    if (!started) {
        m_note->SetLabel(_L("Fangorn CAD Design could not be opened. Reinstall it and try again."));
        m_restart->Show();
        Layout();
        return;
    }
    m_link = std::move(link);
}

// The program closed or failed: the panel offers to open it again. The drawing is kept in the project.
void ParametricPanel::ended()
{
    m_link.reset();
    m_child = nullptr;
    m_ready = false;
    m_note->SetLabel(_L("Fangorn CAD Design was closed. The drawing is kept in the project."));
    m_restart->SetLabel(_L("Open Fangorn CAD Design again"));
    m_note->Show();
    m_restart->Show();
    Layout();
}

// Where the program could not make its window a child of the panel, it is brought to the front instead.
void ParametricPanel::show_own_window()
{
    if (!m_ready || m_child != nullptr)
        return;
    json message = { { "command", "show" } };
    if (std::string token = activation_token(); !token.empty())
        message["activation"] = std::move(token);
    m_link->send(message);
}

void ParametricPanel::on_size(wxSizeEvent& event)
{
    event.Skip();
    fit_child();
}

void ParametricPanel::fit_child()
{
#ifdef _WIN32
    if (m_child != nullptr) {
        const wxSize size = GetClientSize();
        SetWindowPos(static_cast<HWND>(m_child), nullptr, 0, 0, size.x, size.y, SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
}

void ParametricPanel::post(json message)
{
    if (m_link && m_ready)
        m_link->send(message);
    else
        m_waiting.push_back(std::move(message));
}

void ParametricPanel::handle(const json& message)
{
    const std::string command = text_of(message, "command");
    if (command == "ready") {
        m_child = reinterpret_cast<void*>(uintptr_t(message.value("window", uint64_t(0))));
        m_ready = true;
        if (m_child == nullptr) {
            m_note->SetLabel(_L("Fangorn CAD Design is open in its own window, connected to this project."));
            m_restart->SetLabel(_L("Show Fangorn CAD Design"));
        }
        m_note->Show(m_child == nullptr);
        m_restart->Show(m_child == nullptr);
        Layout();
        fit_child();
        m_shown.clear(); // the program starts empty
        send_project();
        for (json& waiting : std::exchange(m_waiting, {}))
            m_link->send(waiting);
    } else if (command == "store")
        store(message);
    else if (command == "commit") {
        std::vector<Body> bodies;
        for (const json& b : value_of(message, "bodies"))
            if (indexed_triangle_set its = decode_mesh(value_of(b, "mesh")); !its.empty())
                bodies.push_back({ text_of(b, "id"), text_of(b, "name"), TriangleMesh(std::move(its)) });
        use_activation_token(text_of(message, "activation"));
        put_on_plate(value_of(message, "doc"), std::move(bodies));
    } else if (command == "taken") {
        const std::string key    = text_of(message, "drawing") + "/" + text_of(message, "body");
        ModelObject*      object = nullptr;
        const size_t      id     = message.value("object", size_t(0));
        for (ModelObject* o : wxGetApp().plater()->model().objects)
            if (o->id().id == id)
                object = o;
        if (object != nullptr) {
            const ModelVolume* part = nullptr;
            for (const ModelVolume* v : object->volumes)
                if (v->is_model_part())
                    part = part == nullptr ? v : nullptr;
            if (part != nullptr) {
                m_objects[key] = object->id();
                m_taken[key]   = { part->mesh_ptr(), object->instances.front()->get_matrix_no_offset() * part->get_matrix_no_offset() };
            }
        }
    } else if (command == "save_project") {
        // The plater forgets the mark when its own undo returns to the saved state.
        Plater* plater = wxGetApp().plater();
        if (wxGetApp().mainframe->can_save_as() && (plater->is_project_dirty() || !plater->up_to_date(false, false)))
            plater->save_project();
    }
}

// ---- Project ---------------------------------------------------------------------------------

void ParametricPanel::sync_project()
{
    if (m_ready && wxGetApp().plater() != nullptr && wxGetApp().plater()->model().parametric_recipe != m_shown)
        send_project();
}

void ParametricPanel::send_project()
{
    const Plater* plater = wxGetApp().plater();
    if (plater == nullptr)
        return;
    m_shown = plater->model().parametric_recipe;
    m_objects.clear();
    m_taken.clear();
    json document = m_shown.empty() ? json() : json::parse(m_shown, nullptr, false);
    if (document.is_discarded())
        document = nullptr;
    const Vec2d bed = plater->build_volume().bounding_volume2d().size();
    post({ { "command", "project" }, { "generation", ++m_generation }, { "doc", std::move(document) }, { "bed", { { "w", bed.x() }, { "d", bed.y() } } } });
}

void ParametricPanel::store(const json& message)
{
    if (message.value("generation", -1) != m_generation)
        return;
    const json  document = value_of(message, "doc");
    std::string recipe   = document.is_object() ? document.dump(-1, ' ', false, json::error_handler_t::replace) : std::string();
    if (recipe == m_shown)
        return;
    m_shown                                        = recipe;
    wxGetApp().plater()->model().parametric_recipe = std::move(recipe);
    // The drawing is not part of the plater's undo stack, so the project is marked by hand: for the
    // backup and the question on closing, and for Save and the title.
    Slic3r::put_other_changes();
    wxGetApp().plater()->set_plater_dirty(true);
    wxGetApp().plater()->update_title_dirty_status();
}

// ---- Plate -----------------------------------------------------------------------------------

// The object a body was sent to before: known by id in this session, by the link to the body it keeps in
// the project (`link`, "<drawing>/<body>"), and else by the name written in the drawing. A link or a name
// that fits more than one object fits none.
static ModelObject* object_of(Model& model, const ObjectID& id, const std::string& link, const std::string& name)
{
    for (ModelObject* object : model.objects)
        if (id.valid() && object->id() == id)
            return object;
    if (id.valid())
        return nullptr;
    ModelObject* found = nullptr;
    if (!link.empty()) {
        for (ModelObject* object : model.objects)
            if (object->parametric_link == link) {
                if (found != nullptr)
                    return nullptr;
                found = object;
            }
        if (found != nullptr)
            return found;
    }
    if (name.empty())
        return nullptr;
    for (ModelObject* object : model.objects)
        if (object->name == name) {
            if (found != nullptr)
                return nullptr;
            found = object;
        }
    return found;
}

// The one part of the object, next to any modifiers and supports the user added. Null when the
// object was cut or merged with others, and so is no longer the body alone.
static ModelVolume* only_part(ModelObject* object)
{
    ModelVolume* part = nullptr;
    if (object != nullptr)
        for (ModelVolume* volume : object->volumes)
            if (volume->is_model_part()) {
                if (part != nullptr)
                    return nullptr;
                part = volume;
            }
    return part;
}

// Rotation, scale and mirror of the part on the plate.
static Transform3d shape_matrix(const ModelObject& object, const ModelVolume& part)
{
    return object.instances.front()->get_matrix_no_offset() * part.get_matrix_no_offset();
}

// Where the origin of the drawing goes on the current plate, so that new bodies keep the places they
// were drawn at: the middle of the plate or, if objects are there, the first side of them with room.
static Vec2d place_for(const BoundingBoxf& bodies, const Model& model, const BoundingBoxf3& plate3)
{
    constexpr double gap = 5.;
    const BoundingBoxf        plate(to_2d(plate3.min), to_2d(plate3.max));
    const Vec2d               middle = plate.center();
    std::vector<BoundingBoxf> taken;
    BoundingBoxf              all;
    for (const ModelObject* object : model.objects) {
        const BoundingBoxf3 box3 = object->bounding_box_exact();
        const BoundingBoxf  box(to_2d(box3.min), to_2d(box3.max));
        if (box.overlap(plate)) {
            taken.push_back(box);
            all.merge(box);
        }
    }
    auto is_free = [&](const Vec2d& at) {
        const BoundingBoxf there(bodies.min + at, bodies.max + at);
        return std::none_of(taken.begin(), taken.end(), [&there](const BoundingBoxf& box) { return box.overlap(there); });
    };
    if (taken.empty() || is_free(middle))
        return middle;
    const Vec2d right(all.max.x() + gap - bodies.min.x(), middle.y()), left(all.min.x() - gap - bodies.max.x(), middle.y());
    const Vec2d back(middle.x(), all.max.y() + gap - bodies.min.y()), front(middle.x(), all.min.y() - gap - bodies.max.y());
    for (const Vec2d& at : { right, left, back, front })
        if (plate.contains(Vec2d(bodies.min + at)) && plate.contains(Vec2d(bodies.max + at)))
            return at;
    return right;
}

// Keeps of the rotation and scale only what came after the object was taken, as the shape in the
// drawing has the rest.
static void drop_taken_matrix(ModelObject& object, ModelVolume& part, const Transform3d& taken)
{
    const Transform3d later(shape_matrix(object, part) * taken.inverse());
    ModelInstance& instance = *object.instances.front();
    const Vec3d    center   = object.instance_bounding_box(0).center();
    part.set_transformation(Geometry::Transformation());
    part.text_configuration.reset();
    part.emboss_shape.reset();
    instance.set_transformation(Geometry::Transformation(later.isApprox(Transform3d::Identity(), 1e-6) ? Transform3d::Identity() : later));
    instance.set_offset(center);
    object.invalidate_bounding_box();
}

void ParametricPanel::put_on_plate(const json& document, std::vector<Body> bodies)
{
    const std::string drawing = text_of(document, "uid");
    const json        known   = value_of(document, "plate");
    if (bodies.empty()) {
        post({ { "command", "message" }, { "text", _u8L("There is no solid to send.") }, { "error", true } });
        return;
    }
    Plater*              plater = wxGetApp().plater();
    Model&               model  = plater->model();
    Plater::TakeSnapshot snapshot(plater, "Send parametric solids to plate");

    auto sent_before = [&](const Body& body) {
        ModelObject* object = object_of(model, m_objects[drawing + "/" + body.id], drawing + "/" + body.id, known.is_object() ? text_of(known, body.id.c_str()) : std::string());
        return only_part(object) != nullptr ? object : nullptr;
    };
    BoundingBoxf fresh;
    for (const Body& body : bodies)
        if (sent_before(body) == nullptr) {
            const BoundingBoxf3 box = body.mesh.bounding_box();
            fresh.merge(BoundingBoxf(to_2d(box.min), to_2d(box.max)));
        }
    const Vec2d shift = fresh.defined ? place_for(fresh, model, plater->get_partplate_list().get_curr_plate()->get_build_volume()) : Vec2d::Zero();

    json names = json::object();
    for (Body& body : bodies) {
        ObjectID&    id     = m_objects[drawing + "/" + body.id];
        ModelObject* object = sent_before(body);
        ModelVolume* part   = only_part(object);
        if (part == nullptr) {
            body.mesh.translate(float(shift.x()), float(shift.y()), 0.f);
            wxGetApp().obj_list()->load_mesh_object(body.mesh, from_u8(body.name), false);
            object = model.objects.back();
        } else {
            const int  index         = int(std::find(model.objects.begin(), model.objects.end(), object) - model.objects.begin());
            const bool keep_painting = wxGetApp().app_config->get_bool("keep_painting");
            if (!keep_painting)
                plater->clear_before_change_mesh(index);
            // Compared by content, as undo on the plate brings the taken mesh back.
            const auto taken  = m_taken.find(drawing + "/" + body.id);
            const bool as_was = taken != m_taken.end() && part->mesh().its.vertices == taken->second.mesh->its.vertices &&
                                part->mesh().its.indices == taken->second.mesh->its.indices;
            std::optional<TriangleSelector::SavedPainting> painting;
            // Painting is found again by position, which a dropped rotation or scale changes.
            if (keep_painting && (!as_was || taken->second.matrix.isApprox(Transform3d::Identity(), 1e-6)))
                painting = part->save_painting();
            if (as_was)
                drop_taken_matrix(*object, *part, taken->second.matrix);
            // A volume keeps its mesh centred on its own origin.
            TriangleMesh mesh = std::move(body.mesh);
            mesh.translate(-mesh.bounding_box().center().cast<float>());
            part->set_mesh(std::move(mesh));
            part->restore_painting(painting);
            part->calculate_convex_hull();
            part->invalidate_convex_hull_2d();
            part->set_new_unique_id();
            object->invalidate_bounding_box();
            object->ensure_on_bed();
            plater->changed_mesh(index);
            wxGetApp().obj_list()->update_item_error_icon(index, -1);
        }
        id                      = object->id();
        names[body.id]          = object->name;
        object->parametric_link = drawing + "/" + body.id;
    }
    // The drawing as it made these objects, to edit them in it again even after another drawing was started.
    if (!drawing.empty()) {
        json sent     = document;
        json& plate   = sent["plate"];
        if (!plate.is_object())
            plate = json::object();
        plate.update(names);
        model.parametric_sent[drawing] = sent.dump(-1, ' ', false, json::error_handler_t::replace);
    }
    post({ { "command", "committed" }, { "generation", m_generation }, { "plate", std::move(names) } });
    wxGetApp().mainframe->select_tab(wxString(TAB_ID_PREPARE));
    if (m_child == nullptr)
        wxGetApp().mainframe->Raise(); // from behind the program's own window
}

// An object on its way to the drawing: its mesh, turned as on the plate, and its volumes when it has several.
struct Prepared
{
    std::string name;
    TriangleMesh mesh;
    struct Volume { std::string name; indexed_triangle_set mesh; bool cut; };
    std::vector<Volume> volumes;
    Vec3d               origin;  // where the middle of its foot is, on the plate
    bool                single;  // one part, so that sending it back changes it in place
    bool                open;    // its surface was repaired
    size_t              id{ 0 }; // of the object on the plate, if it is one
};

// The mesh of an instance of an object, or nothing if it encloses no volume. Taking it apart into holes and
// parts is for the program.
static std::optional<Prepared> prepare(const ModelObject& object, const ModelInstance& instance)
{
    Prepared           out;
    const ModelVolume* part = only_part(const_cast<ModelObject*>(&object));
    out.single = part != nullptr && std::none_of(object.volumes.begin(), object.volumes.end(), [](const ModelVolume* v) { return v->is_negative_volume(); });
    out.name   = object.name;
    TriangleMesh& mesh = out.mesh;
    if (out.single) {
        mesh = part->mesh();
        mesh.transform(part->get_matrix(), true);
    } else
        mesh = Plater::combine_mesh_fff(object, -2); // -1 would add every instance, each in its place
    mesh.transform(instance.get_matrix_no_offset(), true);
    // Only the copy is repaired: the object changes when the drawing is sent back.
    out.open    = its_num_open_edges(mesh.its) > 0;
    auto closed = [](TriangleMesh& m) { return !m.empty() && (its_num_open_edges(m.its) == 0 || (repair_mesh(m) && its_num_open_edges(m.its) == 0)); };
    if (!closed(mesh))
        return std::nullopt;
    if (!out.single)
        for (const ModelVolume* volume : object.volumes) {
            if (!volume->is_model_part() && !volume->is_negative_volume())
                continue;
            TriangleMesh piece = volume->mesh();
            piece.transform(instance.get_matrix_no_offset() * volume->get_matrix(), true);
            if (!closed(piece)) {
                out.volumes.clear();
                break;
            }
            out.volumes.push_back({ volume->name, std::move(piece.its), volume->is_negative_volume() });
        }
    const BoundingBoxf3 box = mesh.bounding_box();
    out.origin = Vec3d(box.center().x(), box.center().y(), box.min.z()) + instance.get_offset();
    return out;
}

// Asks whether to simplify the objects, then gives them to the program, each to become a body of its own where
// it was on the plate. `append` adds them to the drawing instead of starting a new one.
void ParametricPanel::send_objects(std::vector<Prepared> objects, bool append)
{
    if (objects.empty())
        return;
    // Every triangle that is not part of a flat area becomes a face, at about a second per thousand.
    constexpr uint32_t MANY  = 10000;
    size_t             count = 0;
    for (const Prepared& o : objects)
        count += o.mesh.its.indices.size();
    if (count > MANY) {
        MessageDialog dialog(wxGetApp().plater(), format_wxstr(_L("Triangles in this object: %1%. With more than %2%, each step in the drawing may take long.\n\n"
                                                                  "Simplify the copy in the drawing? The object on the plate changes only when you send the drawing back."),
                                                               count, MANY),
                             "Fangorn CAD Design", wxYES_NO | wxCANCEL | wxICON_QUESTION);
        const int answer = dialog.ShowModal();
        if (answer != wxID_YES && answer != wxID_NO)
            return;
        if (answer == wxID_YES) {
            auto simplify = [](const indexed_triangle_set& from, uint32_t triangles) {
                indexed_triangle_set its = from;
                its_quadric_edge_collapse(its, triangles);
                TriangleMesh simple(std::move(its));
                const bool   closed = !simple.empty() && (its_num_open_edges(simple.its) == 0 || (repair_mesh(simple) && its_num_open_edges(simple.its) == 0));
                return closed ? std::move(simple.its) : from;
            };
            // Each in proportion, but none down to nothing.
            for (Prepared& o : objects) {
                const size_t own = o.mesh.its.indices.size();
                if (own > 200)
                    o.mesh = TriangleMesh(simplify(o.mesh.its, uint32_t(std::max<size_t>(200, own * MANY / count))));
                for (Prepared::Volume& v : o.volumes)
                    if (const size_t n = v.mesh.indices.size(); n > 200)
                        v.mesh = simplify(v.mesh, uint32_t(std::max<size_t>(200, n * MANY / count)));
            }
        }
    }

    json list = json::array();
    bool open = false;
    for (Prepared& o : objects) {
        open |= o.open;
        const BoundingBoxf3 box = o.mesh.bounding_box();
        const Vec3d         foot(box.center().x(), box.center().y(), box.min.z());
        o.mesh.translate(-foot.cast<float>());
        json volumes = json::array();
        for (Prepared::Volume& v : o.volumes) {
            its_translate(v.mesh, Vec3f(-foot.cast<float>()));
            volumes.push_back({ { "name", v.name }, { "mesh", encode_mesh(v.mesh) }, { "cut", v.cut } });
        }
        json entry = { { "name", o.name }, { "mesh", encode_mesh(o.mesh.its) }, { "at", { o.origin.x(), o.origin.y(), o.origin.z() } } };
        if (!volumes.empty())
            entry["volumes"] = std::move(volumes);
        if (o.id != 0)
            entry["object"] = o.id; // sending back changes it in place
        list.push_back(std::move(entry));
    }
    json message = { { "command", "take" }, { "objects", std::move(list) }, { "append", append } };
    if (open)
        message["notice"] = _u8L("The surface of this object was not closed. The copy in the drawing was repaired.");
    show_on_page(std::move(message));
}

void ParametricPanel::show_on_page(json message)
{
    wxGetApp().mainframe->select_tab(wxString(TAB_ID_PARAMETRIC));
    ParametricPanel* panel = if_built();
    if (panel == nullptr)
        return;
    panel->sync_project();
    panel->post(std::move(message));
}

// The objects that enclose no volume are left out, and named.
static void report_left_out(const std::vector<std::string>& names)
{
    if (names.empty())
        return;
    std::string list;
    for (const std::string& n : names)
        list += (list.empty() ? "" : ", ") + n;
    // TRN %1% is a list of object names.
    show_error(wxGetApp().plater(), format_wxstr(_L("These objects enclose no volume, so they cannot become solids: %1%"), list));
}

void ParametricPanel::take_from_plate(const std::vector<std::pair<int, int>>& selected)
{
    Plater* plater = wxGetApp().plater();
    Model&  model  = plater->model();
    std::vector<std::pair<const ModelObject*, const ModelInstance*>> chosen;
    for (const auto& [object_index, instance_index] : selected)
        if (object_index >= 0 && object_index < int(model.objects.size())) {
            const ModelObject& object = *model.objects[object_index];
            chosen.emplace_back(&object, object.instances[std::clamp(instance_index, 0, int(object.instances.size()) - 1)]);
        }
    if (chosen.empty())
        return;

    // Objects sent from one drawing open in it again, with all its steps; it is already on the page when
    // it is the drawing of the project.
    const json        drawing = model.parametric_recipe.empty() ? json() : json::parse(model.parametric_recipe, nullptr, false);
    const std::string link    = chosen.front().first->parametric_link, uid = link.substr(0, link.find('/'));
    const bool        one_drawing = !uid.empty() && std::all_of(chosen.begin(), chosen.end(), [&uid](const auto& c) {
        return c.first->parametric_link.compare(0, uid.size() + 1, uid + "/") == 0;
    });
    if (one_drawing) {
        const std::string body    = link.substr(uid.size() + 1);
        const std::string feature = body.substr(0, body.find('.')); // a copy of a pattern: "f4.2"
        if (drawing.is_object() && text_of(drawing, "uid") == uid) {
            show_on_page({ { "command", "select" }, { "feature", feature } });
            return;
        }
        if (const auto it = model.parametric_sent.find(uid); it != model.parametric_sent.end())
            if (json sent = json::parse(it->second, nullptr, false); sent.is_object()) {
                show_on_page({ { "command", "restore" }, { "doc", std::move(sent) }, { "feature", feature } });
                return;
            }
    }

    // One object taken before is selected in the drawing.
    if (chosen.size() == 1 && drawing.is_object()) {
        const ModelObject&                    object = *chosen.front().first;
        const std::map<std::string, ObjectID> none;
        const auto&                           objects = if_built() != nullptr ? if_built()->m_objects : none;
        const std::string                     prefix  = text_of(drawing, "uid") + "/";
        std::map<std::string, std::string>    names; // by body
        for (const auto& [key, id] : objects)
            if (key.compare(0, prefix.size(), prefix) == 0)
                names[key.substr(prefix.size())];
        if (const json plate = value_of(drawing, "plate"); plate.is_object())
            for (const auto& [body, name] : plate.items())
                names[body] = text_of(plate, body.c_str());
        const json features = value_of(drawing, "features");
        for (const auto& [body, name] : names) {
            const auto it = objects.find(prefix + body);
            if (object_of(model, it != objects.end() ? it->second : ObjectID(), prefix + body, name) != &object)
                continue;
            const std::string feature = body.substr(0, body.find('.'));
            if (std::any_of(features.begin(), features.end(), [&feature](const json& f) { return f.is_object() && text_of(f, "id") == feature; })) {
                show_on_page({ { "command", "select" }, { "feature", feature } });
                return;
            }
        }
    }

    wxBusyCursor             busy;
    std::vector<Prepared>    objects;
    std::vector<std::string> left_out;
    for (const auto& [object, instance] : chosen) {
        std::optional<Prepared> p = prepare(*object, *instance);
        if (!p) {
            left_out.push_back(object->name);
            continue;
        }
        if (p->single && object->instances.size() == 1)
            p->id = object->id().id;
        objects.push_back(std::move(*p));
    }
    report_left_out(left_out);
    send_objects(std::move(objects), false);
}

}} // namespace Slic3r::GUI

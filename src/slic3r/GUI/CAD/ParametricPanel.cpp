#include "ParametricPanel.hpp"
#include "ParametricStrings.hpp"

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/BuildVolume.hpp"
#include "libslic3r/CAD/ParametricParts.hpp"
#include "libslic3r/CAD/SketchImport.hpp"
#include "libslic3r/Emboss.hpp"
#include "libslic3r/Format/STL.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/MeshRepair.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/ObjectID.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/QuadricEdgeCollapse.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleSelector.hpp"
#include "libslic3r/Utils.hpp"

#include "slic3r/GUI/GUI.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/format.hpp"
#include "slic3r/GUI/MainFrame.hpp"
#include "slic3r/GUI/MsgDialog.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/Widgets/WebView.hpp"
#include "slic3r/GUI/Widgets/WebViewHostDialog.hpp"
#include "slic3r/Utils/WxFontUtils.hpp"

#include <wx/arrstr.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/font.h>
#include <wx/fontenum.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/utils.h>
#include <wx/webview.h>

#include <boost/chrono/duration.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

using json = nlohmann::json;

namespace Slic3r { namespace GUI {

// Deep formulas and OCCT booleans recurse more than the default thread stack of macOS allows.
static constexpr size_t WORKER_STACK = 16 * 1024 * 1024;
// Text outlines are made at this size and scaled by the sketch.
static constexpr double OUTLINE_SIZE = 10.;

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

ParametricPanel::ParametricPanel(wxWindow* parent) : wxPanel(parent, wxID_ANY)
{
    m_url = file_url_from_path(boost::filesystem::path(resources_dir()) / "web/parametrics/index.html") + "?lang=" +
            wxGetApp().current_language_code_safe();

    SetSizer(new wxBoxSizer(wxVERTICAL));
    create_browser();
    m_reset_on_show = WebView::NeedsRecreateOnShow();

    boost::thread::attributes attributes;
    attributes.set_stack_size(WORKER_STACK);
    m_worker = boost::thread(attributes, [queue = m_queue, failed = Reply([this] { post_text(_L("The geometry could not be computed."), true); })] { worker_loop(queue, failed); });
}

ParametricPanel::~ParametricPanel() { shutdown(); }

void ParametricPanel::shutdown()
{
    m_queue->gone = true;
    {
        boost::lock_guard<boost::mutex> lock(m_queue->mutex);
        m_queue->stop = true;
        m_queue->jobs.clear();
    }
    m_queue->wake.notify_all();
    // The kernel cannot be interrupted and may loop on some shapes: closing does not wait for that.
    if (m_worker.joinable() && !m_worker.try_join_for(boost::chrono::seconds(5))) {
        BOOST_LOG_TRIVIAL(warning) << "Parametrics: the geometry kernel is still busy, left behind";
        m_worker.detach();
    }
}

void ParametricPanel::create_browser()
{
    // Created empty and loaded after the strings are added, so the first load already has them.
    m_browser    = WebView::CreateWebView(this, wxEmptyString);
    m_page_ready = false;
    if (m_browser == nullptr)
        return;
    m_browser->AddUserScript(wxString::FromUTF8(WebViewHostDialog::localized_strings_script(parametric_page_strings())));
    m_browser->Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, &ParametricPanel::on_script_message, this, m_browser->GetId());
    GetSizer()->Add(m_browser, wxSizerFlags().Expand().Proportion(1));
    WebView::LoadUrl(m_browser, m_url);
}

bool ParametricPanel::Show(bool show)
{
    if (show && std::exchange(m_reset_on_show, false)) {
        if (m_browser != nullptr)
            m_browser->Destroy(); // also removes it from the sizer
        create_browser();
        Layout();
    }
    if (show)
        sync_project();
    return wxPanel::Show(show);
}

// ---- Messages --------------------------------------------------------------------------------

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

void ParametricPanel::on_script_message(wxWebViewEvent& event)
{
    const json message = json::parse(event.GetString().utf8_string(), nullptr, false);
    if (!message.is_object())
        return;
    // A dialog must not run inside the page's own callback.
    CallAfter([this, message] {
        if (m_queue->gone)
            return;
        try {
            handle(message);
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Parametrics: " << text_of(message, "command") << ": " << e.what();
        }
    });
}

void ParametricPanel::handle(const json& message)
{
    const std::string command = text_of(message, "command");
    if (command == "param_ready") {
        m_page_ready = true;
        send_project();
        static const json fonts = [] {
            // '@' faces are the vertical-writing aliases GTK and MSW list twice.
            json          names = json::array();
            wxArrayString faces = wxFontEnumerator::GetFacenames(wxFONTENCODING_SYSTEM, false);
            faces.Sort();
            for (const wxString& face : faces)
                if (!face.StartsWith("@"))
                    names.push_back(into_u8(face));
            return names;
        }();
        post({ { "command", "fonts" }, { "fonts", fonts } });
        if (!m_waiting.is_null())
            post(std::exchange(m_waiting, json()));
    } else if (command == "param_build")
        build(message);
    else if (command == "param_store")
        store(message);
    else if (command == "param_text")
        send_text_outlines(message);
    else if (command == "param_commit")
        commit(value_of(message, "doc"));
    else if (command == "param_taken") {
        const std::string key = text_of(message, "drawing") + "/" + text_of(message, "body");
        ModelObject*      object = object_of(wxGetApp().plater()->model(), ObjectID(message.value("object", size_t(0))), {}, {});
        if (const ModelVolume* part = only_part(object)) {
            m_objects[key] = object->id();
            m_taken[key]   = { part->mesh_ptr(), shape_matrix(*object, *part) };
        }
    } else if (command == "param_export")
        export_solids(value_of(message, "doc"), text_of(message, "format") == "step");
    else if (command == "param_open")
        open_drawing();
    else if (command == "param_import")
        import_files();
    else if (command == "param_save")
        save_drawing(value_of(message, "doc"));
    else if (command == "param_separate")
        separate(message);
    else if (command == "param_save_project") {
        // The plater forgets the mark when its own undo returns to the saved state.
        Plater* plater = wxGetApp().plater();
        if (wxGetApp().mainframe->can_save_as() && (plater->is_project_dirty() || !plater->up_to_date(false, false)))
            plater->save_project();
    }
}

void ParametricPanel::post(const json& message)
{
    if (m_browser != nullptr && m_page_ready)
        WebView::RunScript(m_browser, "ParametricsHost(" + wxString::FromUTF8(message.dump(-1, ' ', false, json::error_handler_t::replace)) + ")");
}

void ParametricPanel::post_text(const wxString& text, bool error)
{
    post({ { "command", "message" }, { "text", into_u8(text) }, { "error", error } });
}

// ---- Worker ----------------------------------------------------------------------------------

void ParametricPanel::run(Work work)
{
    {
        boost::lock_guard<boost::mutex> lock(m_queue->mutex);
        if (m_queue->stop)
            return;
        m_queue->jobs.push_back(std::move(work));
    }
    m_queue->wake.notify_one();
}

void ParametricPanel::reply(const std::shared_ptr<Queue>& queue, Reply reply)
{
    if (reply && !queue->gone)
        wxGetApp().CallAfter([queue, reply = std::move(reply)] {
            if (!queue->gone)
                reply();
        });
}

void ParametricPanel::worker_loop(const std::shared_ptr<Queue>& queue, const Reply& failed)
{
    for (;;) {
        Work work;
        {
            boost::unique_lock<boost::mutex> lock(queue->mutex);
            queue->wake.wait(lock, [&queue] { return queue->stop || !queue->jobs.empty(); });
            if (queue->stop)
                return;
            work = std::move(queue->jobs.front());
            queue->jobs.pop_front();
        }
        try {
            reply(queue, work(queue->model));
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Parametrics: " << e.what();
            reply(queue, failed);
        }
    }
}

void ParametricPanel::build(const json& message)
{
    run([this, queue = m_queue, serial = value_of(message, "serial"), document = value_of(message, "doc")](ParametricModel& model) -> Reply {
        // The page waits for an answer before it asks again, so there is always one.
        json built = { { "bodies", json::array() }, { "sketches", json::object() }, { "errors", json::object() } };
        try {
            json resolved = ParametricModel::resolve(document);
            reply(queue, [this, serial, resolved = std::move(resolved)] { post({ { "command", "resolved" }, { "serial", serial }, { "data", resolved } }); });
            built = model.build(document);
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Parametrics: build: " << e.what();
        }
        return [this, serial, built = std::move(built)] { post({ { "command", "built" }, { "serial", serial }, { "data", built } }); };
    });
}

// ---- Text ------------------------------------------------------------------------------------

void ParametricPanel::send_text_outlines(const json& message)
{
    wxString face = from_u8(text_of(message, "font"));
    if (face.empty())
        face = wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT).GetFaceName();
    const wxFont font(wxFontInfo(12).FaceName(face).Bold(message.value("bold", false)).Italic(message.value("italic", false)));

    json outlines = json::array();
    if (font.IsOk() && WxFontUtils::can_load(font)) {
        const std::shared_ptr<const Emboss::FontFile> file = WxFontUtils::create_font_file(font);
        for (const ImportRegion& region : text_to_regions(text_of(message, "text"), OUTLINE_SIZE, file))
            for (const std::vector<Vec2d>& contour : region) {
                json points = json::array();
                for (const Vec2d& p : contour)
                    points.push_back({ std::round(p.x() * 1e4) / 1e4, std::round(p.y() * 1e4) / 1e4 });
                outlines.push_back(std::move(points));
            }
    }
    post({ { "command", "text" }, { "sketch", value_of(message, "sketch") }, { "entity", value_of(message, "entity") },
           { "text", value_of(message, "text") }, { "font", into_u8(face) }, { "outlines", std::move(outlines) }, { "size", OUTLINE_SIZE } });
}

// ---- Project ---------------------------------------------------------------------------------

void ParametricPanel::sync_project()
{
    if (m_page_ready && wxGetApp().plater() != nullptr && wxGetApp().plater()->model().parametric_recipe != m_shown)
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
    m_shown                                       = recipe;
    wxGetApp().plater()->model().parametric_recipe = std::move(recipe);
    // The drawing is not part of the plater's undo stack, so the project is marked by hand: for the
    // backup and the question on closing, and for Save and the title.
    Slic3r::put_other_changes();
    wxGetApp().plater()->set_plater_dirty(true);
    wxGetApp().plater()->update_title_dirty_status();
}

// ---- Plate -----------------------------------------------------------------------------------

void ParametricPanel::commit(const json& document)
{
    run([this, document](ParametricModel& model) -> Reply {
        std::vector<ParametricModel::BodyMesh> bodies = model.meshes(document);
        return [this, document, bodies = std::move(bodies)] { put_on_plate(document, bodies); };
    });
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

// A part on its way to the page, with the name of the volume it was, if any.
struct NamedPart
{
    MeshPart    part;
    std::string name;
};

// The parts as the page makes steps of them. `center` is the middle of the solid, which it is placed by.
static json describe(const std::vector<NamedPart>& parts)
{
    json out = json::array();
    for (const NamedPart& n : parts) {
        const MeshPart& part = n.part;
        json            j    = { { "op", part.cut ? "cut" : "add" }, { "name", n.name } };
        Vec3d           center;
        if (part.round) {
            const MeshPart::Round& r      = *part.round;
            const auto             degree = [](double a) { return std::round(Geometry::rad2deg(a) * 1e4) / 1e4; };
            center    = r.start + r.axis * (0.5 * r.height);
            j["type"] = "cylinder";
            // Upright, then turned about X and Y onto its axis.
            j["p"]    = { { "d", std::round(r.diameter * 1e2) / 1e2 }, { "h", std::round(r.height * 1e3) / 1e3 },
                          { "rx", degree(-std::asin(std::clamp(r.axis.y(), -1., 1.))) }, { "ry", degree(std::atan2(r.axis.x(), r.axis.z())) } };
            j["open"] = r.open_start && r.open_end ? "both" : r.open_start ? "start" : r.open_end ? "end" : "none";
        } else {
            TriangleMesh        mesh(part.mesh);
            const BoundingBoxf3 box = mesh.bounding_box();
            center = box.center();
            mesh.translate(-Vec3f(float(center.x()), float(center.y()), float(box.min.z())));
            j["type"] = "mesh";
            j["mesh"] = ParametricModel::mesh_data(mesh.its);
            j["p"]    = { { "x", center.x() }, { "y", center.y() }, { "z", box.min.z() } };
        }
        j["center"] = { center.x(), center.y(), center.z() };
        out.push_back(std::move(j));
    }
    return out;
}

// The volume a body made of the parts has to have, or 0 when surfaces may overlap, which hides it.
static double volume_to_expect(const indexed_triangle_set& whole) { return its_split(whole).size() == 1 ? std::abs(its_volume(whole)) : 0.; }

void ParametricPanel::separate(const json& message)
{
    json feature = { { "mesh", value_of(message, "mesh") }, { "p", value_of(message, "p") } };
    // Where it is, also when it is measured from another object.
    if (const json at = value_of(message, "at"); at.is_array() && at.size() == 3 && feature["p"].is_object())
        for (int i = 0; i < 3; ++i)
            feature["p"][i == 0 ? "x" : i == 1 ? "y" : "z"] = at[i];
    wxBusyCursor               busy;
    const indexed_triangle_set whole = ParametricModel::feature_mesh(feature);
    std::vector<NamedPart>     parts;
    for (MeshPart& part : separate_parts(whole))
        parts.push_back({ std::move(part), {} });
    json answer = { { "command", "separated" }, { "generation", value_of(message, "generation") }, { "id", value_of(message, "id") } };
    if (parts.size() > 1) {
        answer["parts"]  = describe(parts);
        answer["volume"] = volume_to_expect(whole);
    }
    post(answer);
}

// An object on its way to the page: its mesh, turned as on the plate and moved to stand at the origin, and
// what was found in it.
struct Prepared
{
    std::string            name;
    TriangleMesh           mesh;
    std::vector<NamedPart> parts;
    Vec3d                  origin;  // where the middle of its foot is, on the plate
    bool                   single;  // one part, so that sending it back changes it in place
    bool                   open;    // its surface was repaired
    size_t                 id{ 0 }; // of the object on the plate, if it is one
};

// The mesh of an instance of an object and its parts, or nothing if it encloses no volume.
static std::optional<Prepared> prepare(const ModelObject& object, const ModelInstance& instance)
{
    Prepared     out;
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

    // The volumes of the object and what is found in its mesh, each to become a step of the drawing.
    std::vector<NamedPart>& parts = out.parts;
    if (out.single)
        for (MeshPart& p : separate_parts(mesh.its))
            parts.push_back({ std::move(p), {} });
    else {
        std::vector<NamedPart> cuts;
        for (const ModelVolume* volume : object.volumes) {
            if (!volume->is_model_part() && !volume->is_negative_volume())
                continue;
            TriangleMesh piece = volume->mesh();
            piece.transform(instance.get_matrix_no_offset() * volume->get_matrix(), true);
            if (!closed(piece)) {
                parts.clear();
                cuts.clear();
                break;
            }
            if (volume->is_negative_volume())
                cuts.push_back({ MeshPart{ piece.its, true, std::nullopt }, volume->name });
            else if (!parts.empty())
                parts.push_back({ MeshPart{ piece.its, false, std::nullopt }, volume->name });
            else
                // What is joined later fills the holes of the first one, as it does when slicing.
                for (MeshPart& p : separate_parts(piece.its))
                    parts.push_back({ std::move(p), {} });
        }
        if (!parts.empty()) // a negative volume cuts all others
            parts.insert(parts.end(), std::make_move_iterator(cuts.begin()), std::make_move_iterator(cuts.end()));
    }
    if (parts.size() < 2)
        parts.clear();
    const BoundingBoxf3 box = mesh.bounding_box();
    out.origin = Vec3d(box.center().x(), box.center().y(), box.min.z()) + instance.get_offset();
    return out;
}

// Asks whether to take the objects apart and whether to simplify them, then sends them to the page. Each
// becomes a body of its own, where it was on the plate. `append` adds them to the drawing on the page
// instead of starting a new one.
void ParametricPanel::send_objects(std::vector<Prepared> objects, bool append)
{
    if (objects.empty())
        return;
    Plater* plater = wxGetApp().plater();
    int     holes = 0, attached = 0;
    for (const Prepared& o : objects)
        if (!o.parts.empty()) {
            const int cut = int(std::count_if(o.parts.begin(), o.parts.end(), [](const NamedPart& p) { return p.part.cut; }));
            holes += cut;
            attached += int(o.parts.size()) - 1 - cut;
        }
    if (holes + attached > 0) {
        MessageDialog dialog(plater, format_wxstr(_L("Holes and cutouts in this object: %1%. Attached parts: %2%.\n\n"
                                                     "Bring each one as a step of its own, to select, move or change it? Otherwise the object comes as one solid."),
                                                  holes, attached),
                             _L("Object Design"), wxYES_NO | wxCANCEL | wxICON_QUESTION);
        const int answer = dialog.ShowModal();
        if (answer != wxID_YES && answer != wxID_NO)
            return;
        if (answer == wxID_NO)
            for (Prepared& o : objects)
                o.parts.clear();
    }

    // Every triangle that is not part of a flat area becomes a face, at about a second per thousand.
    constexpr uint32_t MANY  = 10000;
    size_t             count = 0;
    for (const Prepared& o : objects) {
        count += o.parts.empty() ? o.mesh.its.indices.size() : 0;
        for (const NamedPart& n : o.parts)
            if (!n.part.round)
                count += n.part.mesh.indices.size();
    }
    if (count > MANY) {
        MessageDialog dialog(plater, format_wxstr(_L("Triangles in this object: %1%. With more than %2%, each step in the drawing may take long.\n\n"
                                                     "Simplify the copy in the drawing? The object on the plate changes only when you send the drawing back."),
                                                  count, MANY),
                             _L("Object Design"), wxYES_NO | wxCANCEL | wxICON_QUESTION);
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
                if (const size_t own = o.mesh.its.indices.size(); o.parts.empty() && own > 200)
                    o.mesh = TriangleMesh(simplify(o.mesh.its, uint32_t(std::max<size_t>(200, own * MANY / count))));
                for (NamedPart& n : o.parts)
                    if (const size_t own = n.part.mesh.indices.size(); !n.part.round && own > 200)
                        n.part.mesh = simplify(n.part.mesh, uint32_t(std::max<size_t>(200, own * MANY / count)));
            }
        }
    }

    json list = json::array();
    for (Prepared& o : objects) {
        const BoundingBoxf3 box = o.mesh.bounding_box();
        const Vec3d         foot(box.center().x(), box.center().y(), box.min.z());
        const double        volume = o.single ? volume_to_expect(o.mesh.its) : 0.;
        o.mesh.translate(-foot.cast<float>());
        for (NamedPart& n : o.parts) {
            its_translate(n.part.mesh, Vec3f(-foot.cast<float>()));
            if (n.part.round)
                n.part.round->start -= foot;
        }
        json entry = { { "name", o.name }, { "mesh", ParametricModel::mesh_data(o.mesh.its) }, { "at", { o.origin.x(), o.origin.y(), o.origin.z() } },
                       { "size", { box.size().x(), box.size().y(), box.size().z() } } };
        if (o.id != 0)
            entry["object"] = o.id; // sending back changes it in place
        if (!o.parts.empty()) {
            entry["parts"]  = describe(o.parts);
            entry["volume"] = volume;
        }
        list.push_back(std::move(entry));
    }
    json message = { { "command", "take" }, { "objects", std::move(list) }, { "append", append } };
    if (std::any_of(objects.begin(), objects.end(), [](const Prepared& o) { return o.open; }))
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
    if (panel->m_page_ready)
        panel->post(message);
    else
        panel->m_waiting = std::move(message);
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

void ParametricPanel::import_files()
{
    wxArrayString paths;
    wxGetApp().import_model(this, paths);
    if (paths.empty())
        return;
    wxBusyCursor             busy;
    std::vector<Prepared>    objects;
    std::vector<std::string> left_out;
    for (const wxString& path : paths) {
        Model model;
        try {
            model = Model::read_from_file(into_u8(path), nullptr, nullptr, LoadStrategy::AddDefaultInstances | LoadStrategy::LoadModel);
        } catch (const std::exception& e) {
            // TRN %1% is the name of a file, %2% why it could not be read.
            show_error(this, format_wxstr(_L("%1% could not be read: %2%"), into_u8(wxFileName(path).GetFullName()), e.what()));
            continue;
        }
        for (ModelObject* object : model.objects) {
            if (object->instances.empty())
                continue;
            if (object->name.empty())
                object->name = into_u8(wxFileName(path).GetName());
            object->center_around_origin();
            object->ensure_on_bed();
            std::optional<Prepared> p = prepare(*object, *object->instances.front());
            if (!p)
                left_out.push_back(object->name);
            else
                objects.push_back(std::move(*p));
        }
    }
    report_left_out(left_out);
    send_objects(std::move(objects), true);
}

void ParametricPanel::put_on_plate(const json& document, std::vector<ParametricModel::BodyMesh> bodies)
{
    const std::string drawing = text_of(document, "uid");
    const json        known   = value_of(document, "plate");
    if (bodies.empty()) {
        post_text(_L("There is no solid to send."), true);
        return;
    }
    Plater*              plater = wxGetApp().plater();
    Model&               model  = plater->model();
    Plater::TakeSnapshot snapshot(plater, "Send parametric solids to plate");

    auto sent_before = [&](const ParametricModel::BodyMesh& body) {
        ModelObject* object = object_of(model, m_objects[drawing + "/" + body.id], drawing + "/" + body.id, known.is_object() ? text_of(known, body.id.c_str()) : std::string());
        return only_part(object) != nullptr ? object : nullptr;
    };
    BoundingBoxf fresh;
    for (const ParametricModel::BodyMesh& body : bodies)
        if (sent_before(body) == nullptr) {
            const BoundingBoxf3 box = body.mesh.bounding_box();
            fresh.merge(BoundingBoxf(to_2d(box.min), to_2d(box.max)));
        }
    const Vec2d shift = fresh.defined ? place_for(fresh, model, plater->get_partplate_list().get_curr_plate()->get_build_volume()) : Vec2d::Zero();

    json names = json::object();
    for (ParametricModel::BodyMesh& body : bodies) {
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
}

// ---- Files -----------------------------------------------------------------------------------

static wxString ask_path(wxWindow* parent, const wxString& title, const wxString& file, const wxString& wildcard, long style)
{
    wxFileDialog dialog(parent, title, from_u8(wxGetApp().app_config->get_last_dir()), file, wildcard, style);
    return dialog.ShowModal() == wxID_OK ? dialog.GetPath() : wxString();
}

void ParametricPanel::export_solids(const json& document, bool step)
{
    const wxString path = step ? ask_path(this, _L("Export STEP"), "drawing.step", "STEP (*.step;*.stp)|*.step;*.stp", wxFD_SAVE | wxFD_OVERWRITE_PROMPT) :
                                 ask_path(this, _L("Export STL"), "drawing.stl", "STL (*.stl)|*.stl", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (path.empty())
        return;
    run([this, document, step, file = into_u8(path)](ParametricModel& model) -> Reply {
        bool done = false;
        if (step)
            done = model.export_step(document, file);
        else {
            TriangleMesh all;
            for (const ParametricModel::BodyMesh& body : model.meshes(document))
                all.merge(body.mesh);
            done = !all.empty() && store_stl(file.c_str(), &all, true);
        }
        return [this, done, step] {
            if (done)
                post_text(_L("File exported."));
            else
                post_text(step ? _L("Nothing was exported. Twisted, bent and tapered bodies have no exact solid: export them as STL.") :
                                 _L("Nothing was exported."), true);
        };
    });
}

void ParametricPanel::open_drawing()
{
    const wxString path = ask_path(this, _L("Open drawing"), wxEmptyString, "JSON (*.json)|*.json", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (path.empty())
        return;
    boost::nowide::ifstream file(into_u8(path), std::ios::binary);
    const json              document = json::parse(std::string(std::istreambuf_iterator<char>(file), {}), nullptr, false);
    if (!document.is_object() || !value_of(document, "features").is_array())
        post_text(_L("This file is not a parametric drawing."), true);
    else
        post({ { "command", "opened" }, { "doc", document } });
}

void ParametricPanel::save_drawing(const json& document)
{
    const wxString path = ask_path(this, _L("Save drawing"), "drawing.json", "JSON (*.json)|*.json", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (path.empty())
        return;
    boost::nowide::ofstream file(into_u8(path), std::ios::binary);
    file << document.dump(1, ' ', false, json::error_handler_t::replace);
    file.close();
    if (file)
        post_text(_L("Drawing saved."));
    else
        post_text(_L("The file could not be written."), true);
}

}} // namespace Slic3r::GUI

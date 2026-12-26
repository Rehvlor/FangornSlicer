#pragma once

#include "slic3r/GUI/Lazy.hpp"

#include "libslic3r/ObjectID.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <wx/panel.h>
#include <wx/string.h>

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class wxButton;
class wxSizeEvent;
class wxStaticText;
class wxWindow;

namespace Slic3r { namespace GUI {

struct Prepared;     // an object on its way to the drawing
class FangornCadLink; // the way to the program and the program itself

// The Fangorn CAD Design tab. Fangorn CAD Design is a program of its own, installed apart from this one; the
// tab shows its window inside it, or beside it on Linux and macOS, and connects it to the project and the plate: it keeps the drawing in the
// project, puts the solids it sends on the plate and takes objects of the plate to it
// (docs/HLSD/fangorn-cad-tab.md). Without the program installed the tab is not there.
class ParametricPanel : public wxPanel, public LazyInstance<ParametricPanel>
{
public:
    explicit ParametricPanel(wxWindow* parent);
    ~ParametricPanel() override;

    // The program, where its installer or the program itself wrote it is; empty when it is not installed.
    static wxString program_path();
    static bool     available() { return !program_path().empty(); }

    bool Show(bool show = true) override;

    // Stops the program. Called before the window goes away.
    void shutdown();
    // Shows the drawing of the open project if it is not the one in the program.
    void sync_project();
    // Opens the tab with a new drawing of objects of the plate, by object and instance index, each a solid
    // of its own to work on. Objects sent from one drawing open in it again, with all its steps, and the
    // body of the first one is selected.
    static void take_from_plate(const std::vector<std::pair<int, int>>& objects);

    // A body the program made, at printing quality.
    struct Body
    {
        std::string  id; // of the feature that started it; stable across edits
        std::string  name;
        TriangleMesh mesh;
    };

private:
    void start();
    void on_size(wxSizeEvent& event);
    void fit_child();
    void show_own_window();
    void handle(const nlohmann::json& message);
    void ended();

    void post(nlohmann::json message);
    void send_project();
    void store(const nlohmann::json& message);
    // `document` is the drawing they were made from, which the objects are linked to.
    void put_on_plate(const nlohmann::json& document, std::vector<Body> bodies);
    static void send_objects(std::vector<Prepared> objects, bool append);
    // Opens the tab and gives the program `message`, now or once it is ready.
    static void show_on_page(nlohmann::json message);

    std::shared_ptr<int>            m_alive{ std::make_shared<int>(0) }; // gone with the panel
    std::unique_ptr<FangornCadLink> m_link;
    void*                           m_child{ nullptr }; // the program's window, once it is ready; null when it is not in the panel
    bool                            m_ready{ false };
    wxStaticText*                   m_note{ nullptr };
    wxButton*                       m_restart{ nullptr };
    // Changes with the project, so that a message the program sent about the previous one is dropped.
    int         m_generation{ 0 };
    std::string m_shown; // the drawing in the program, as stored in the project
    // Objects made from a body in this session, or taken into it, by "<drawing>/<body>".
    std::map<std::string, ObjectID> m_objects;
    // What an object was when it was taken: its rotation and scale are part of its shape in the drawing.
    struct Taken { std::shared_ptr<const TriangleMesh> mesh; Transform3d matrix; };
    std::map<std::string, Taken> m_taken;
    // For the program, once it is ready.
    std::vector<nlohmann::json> m_waiting;
};

}} // namespace Slic3r::GUI

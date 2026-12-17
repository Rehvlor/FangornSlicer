#pragma once

#include "slic3r/GUI/Lazy.hpp"

#include "libslic3r/CAD/ParametricModel.hpp"
#include "libslic3r/ObjectID.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <wx/panel.h>
#include <wx/string.h>

#include <boost/thread/condition_variable.hpp>
#include <boost/thread/mutex.hpp>
#include <boost/thread/thread.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class wxWebView;
class wxWebViewEvent;
class wxWindow;

namespace Slic3r { namespace GUI {

// The Object Design tab: hosts the page in resources/web/parametrics, runs the geometry kernel for it
// on a worker thread, and connects it to the project and the plate (docs/HLSD/parametrics-tab.md).
class ParametricPanel : public wxPanel, public LazyInstance<ParametricPanel>
{
public:
    explicit ParametricPanel(wxWindow* parent);
    ~ParametricPanel() override;

    bool Show(bool show = true) override;

    // Stops the worker. Called before the window goes away.
    void shutdown();
    // Shows the drawing of the open project if it is not the one on the page.
    void sync_project();
    // Opens the tab with an object of the plate in the drawing, as a solid to work on. One that was
    // sent from the drawing is selected there instead.
    static void take_from_plate(int object, int instance);

private:
    void create_browser();
    void on_script_message(wxWebViewEvent& event);
    void handle(const nlohmann::json& message);

    void post(const nlohmann::json& message);
    void post_text(const wxString& text, bool error = false);

    void send_project();
    void send_text_outlines(const nlohmann::json& message);
    void build(const nlohmann::json& message);
    void store(const nlohmann::json& message);
    void commit(const nlohmann::json& document);
    void put_on_plate(const std::string& drawing, const nlohmann::json& known, std::vector<ParametricModel::BodyMesh> bodies);
    void export_solids(const nlohmann::json& document, bool step);
    void separate(const nlohmann::json& message);
    void open_drawing();
    void save_drawing(const nlohmann::json& document);

    // Runs `work` on the worker thread, after what was queued before it, then what it returns on the
    // GUI thread unless the panel is gone by then.
    using Reply = std::function<void()>;
    using Work  = std::function<Reply(ParametricModel&)>;
    void run(Work work);

    wxWebView* m_browser{ nullptr };
    wxString   m_url;
    bool       m_page_ready{ false };
    bool       m_reset_on_show{ false };
    // Changes with the project, so that a message the page sent about the previous one is dropped.
    int         m_generation{ 0 };
    std::string m_shown; // the drawing on the page, as stored in the project
    // Objects made from a body in this session, or taken into it, by "<drawing>/<body>".
    std::map<std::string, ObjectID> m_objects;
    // What an object was when it was taken: its rotation and scale are part of its shape in the drawing.
    struct Taken { std::shared_ptr<const TriangleMesh> mesh; Transform3d matrix; };
    std::map<std::string, Taken> m_taken;
    // For the page, once it is ready.
    nlohmann::json m_waiting;

    // Shared with the thread, which may outlive the panel when the kernel does not come back.
    struct Queue
    {
        ParametricModel           model; // worker thread only
        boost::mutex              mutex;
        boost::condition_variable wake;
        std::deque<Work>          jobs;
        bool                      stop{ false };
        std::atomic<bool>         gone{ false };
    };
    static void reply(const std::shared_ptr<Queue>& queue, Reply reply);
    static void worker_loop(const std::shared_ptr<Queue>& queue, const Reply& failed);

    std::shared_ptr<Queue> m_queue{ std::make_shared<Queue>() };
    boost::thread          m_worker;
};

}} // namespace Slic3r::GUI

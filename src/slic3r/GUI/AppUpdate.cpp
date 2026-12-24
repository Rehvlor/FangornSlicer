#include "AppUpdate.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <string>
#include <utility>

#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/replace.hpp>
#include <boost/dll/runtime_symbol_info.hpp>
#include <boost/filesystem.hpp>
#include <boost/filesystem/fstream.hpp>
#include <boost/log/trivial.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/system/error_code.hpp>

#include <openssl/evp.h>

#include <wx/progdlg.h>
#include <wx/stdpaths.h>
#include <wx/string.h>
#include <wx/utils.h>
#include <wx/window.h>

#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "MsgDialog.hpp"
#include "format.hpp"
#include "slic3r/Utils/Http.hpp"

namespace Slic3r { namespace GUI {

namespace {

// Set once an installer has been downloaded and checked; run when the app exits.
boost::filesystem::path s_pending_installer;

std::string sha256_hex(const std::string &data)
{
    unsigned char digest[EVP_MAX_MD_SIZE] = {};
    unsigned int  length                  = 0;
    if (EVP_Digest(data.data(), data.size(), digest, &length, EVP_sha256(), nullptr) != 1)
        return {};
    static const char *hex = "0123456789abcdef";
    std::string        out;
    for (unsigned int i = 0; i < length; ++i) {
        out.push_back(hex[digest[i] >> 4]);
        out.push_back(hex[digest[i] & 0xF]);
    }
    return out;
}

// The hash a ".sha256" file starts with, as sha256sum writes it ("<hash>  <file>"), in lower case; empty if it holds none.
std::string expected_sha256(const std::string &file)
{
    std::string hash;
    for (char c : file) {
        if (std::isxdigit(static_cast<unsigned char>(c)))
            hash.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        else if (!hash.empty())
            break;
    }
    return hash.size() == 64 ? hash : std::string();
}

boost::filesystem::path installed_app_dir()
{
#ifdef _WIN32
    boost::system::error_code     ec;
    const boost::filesystem::path dir = boost::dll::program_location(ec).parent_path();
    // The installer leaves its uninstaller beside the app; a build tree or a copied folder has none.
    if (!ec && boost::filesystem::exists(dir / "Uninstall.exe", ec))
        return dir;
#endif
    return {};
}

} // namespace

UpdateInstaller find_update_installer(const boost::property_tree::ptree &release)
{
    UpdateInstaller found;
#ifdef _WIN32
    const auto assets = release.get_child_optional("assets");
    if (!assets)
        return found;
    std::map<std::string, std::string> urls;
    for (const auto &asset : *assets)
        urls[asset.second.get<std::string>("name", "")] = asset.second.get<std::string>("browser_download_url", "");
    for (const auto &[name, url] : urls) {
        const auto sha = urls.find(name + ".sha256");
        if (boost::starts_with(name, "FangornSlicer_Windows_Installer_") && boost::iends_with(name, ".exe") && !url.empty() &&
            sha != urls.end() && !sha->second.empty())
            found = UpdateInstaller{name, url, sha->second};
    }
#else
    (void) release;
#endif
    return found;
}

bool can_install_update() { return !installed_app_dir().empty(); }

void download_and_install_update(wxWindow *parent, const std::string &version, const UpdateInstaller &installer)
{
    auto fail = [parent](const wxString &why) {
        MessageDialog(parent, why, _L("Update Fangorn Slicer"), wxOK | wxICON_ERROR).ShowModal();
    };

    std::string sha_file;
    std::string sha_error;
    Http::get(installer.sha256_url)
        .timeout_connect(10)
        .timeout_max(30)
        .on_complete([&sha_file](std::string body, unsigned) { sha_file = std::move(body); })
        .on_error([&sha_error](std::string, std::string error, unsigned) { sha_error = std::move(error); })
        .perform_sync();
    const std::string expected = expected_sha256(sha_file);
    if (expected.empty()) {
        BOOST_LOG_TRIVIAL(error) << "Update: no SHA-256 at " << installer.sha256_url << ": " << sha_error;
        fail(_L("The update could not be downloaded. Check the internet connection and try again."));
        return;
    }

    wxProgressDialog progress(_L("Update Fangorn Slicer"), format_wxstr(_L("Downloading Fangorn Slicer %1%…"), version), 1000, parent,
                              wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE | wxPD_REMAINING_TIME);
    std::atomic<size_t> now{0};
    std::atomic<size_t> total{0};
    std::atomic<bool>   cancelled{false};
    std::atomic<int>    state{0}; // 0 running, 1 done, 2 failed
    std::string         body;
    std::string         error;
    auto                request = Http::get(installer.url);
    request.timeout_connect(10)
        .on_progress([&](Http::Progress p, bool &cancel) {
            now   = p.dlnow;
            total = p.dltotal;
            cancel = cancelled;
        })
        .on_complete([&](std::string received, unsigned) {
            body  = std::move(received);
            state = 1;
        })
        .on_error([&](std::string, std::string message, unsigned) {
            error = std::move(message);
            state = 2;
        });
    auto running = request.perform();
    // The request's callbacks write the locals above, so wait for it to end, also after a cancel.
    while (state == 0) {
        const size_t of = total;
        if (!progress.Update(of > 0 ? int(std::min<size_t>(999, 1000 * now / of)) : 0))
            cancelled = true;
        wxMilliSleep(50);
    }
    progress.Hide();
    if (cancelled)
        return;
    if (state != 1) {
        BOOST_LOG_TRIVIAL(error) << "Update: download of " << installer.url << " failed: " << error;
        fail(_L("The update could not be downloaded. Check the internet connection and try again."));
        return;
    }
    if (sha256_hex(body) != expected) {
        BOOST_LOG_TRIVIAL(error) << "Update: " << installer.name << " does not match its SHA-256";
        fail(_L("The downloaded update is damaged and was not installed. Try again later."));
        return;
    }

    boost::system::error_code     ec;
    const boost::filesystem::path dir = boost::filesystem::path(wxStandardPaths::Get().GetTempDir().ToStdWstring()) / "FangornSlicerUpdate";
    boost::filesystem::create_directories(dir, ec);
    // Only the file name of what the release names it, so it cannot point elsewhere.
    const boost::filesystem::path file = dir / boost::filesystem::path(installer.name).filename();
    {
        boost::filesystem::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(body.data(), std::streamsize(body.size()));
        if (!out) {
            fail(_L("The update could not be saved. Check that the disk has free space and try again."));
            return;
        }
    }

    s_pending_installer = file;
    MessageDialog(parent,
                  format_wxstr(_L("Fangorn Slicer %1% was downloaded. Fangorn Slicer now closes, installs it and opens again."), version),
                  _L("Update Fangorn Slicer"), wxOK | wxICON_INFORMATION)
        .ShowModal();
    // A project with unsaved changes asks first; cancelled there, the update installs when the app closes later.
    if (MainFrame *frame = wxGetApp().mainframe)
        frame->Close(false);
}

void run_pending_update()
{
#ifdef _WIN32
    const boost::filesystem::path app_dir = installed_app_dir();
    if (s_pending_installer.empty() || app_dir.empty())
        return;
    boost::system::error_code ec;
    const std::wstring        app = boost::dll::program_location(ec).wstring();
    auto quoted = [](std::wstring text) {
        boost::replace_all(text, L"'", L"''");
        return L"'" + text + L"'";
    };
    // Waits for this process to end so its files can be replaced, runs the installer silently over this install (it asks
    // for administrator rights), then opens the app again. NSIS wants /D= last and unquoted, as Start-Process joins it.
    const std::wstring script = L"Wait-Process -Id " + std::to_wstring(wxGetProcessId()) + L" -ErrorAction SilentlyContinue; " +
                                L"Start-Process -FilePath " + quoted(s_pending_installer.wstring()) + L" -ArgumentList '/S', " +
                                quoted(L"/D=" + app_dir.wstring()) + L" -Verb RunAs -Wait; " + L"Start-Process -FilePath " + quoted(app);
    const std::wstring command = L"powershell.exe -NoProfile -NonInteractive -WindowStyle Hidden -Command \"" + script + L"\"";
    BOOST_LOG_TRIVIAL(info) << "Update: running " << s_pending_installer.string() << " after exit";
    wxExecute(wxString(command), wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE);
    s_pending_installer.clear();
#endif
}

}} // namespace Slic3r::GUI

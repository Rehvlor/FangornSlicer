#pragma once

#include <string>

#include <boost/property_tree/ptree_fwd.hpp>

class wxWindow;

namespace Slic3r { namespace GUI {

// A release's installer for this platform and the file that holds its SHA-256.
struct UpdateInstaller
{
    std::string name;
    std::string url;
    std::string sha256_url;

    bool empty() const { return url.empty() || sha256_url.empty(); }
};

// The installer a GitHub release offers for this platform, as its "assets" list names it: only on Windows, and only
// with its ".sha256" beside it. Empty where there is none.
UpdateInstaller find_update_installer(const boost::property_tree::ptree &release);

// Whether this app was put where it runs by its installer, so that a newer installer can replace it there.
bool can_install_update();

// Downloads the installer with a progress dialog, checks it against its SHA-256 and, when it matches, asks the main
// window to close; the installer runs once the app has exited (run_pending_update()), over this install, and opens
// the app again. Says so and does nothing else when the download fails, is cancelled or does not match.
void download_and_install_update(wxWindow *parent, const std::string &version, const UpdateInstaller &installer);

// Starts the installer download_and_install_update() left, if any, to run after this process exits. Called on exit.
void run_pending_update();

}} // namespace Slic3r::GUI

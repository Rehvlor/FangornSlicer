# App updates

Fangorn Slicer looks for a newer version of itself among the releases of its GitHub repository and, on Windows, can
install it when the user agrees.

## Finding a release

`VERSION_CHECK_URL` in `AppConfig.cpp` is the repository's release list on the GitHub API; `version_check_url` in the
settings overrides it. `GUI_App::check_new_version_sf()` runs at startup and from Help > Check for Updates. It takes the
release with the highest version in its tag (a leading `v` dropped), stable or pre-release as "Check for stable updates
only" says, and shows the new-version dialog when that is newer than the running build. GitHub gets no query: the
install id and system details that `build_updater_query()` adds for other servers are not sent there.

The program has its own version, `FANGORN_VERSION` in `version.inc`, which the release tags follow. `SoftFever_VERSION`
beside it is the OrcaSlicer version it follows: projects, presets, settings and plugins carry that one, so that files
keep being compared with OrcaSlicer's. The first release, `v2.5.4-Dev`, went by OrcaSlicer's number and is skipped.

## What a release must hold

For the dialog to install the update, a release carries the Windows installer as an asset named
`FangornSlicer_Windows_Installer_<anything>.exe`, the name CPack gives it, and beside it the same name with `.sha256`
added, holding the installer's SHA-256 as `sha256sum` writes it. A release without the pair is still offered, and its
button opens the release page as before (`find_update_installer()` in `AppUpdate.cpp`).

## Installing

The dialog's button reads Update when the release has the pair and the app runs from a folder its installer made, one
with `Uninstall.exe` beside the app; a build tree or a copied folder gets the release page instead. Store builds always
go to the Store. The link under the notes opens the release page in every case.

`download_and_install_update()` downloads the `.sha256` and then the installer with a progress dialog that can be
cancelled, and installs nothing unless the installer's SHA-256 matches. It saves the installer to the temporary folder
and closes the main window, which asks about unsaved changes first; if the user keeps the window open, the update is
installed whenever the app later exits.

The app cannot replace its own files while it runs, so `run_pending_update()`, called from `GUI_App::OnExit()`, starts a
hidden PowerShell that waits for the app's process to end, runs the installer silently over the running install
(`/S /D=<install folder>`, with the administrator prompt the installer needs) and opens the app again. The installer
removes the previous version first, as it does when run by hand.

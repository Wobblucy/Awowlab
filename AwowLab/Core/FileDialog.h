#pragma once
#include <cstdlib>
#include <string>
#include "portable-file-dialogs.h"

namespace FileDialog {

// Open cross-platform file dialog to select a combat log file, starting in
// `initialFolder` when one is given (the WoW Logs folder, so tonight's log
// is listed first)
inline std::string openCombatLogFile(const std::string& initialFolder = "") {
#if AWOWLAB_UI_CAPTURE
    // A film of the app can't click through a system dialog
    if (const char* log = std::getenv("AWOWLAB_OPEN_LOG")) return log;
#endif
    auto selection = pfd::open_file(
        "Select WoW Combat Log File",
        initialFolder,
        { "WoW Combat Logs (*.txt)", "*.txt", "All Files", "*" },
        pfd::opt::none
    ).result();

    if (!selection.empty()) {
        return selection[0];
    }
    return "";
}

// Open cross-platform file dialog to select a snapshot file
inline std::string openSnapshotFile() {
    auto selection = pfd::open_file(
        "Open Replay Snapshot",
        "",
        { "AwowLab Snapshots (*.awsnap)", "*.awsnap", "All Files", "*" },
        pfd::opt::none
    ).result();

    if (!selection.empty()) {
        return selection[0];
    }
    return "";
}

// Save cross-platform file dialog to save a snapshot file
inline std::string saveSnapshotFile(const std::string& defaultFilename = "snapshot.awsnap") {
    auto selection = pfd::save_file(
        "Save Replay Snapshot",
        defaultFilename,
        { "AwowLab Snapshots (*.awsnap)", "*.awsnap" },
        pfd::opt::none
    ).result();

    // Ensure .awsnap extension
    if (!selection.empty() && selection.find(".awsnap") == std::string::npos) {
        selection += ".awsnap";
    }
    return selection;
}

// Where to save a settings file: the system save dialog in `folder`, with
// `fileName` filled in. Empty when cancelled; ".json" is added when left off.
inline std::string saveSettingsFile(const std::string& title, const std::string& folder, const std::string& fileName) {
    std::string start = folder;
    if (!start.empty() && start.back() != '\\' && start.back() != '/') start += '\\';
    std::string selection = pfd::save_file(title, start + fileName, {"AwowLab settings (*.json)", "*.json"},
                                           pfd::opt::none)
                                .result();
    if (!selection.empty() && (selection.size() < 5 || selection.substr(selection.size() - 5) != ".json")) {
        selection += ".json";
    }
    return selection;
}

// A settings file to load, starting in `folder`
inline std::string openSettingsFile(const std::string& title, const std::string& folder) {
    auto selection = pfd::open_file(title, folder, {"AwowLab settings (*.json)", "*.json", "All Files", "*"},
                                    pfd::opt::none)
                         .result();
    return selection.empty() ? std::string() : selection[0];
}

// Where an analysis package should be written. A folder rather than a filename,
// because the zip's own name encodes the package type, spec and date.
inline std::string selectPackageFolder() {
    return pfd::select_folder("Where should the analysis package go?").result();
}

// Where the tools write their packages
inline std::string selectToolsFolder(const std::string& title, const std::string& initialFolder = "") {
    return pfd::select_folder(title, initialFolder).result();
}

// The folder WoW writes its combat logs to, for an install somewhere other
// than the default
inline std::string selectLogsFolder(const std::string& title, const std::string& initialFolder = "") {
    return pfd::select_folder(title, initialFolder).result();
}

} // namespace FileDialog

#pragma once

// Debug builds only: drives the UI through a list of screens and saves a PNG
// of each, for reviewing the UI without clicking through it.
// See docs/UI-CAPTURE.md.

#if AWOWLAB_UI_CAPTURE

#include <filesystem>
#include <string>
#include <vector>

class UIManager;

namespace ui_capture {

struct Options {
    // Screen names, or areas (the part of a name before "__"). Empty is all.
    std::vector<std::string> screens;
    std::filesystem::path outDir;
    // Combat log the replay screens load; found in tests/fixtures when empty
    std::filesystem::path logPath;
    int width = 1600;
    int height = 900;
    // Which of the log's encounters the replay screens open, from 0
    int encounter = 0;
    // Print the screen table and exit
    bool listOnly = false;
    // Also write every item ImGui drew to <screen>.items.txt, which is how
    // you find the labels a new screen can click
    bool dumpItems = false;
    // Instead of capturing screens, open the replay and go back to the
    // landing page this many times, logging the process memory after each
    // return. For finding what a replay leaves behind.
    int cycles = 0;
};

struct Request {
    bool present = false;  // --ui-capture was on the command line
    bool valid = false;
    Options options;
};

Request parseArguments(int argc, char* argv[]);

// Settings come from defaults and are never saved. Call before anything
// reads the settings.
void useDefaultSettings();

// Prints the screen table to stdout
void listScreens();

// Runs the requested screens. Returns 0 when every one was saved.
int run(UIManager& ui, const Options& options);

}  // namespace ui_capture

#endif

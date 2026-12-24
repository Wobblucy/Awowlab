#pragma once

#include <functional>
#include <string>
#include <vector>

#include <imgui.h>

#include "AwlUI/Widgets.h"

class ActorAppearanceSettings;
struct NameplateSettings;
struct FacingIndicatorSettings;
struct CameraSettings;

// The rows of Settings, drawn by the same functions wherever they show: the
// replay's Settings window (Display, Nameplates, Backup) and, for Text size
// and Backup, the home page's Settings view.
namespace settings_ui {

enum class Tab { Display, Nameplates, Backup };

// One unit, or every unit of a name, with a look of its own
struct ChangedUnit {
    std::string key;            // the GUID, or the name for a change by name
    bool byName = false;
    std::string name;           // as the list shows it
    ImVec4 colour = ImVec4(1, 1, 1, 1);
    int shape = 0;              // ActorShape order
    bool isPlayer = false;
    bool inPull = false;        // Edit can open it
    std::string what;           // "Shape", "Colour, size"
};

struct Context {
    ActorAppearanceSettings* appearance = nullptr;
    NameplateSettings* nameplates = nullptr;
    FacingIndicatorSettings* facing = nullptr;
    CameraSettings* camera = nullptr;
    // Called after a change, so it is saved
    std::function<void()> appearanceChanged;
    std::function<void()> sceneChanged;
    // Free: the custom models folder and how many models are in it
    std::string modelsFolder;
    int modelCount = 0;
    // Units with a look of their own, and opening one's sheet
    std::vector<ChangedUnit> changedUnits;
    std::function<void(const ChangedUnit&)> editUnit;
};

// The twelve shapes' names, in ActorShape order, translated
const char* const* shapeNames();

// A colour panel's preset rows: the class colours, and the eight slots the
// user saves colours in (kept with the appearance settings)
class ColourPresets {
public:
    explicit ColourPresets(ActorAppearanceSettings* appearance);
    void apply(awlui::ColourSwatchSpec& spec);
    // Keeps a colour saved into a slot; true when one was
    bool keep(const awlui::ColourSwatchResult& result);

private:
    ActorAppearanceSettings* appearance_ = nullptr;
    awlui::ColourPreset presets_[1];
    ImVec4 classColours_[13];
    const char* classNames_[13] = {};
    ImVec4 slots_[8] = {};
};

// How many rows of a tab differ from their default
int changedCount(const Context& context, Tab tab);
// Puts a tab's rows back to their defaults
void resetTab(Context& context, Tab tab);

// Text size: the seven steps, with "Ctrl+0 resets" at the right
void textSizeRow(float width);

// A tab's rows, `width` wide, at the cursor. `free` adds the rows the Free
// layout shows. Returns true when "Switch to Free" was clicked.
bool displayRows(Context& context, bool free, float width);
void nameplateRows(Context& context, bool free, float width);

// Saving to a file and loading one, the same in the replay and on home
enum class BackupPlace { Replay, Home };
void backupRows(float width, BackupPlace place);
// The Panel layout row's figure ("Free, 6 panels"), from whoever knows the
// panels; set once
void setLayoutFigure(std::function<std::string()> figure);
// The rows are no longer on screen: what was saved stops showing
void leaveBackup();

}  // namespace settings_ui

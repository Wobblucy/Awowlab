#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "UI/Panels/Settings/SettingsRows.h"

class ActorAppearanceSettings;
class ActorColorGenerator;
class CustomShapeRegistry;

// "Shape and colour": how one unit looks, in the sheet spot beside the
// right column. Opened from the unit's right-click menu, or Edit in
// Settings' list of units changed one by one. It stays on the unit it was
// opened for; the replay keeps playing and every change shows at once.
//
// Players are changed by GUID, which holds across fights. Enemies, NPCs and
// pets are changed for every unit of their name; in Free, "Only this one"
// changes the one unit by GUID instead.
class UnitLookSheet {
public:
    struct Inputs {
        ActorAppearanceSettings* appearance = nullptr;
        const ActorColorGenerator* colours = nullptr;
        CustomShapeRegistry* models = nullptr;
        std::string modelsFolder;
        bool free = false;
        // Whether the unit is in the scene at the replay's time
        std::function<bool(std::string_view guid)> inScene;
        // After any change, so it is saved
        std::function<void()> changed;
    };

    void open(const std::string& guid);
    void close();
    bool isOpen() const { return open_; }
    const std::string& guid() const { return guid_; }
    void render(const Inputs& in);

private:
    bool open_ = false;
    bool justOpened_ = false;
    std::string guid_;
    std::string name_;          // looked up when it opens, kept when the unit leaves the scene
    bool onlyThisOne_ = false;  // Free: changes go to this unit alone
    std::vector<std::string> modelNames_;   // the models folder, read when the sheet opens
    float contentHeight_ = 0.0f;            // last frame's, so the sheet is as tall as its rows
};

// Every unit, or name, with a look of its own, for Settings' list
std::vector<settings_ui::ChangedUnit> changedUnits(const ActorAppearanceSettings& appearance,
                                                   const ActorColorGenerator* colours);

#pragma once

#include <functional>
#include <string>

#include "UI/Panels/Settings/SettingsRows.h"

// The replay's Settings window: three tabs (Display, Nameplates, Backup)
// for what the scene shows. Settings about one panel are in its own menu,
// settings about one unit in its Shape and colour sheet, and app-wide
// ones on the home page's Settings view.
class UISettingsHub {
public:
    UISettingsHub();
    ~UISettingsHub();

    // Fills in what the rows edit, each frame the window is open
    void setContextSource(std::function<void(settings_ui::Context&)> fill) { fill_ = std::move(fill); }

    void render();

    bool isVisible() const { return visible_; }
    void setVisible(bool visible) { visible_ = visible; }
    void toggleVisible() { visible_ = !visible_; }

    // The tab shown, kept for the session
    settings_ui::Tab tab() const { return tab_; }
    void setTab(settings_ui::Tab tab) {
        tab_ = tab;
        asking_ = false;
    }
    // Opens the reset question, as "Use the defaults" does
    void askReset() { asking_ = true; }

private:
    bool visible_ = false;
    settings_ui::Tab tab_ = settings_ui::Tab::Display;
    bool asking_ = false;   // the tab's reset question is open
    std::function<void(settings_ui::Context&)> fill_;
};

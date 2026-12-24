#pragma once

#include "AwlUI/Layout.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Where the replay's panels go. Beginner (the default) puts each in a fixed
// place: units and the selected player in a column at the left, meters,
// deaths and raid cooldowns in a column at the right, sheets (Spells, Mob
// weights, the breakdown) beside the right column, and tool windows centred.
// Free starts each panel where Beginner had it, then lets the user move and
// resize it. Every panel draws through this, so it gets one frame and a
// stable id in both.
namespace replay {

enum class Slot { Left, Right, Bottom, Centre };
enum class LayoutMode { Beginner, Free };

// A panel's place: its slot, its order in the slot top-down, and the height
// (or, for the bottom and centre, the size) it would like at 100% text size
struct PanelPlace {
    Slot slot = Slot::Centre;
    int order = 0;
    float width = 0.0f;      // bottom and centre only; the columns set their own
    float height = 0.0f;
    float minHeight = 96.0f;
};
// The place of a panel by its key ("meter1"); a centred 480x360 for a key
// it doesn't know
PanelPlace placeOf(std::string_view key);

// The window id of every panel the layout knows, for forgetting their Free
// places
std::vector<std::string> knownPanelIds();

// One panel for placing in a column
struct ColumnEntry {
    std::string key;
    float height = 0.0f;      // what it would like, in pixels
    float minHeight = 0.0f;
    bool collapsed = false;   // then it takes `titleHeight`
};
struct PlacedPanel {
    std::string key;
    ImVec2 min;
    ImVec2 max;
};
// Panels stacked top-down from `top` in a column `x0..x1`, `gap` apart. When
// they don't fit by `bottom`, every expanded one shrinks in proportion, first
// down to its minimum and then towards its title.
std::vector<PlacedPanel> stackColumn(float x0, float x1, float top, float bottom, float gap, float titleHeight,
                                     const std::vector<ColumnEntry>& entries);

class ReplayLayout {
public:
    static ReplayLayout& instance();

    // Once a frame before any panel: the area panels sit in (between the
    // replay's bar and its band). Places are worked out from the panels open
    // last frame.
    void beginFrame(ImVec2 areaMin, ImVec2 areaMax);

    // The frame for one panel. `title` is translated; `open` is its visible
    // flag (null: no close button). `height` is what the panel would like
    // this frame, in pixels at 100%; 0 takes its place's.
    awlui::ToolWindowFrame beginPanel(const char* key, const char* title, bool* open, float height = 0.0f);
    // A panel that sits beside another (the breakdown beside its meter):
    // left of `anchorKey`'s place, top aligned with it, `width` wide and down
    // to the area's bottom, at most `maxHeight`. When there isn't room for
    // the width it takes all there is left of the anchor.
    awlui::ToolWindowFrame beginPanelBeside(const char* key, const char* title, bool* open, const char* anchorKey,
                                            float width, float maxHeight);
    void endPanel();

    // A sheet: beside the right column, the area's height, one at a time in
    // Beginner (opening one closes the one there). When the room between the
    // columns is under `minWidth` it covers the right column instead. In
    // Free it is a window like any other, starting there.
    struct SheetSpec {
        const char* key = nullptr;
        const char* title = nullptr;
        float preferredWidth = 600.0f;   // at 100%
        float minWidth = 520.0f;
        bool* open = nullptr;
        float height = 0.0f;             // the body's, already scaled; 0: the area's height
    };
    awlui::ToolWindowFrame beginSheet(const SheetSpec& sheet);
    void endSheet() { endPanel(); }
    // For a sheet drawn some other way (the breakdown, beside its meter):
    // takes the sheet's spot, closing the others in Beginner when it has
    // just opened. Call before it begins, every frame it is open.
    void claimSheet(const char* key, std::function<void()> close);
    // The next panel begun comes to the front, as a window just opened should
    void focusNextPanel() { focusNext_ = true; }

    // A window for making notes about the map (Map notes): in Beginner it
    // takes the right column under the panels there, which fold to their
    // title rows while it is open and unfold when it closes, so the scene
    // stays in view. A folded panel's chevron still opens it; the window
    // then gets what is left, never under `minHeight`. In Free it is a
    // window like any other, first placed where Beginner puts it.
    struct AuthoringSpec {
        const char* key = nullptr;
        const char* title = nullptr;
        float minHeight = 300.0f;   // at 100%
        // Wider than the right column when it needs to be, up to two fifths
        // of the area; 0 for the column's own width
        float width = 0.0f;
        bool* open = nullptr;
    };
    awlui::ToolWindowFrame beginAuthoring(const AuthoringSpec& spec);
    void endAuthoring() { endPanel(); }

    LayoutMode mode() const;
    void setMode(LayoutMode mode);

private:
    ReplayLayout() = default;
    std::string idFor(const char* key) const;
    awlui::ToolWindowFrame begin(const char* key, const char* title, bool* open, float height, const ImVec2* besideMin,
                                 const ImVec2* besideMax, bool collapsible = true);
    float columnLeftEdge() const;
    float columnRightEdge() const;
    void place();

    ImVec2 areaMin_;
    ImVec2 areaMax_;
    // The frame beginFrame last ran in. A panel drawn in a frame without it
    // (the overlay, which has no replay) is Free.
    int frame_ = -1;
    // The panels drawn last frame, and the heights they asked for
    std::vector<std::string> shownLast_;
    std::vector<std::string> shownNow_;
    std::unordered_map<std::string, float> heights_;
    std::unordered_map<std::string, PlacedPanel> places_;
    std::string idBuffer_;
    bool focusNext_ = false;
    // Sheets that can be closed by another opening, by key
    std::unordered_map<std::string, std::function<void()>> sheetClosers_;
    // The authoring window open, and the panels it folded when it opened
    std::string authoringKey_;
    std::vector<std::string> foldedForAuthoring_;
    void unfoldAfterAuthoring();
};

} // namespace replay

#include "Core/ReplayLayout.h"
#include "Core/UnifiedSettings.h"
#include "Core/LocalizationManager.h"

#include <algorithm>

namespace replay {

namespace {

struct KnownPlace {
    const char* key;
    PanelPlace place;
};

// Heights and sizes at 100% text size
const KnownPlace kPlaces[] = {
    {"raidframes",    {Slot::Left, 0, 0, 240, 120}},
    {"enemygrid",     {Slot::Left, 1, 0, 240, 120}},
    {"player",        {Slot::Left, 3, 0, 240, 120}},
    {"buffs",         {Slot::Left, 4, 0, 96, 80}},
    {"debuffs",       {Slot::Left, 5, 0, 96, 80}},
    {"meter1",        {Slot::Right, 0, 0, 300, 160}},
    {"meter2",        {Slot::Right, 1, 0, 300, 160}},
    {"meter3",        {Slot::Right, 2, 0, 300, 160}},
    {"deaths",        {Slot::Right, 3, 0, 220, 120}},
    {"raidcds",       {Slot::Right, 4, 0, 408, 200}},
    {"raidcd1",       {Slot::Right, 5, 0, 220, 120}},
    {"raidcd2",       {Slot::Right, 6, 0, 220, 120}},
    {"raidcd3",       {Slot::Right, 7, 0, 220, 120}},
    {"minimap",       {Slot::Right, 8, 0, 392, 200}},
    {"playback",      {Slot::Bottom, 1, 720, 160, 120}},
    {"help",          {Slot::Centre, 0, 360, 380, 160}},
    {"settings",      {Slot::Centre, 0, 780, 700, 360}},
    {"spells",        {Slot::Centre, 0, 660, 600, 240}},
    {"mobweights",    {Slot::Centre, 0, 600, 600, 240}},
    {"auradebug",     {Slot::Centre, 0, 520, 420, 160}},
    {"breakdown",     {Slot::Centre, 0, 480, 680, 240}},
    {"deathrecap",    {Slot::Centre, 0, 1000, 650, 240}},
    {"annotations",   {Slot::Centre, 0, 560, 520, 200}},
    {"mapnotes",      {Slot::Centre, 0, 360, 636, 300}},
    {"look",          {Slot::Centre, 0, 640, 400, 160}},
};

constexpr float kMargin = 16.0f;
constexpr float kGap = 8.0f;

float columnWidth(Slot slot, float areaWidth, float s) {
    const bool narrow = areaWidth / s < 1200.0f;
    const float width = slot == Slot::Left ? (narrow ? 240.0f : 280.0f) : (narrow ? 300.0f : 360.0f);
    return std::min(width * s, areaWidth / 3.0f);
}

}  // namespace

PanelPlace placeOf(std::string_view key) {
    for (const KnownPlace& known : kPlaces) {
        if (key == known.key) return known.place;
    }
    return PanelPlace{Slot::Centre, 0, 480, 360, 120};
}

std::vector<std::string> knownPanelIds() {
    std::vector<std::string> ids;
    for (const KnownPlace& known : kPlaces) ids.push_back(std::string("###awl.") + known.key);
    return ids;
}

ReplayLayout& ReplayLayout::instance() {
    static ReplayLayout layout;
    return layout;
}

LayoutMode ReplayLayout::mode() const {
    return SettingsCache::instance().get().replayLayoutFree ? LayoutMode::Free : LayoutMode::Beginner;
}

void ReplayLayout::setMode(LayoutMode mode) {
    auto& cache = SettingsCache::instance();
    cache.get().replayLayoutFree = mode == LayoutMode::Free;
    cache.markDirty();
}

std::string ReplayLayout::idFor(const char* key) const {
    return std::string("###awl.") + key;
}

void ReplayLayout::beginFrame(ImVec2 areaMin, ImVec2 areaMax) {
    areaMin_ = areaMin;
    areaMax_ = areaMax;
    frame_ = awlui::FrameNumber();
    awlui::SetToolWindowArea(areaMin, areaMax);
    shownLast_.swap(shownNow_);
    shownNow_.clear();
    // The authoring window closed: the panels it folded open again
    if (!authoringKey_.empty() &&
        std::find(shownLast_.begin(), shownLast_.end(), authoringKey_) == shownLast_.end()) {
        unfoldAfterAuthoring();
    }
    place();
}

void ReplayLayout::unfoldAfterAuthoring() {
    for (const std::string& key : foldedForAuthoring_) awlui::SetToolWindowCollapsed(idFor(key.c_str()).c_str(), false);
    foldedForAuthoring_.clear();
    authoringKey_.clear();
}

awlui::ToolWindowFrame ReplayLayout::beginAuthoring(const AuthoringSpec& spec) {
    const float s = awlui::Scale();
    const bool inReplay = frame_ == awlui::FrameNumber();
    const bool beginner = inReplay && mode() == LayoutMode::Beginner;
    const std::string mine(spec.key);
    if (beginner && authoringKey_ != mine) {
        // Just opened: fold the right column's panels to their title rows
        if (!authoringKey_.empty()) unfoldAfterAuthoring();
        authoringKey_ = mine;
        for (const std::string& key : shownLast_) {
            if (placeOf(key).slot != Slot::Right) continue;
            const std::string id = idFor(key.c_str());
            if (awlui::ToolWindowCollapsed(id.c_str())) continue;
            awlui::SetToolWindowCollapsed(id.c_str(), true);
            foldedForAuthoring_.push_back(key);
        }
        // Placed from the folded rows from the next frame on
        place();
    } else if (!beginner && authoringKey_ == mine) {
        // Switched to Free while open: nothing stays folded on its account
        unfoldAfterAuthoring();
    }

    // Under the last panel of the right column, to the area's bottom
    const float margin = kMargin * s;
    const float gap = kGap * s;
    const float x1 = areaMax_.x - margin;
    const float wide = std::min(spec.width * s, (areaMax_.x - areaMin_.x) * 0.4f);
    const float x0 = std::min(columnRightEdge(), x1 - wide);
    const float bottom = areaMax_.y - margin;
    float top = areaMin_.y + margin;
    for (const auto& [key, placed] : places_) {
        if (placeOf(key).slot == Slot::Right) top = std::max(top, placed.max.y + gap);
    }
    top = std::min(top, bottom - spec.minHeight * s);
    top = std::max(top, areaMin_.y + margin);
    const ImVec2 min(x0, top);
    const ImVec2 max(x1, bottom);
    return begin(spec.key, spec.title, spec.open, 0.0f, &min, &max, false);
}

void ReplayLayout::place() {
    places_.clear();
    const float s = awlui::Scale();
    const float margin = kMargin * s;
    const float areaW = areaMax_.x - areaMin_.x;
    const float titleH = awlui::ToolWindowTitleHeight();
    const float top = areaMin_.y + margin;
    const float bottom = areaMax_.y - margin;

    // The columns, from the panels open last frame
    std::vector<std::pair<int, ColumnEntry>> left;
    std::vector<std::pair<int, ColumnEntry>> right;
    for (const std::string& key : shownLast_) {
        const PanelPlace place = placeOf(key);
        if (place.slot != Slot::Left && place.slot != Slot::Right) continue;
        const auto asked = heights_.find(key);
        ColumnEntry entry;
        entry.key = key;
        entry.height = (asked != heights_.end() && asked->second > 0.0f ? asked->second : place.height) * s;
        entry.minHeight = place.minHeight * s;
        entry.collapsed = awlui::ToolWindowCollapsed(idFor(key.c_str()).c_str());
        (place.slot == Slot::Left ? left : right).push_back({place.order, entry});
    }
    const auto column = [&](std::vector<std::pair<int, ColumnEntry>>& panels, float x0, float x1) {
        std::stable_sort(panels.begin(), panels.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<ColumnEntry> entries;
        for (auto& [order, entry] : panels) entries.push_back(entry);
        for (PlacedPanel& placed : stackColumn(x0, x1, top, bottom, kGap * s, titleH, entries)) {
            places_[placed.key] = placed;
        }
    };
    const float leftW = columnWidth(Slot::Left, areaW, s);
    const float rightW = columnWidth(Slot::Right, areaW, s);
    column(left, areaMin_.x + margin, areaMin_.x + margin + leftW);
    column(right, areaMax_.x - margin - rightW, areaMax_.x - margin);
}

awlui::ToolWindowFrame ReplayLayout::beginPanel(const char* key, const char* title, bool* open, float height) {
    return begin(key, title, open, height, nullptr, nullptr);
}

awlui::ToolWindowFrame ReplayLayout::beginPanelBeside(const char* key, const char* title, bool* open,
                                                      const char* anchorKey, float width, float maxHeight) {
    const auto anchor = anchorKey ? places_.find(anchorKey) : places_.end();
    if (anchor == places_.end()) return begin(key, title, open, 0.0f, nullptr, nullptr);
    const float s = awlui::Scale();
    const float margin = kMargin * s;
    const float gap = kGap * s;
    const float right = anchor->second.min.x - gap;
    const float left = std::max(areaMin_.x + margin, right - width);
    const float top = anchor->second.min.y;
    const float bottom = std::min(areaMax_.y - margin, top + maxHeight);
    const ImVec2 min(left, top);
    const ImVec2 max(right, std::max(bottom, top + 120.0f * s));
    return begin(key, title, open, 0.0f, &min, &max);
}

float ReplayLayout::columnLeftEdge() const {
    const float s = awlui::Scale();
    return areaMin_.x + kMargin * s + columnWidth(Slot::Left, areaMax_.x - areaMin_.x, s);
}

float ReplayLayout::columnRightEdge() const {
    const float s = awlui::Scale();
    return areaMax_.x - kMargin * s - columnWidth(Slot::Right, areaMax_.x - areaMin_.x, s);
}

void ReplayLayout::claimSheet(const char* key, std::function<void()> close) {
    const std::string mine(key);
    sheetClosers_[mine] = std::move(close);
    const bool justOpened = std::find(shownLast_.begin(), shownLast_.end(), mine) == shownLast_.end();
    if (!justOpened || mode() != LayoutMode::Beginner) return;
    for (auto& [other, closeOther] : sheetClosers_) {
        if (other == mine || !closeOther) continue;
        if (std::find(shownLast_.begin(), shownLast_.end(), other) != shownLast_.end()) closeOther();
    }
}

awlui::ToolWindowFrame ReplayLayout::beginSheet(const SheetSpec& sheet) {
    bool* open = sheet.open;
    claimSheet(sheet.key, [open]() {
        if (open) *open = false;
    });
    const float s = awlui::Scale();
    const bool inReplay = frame_ == awlui::FrameNumber();
    if (!inReplay) return begin(sheet.key, sheet.title, sheet.open, 0.0f, nullptr, nullptr, false);
    const float margin = kMargin * s;
    const float gap = kGap * s;
    const float leftEdge = columnLeftEdge() + gap;
    float right = columnRightEdge() - gap;
    // No room between the columns: over the right column
    if (right - leftEdge < sheet.minWidth * s) right = areaMax_.x - margin;
    const float left = std::max(leftEdge, right - sheet.preferredWidth * s);
    const ImVec2 min(left, areaMin_.y + margin);
    float bottom = areaMax_.y - margin;
    // As tall as its rows, from the top, when it says how tall that is
    if (sheet.height > 0.0f) bottom = std::min(bottom, min.y + awlui::ToolWindowTitleHeight() + sheet.height);
    const ImVec2 max(right, bottom);
    return begin(sheet.key, sheet.title, sheet.open, 0.0f, &min, &max, false);
}

awlui::ToolWindowFrame ReplayLayout::begin(const char* key, const char* title, bool* open, float height,
                                           const ImVec2* besideMin, const ImVec2* besideMax, bool collapsible) {
    const float s = awlui::Scale();
    const PanelPlace place = placeOf(key);
    if (height > 0.0f) heights_[key] = height;
    const bool inReplay = frame_ == awlui::FrameNumber();
    if (!inReplay) {
        const ImVec2 origin = awlui::PageOrigin();
        const ImVec2 pageSize = awlui::PageSize();
        areaMin_ = origin;
        areaMax_ = ImVec2(origin.x + pageSize.x, origin.y + pageSize.y);
    }
    shownNow_.emplace_back(key);
    // The columns were stacked from the panels open last frame. One that just
    // opened gets its slot now: in Free its first place is the one it keeps.
    if (inReplay && (place.slot == Slot::Left || place.slot == Slot::Right) && !places_.contains(key)) {
        shownLast_.emplace_back(key);
        this->place();
    }

    idBuffer_ = idFor(key);
    awlui::ToolWindowSpec spec;
    spec.id = idBuffer_.c_str();
    spec.title = title;
    spec.open = open;
    spec.collapsible = collapsible;
    spec.lockedTip = L("layout.locked_tip");
    spec.minSize = ImVec2((key == std::string_view("mapnotes") ? 360.0f : 200.0f) * s, place.minHeight * s);

    // Where Beginner puts it: its column slot, or centred / along the bottom
    const float margin = kMargin * s;
    ImVec2 placeMin;
    ImVec2 placeMax;
    const std::string_view keyView(key);
    if (besideMin && besideMax) {
        placeMin = *besideMin;
        placeMax = *besideMax;
    } else if (keyView.size() == 7 && keyView.starts_with("raidcd") && keyView[6] >= '1' && keyView[6] <= '3') {
        // Raid cooldowns' groups side by side (Free), 300 wide, ending at the
        // right column's edge
        const int fromRight = '3' - keyView[6];
        const float w = 300.0f * s;
        const float right = areaMax_.x - margin - static_cast<float>(fromRight) * (w + kGap * s);
        placeMin = ImVec2(right - w, areaMin_.y + margin);
        placeMax = ImVec2(right, areaMax_.y - margin);
    } else if (const auto it = places_.find(key); it != places_.end()) {
        placeMin = it->second.min;
        placeMax = it->second.max;
    } else {
        const float areaW = areaMax_.x - areaMin_.x;
        const float areaH = areaMax_.y - areaMin_.y;
        const float w = std::min(place.width * s, areaW - 2.0f * margin);
        const float h = std::min((height > 0.0f ? height : place.height) * s, areaH - 2.0f * margin);
        const float x = areaMin_.x + (areaW - w) * 0.5f;
        const float y = place.slot == Slot::Bottom ? areaMax_.y - margin - h : areaMin_.y + (areaH - h) * 0.5f;
        placeMin = ImVec2(x, y);
        placeMax = ImVec2(x + w, y + h);
    }
    spec.placeMin = placeMin;
    spec.placeMax = placeMax;
    spec.firstSize = ImVec2(placeMax.x - placeMin.x, placeMax.y - placeMin.y);
    spec.layout = inReplay && mode() == LayoutMode::Beginner ? awlui::ToolWindowLayout::Fixed
                                                              : awlui::ToolWindowLayout::Free;
    spec.focus = focusNext_;
    focusNext_ = false;
    return awlui::BeginToolWindow(spec);
}

void ReplayLayout::endPanel() {
    awlui::EndToolWindow();
}

} // namespace replay

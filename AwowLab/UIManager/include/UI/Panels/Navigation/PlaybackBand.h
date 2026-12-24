#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <imgui.h>

class PlaybackController;
class DeathDatabase;
class BossTimerStrip;
class SpellIconLoader;
struct CameraSettings;
struct BossTimerSettings;

// The replay's Playback: a band along the bottom of the window, in the place
// Play Along's practice band takes while practising. One line of transport,
// time, the next boss casts, Follow, Top-down, speed and the band's menu;
// under it the pull on one time axis, with the boss casts, deaths and phases
// on it and a playhead to drag. The menu's Boss casts shown… picks which
// enemy casts the lane and the Next line show.
//
// Saving a snapshot is a mode of the band: the range is picked on the
// timeline, and Save snapshot… asks the window manager to write it.
class PlaybackBand {
public:
    struct Inputs {
        PlaybackController* playback = nullptr;
        const DeathDatabase* deaths = nullptr;
        BossTimerStrip* bossCasts = nullptr;
        BossTimerSettings* bossSettings = nullptr;   // its `enabled` shows the boss lane
        CameraSettings* camera = nullptr;
        SpellIconLoader* icons = nullptr;
        const std::vector<int32_t>* phaseStarts = nullptr;   // log times of the second and later phases
        // While Map notes is open on an ability: its casts ringed, the other
        // boss casts faded (0: none)
        uint32_t previewSpellId = 0;
    };

    void render(const Inputs& inputs);

    // The band's height this frame: grows a row when the boss casts need one
    float height() const;

    // Picking a snapshot's range: 15 s round the playhead to start with,
    // inside the pull. Times are log times.
    void beginPickRange(int32_t nowMs, int32_t pullStartMs, int32_t pullEndMs);
    void endPickRange() { picking_ = false; }
    bool picking() const { return picking_; }

    // The range to save, once, after Save snapshot… or Enter (log times)
    struct SaveRequest {
        int32_t fromMs = 0;
        int32_t toMs = 0;
    };
    std::optional<SaveRequest> takeSaveRequest() {
        auto request = saveRequest_;
        saveRequest_.reset();
        return request;
    }

    // A scrub drag is under way: warnings wait for it to end
    bool scrubbing() const { return scrubbing_; }

    // The middle of the first boss cast after the playhead, as last drawn
    std::optional<ImVec2> nextCastPoint() const { return nextCastPoint_; }

    // The band's settings changed (its menu, Boss casts shown): save them,
    // once
    bool takeSettingsChanged() { return std::exchange(settingsChanged_, false); }
    // Opens Boss casts shown, as its menu item does (the next frame)
    void openBossCastsShown() { openShownNext_ = true; }

private:
    void renderPickLine(const Inputs& in, float left, float right, float midY, int32_t start, int32_t length);
    // The next boss casts between `left` and `right` on the top line
    void renderNext(const Inputs& in, float left, float right, float midY, int32_t start, int32_t now);
    void renderMenu(const Inputs& in);
    void renderBossCastsShown(const Inputs& in, ImVec2 anchorMin, ImVec2 anchorMax, float maxHeight);

    int bossRows_ = 1;
    bool wasPlayingBeforeDrag_ = false;
    bool scrubbing_ = false;
    bool picking_ = false;
    // The range while picking, from the pull's start
    int32_t pickFromMs_ = 0;
    int32_t pickToMs_ = 0;
    std::optional<SaveRequest> saveRequest_;
    std::optional<ImVec2> nextCastPoint_;
    bool settingsChanged_ = false;
    bool openShownNext_ = false;
    // Boss casts shown: its search, which enemies are open, and its question
    char shownSearch_[64] = {};
    std::unordered_map<uint32_t, bool> enemyOpen_;
    bool askDefaults_ = false;
    ImVec2 moreMin_;
    ImVec2 moreMax_;
};

#pragma once
#include "Core/Plan/PlanDesk.h"
#include "imgui.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class PlaybackController;
class SpellIconLoader;

namespace planner {

double nowOf(const PlaybackController& playback);        // seconds into the plan
void goTo(PlaybackController& playback, double seconds);   // and stay there

// The band along the bottom of an open plan: play, the time and the key frames, and under them the fight on one axis with
// the boss's casts and a row for everybody who is told to go somewhere. A click picks what is there, dragging it changes
// when it is.
class PlanTimeline {
public:
    // A button's menu is drawn in the band's window: whether it was just pressed, and where the button is
    using Menu = std::function<void(bool pressed, ImVec2 min, ImVec2 max)>;
    struct Inputs {
        fight_plan::PlanDesk& desk;
        const fight_plan::FightPlan& plan;
        const fight_plan::PlanSheet& sheet;
        const fight_plan::Picked& picked;
        PlaybackController& playback;
        SpellIconLoader* icons = nullptr;
        bool& topDown;
        std::optional<size_t> only;      // the player whose part is shown
        std::optional<fight_plan::Stretch>& repeat;   // the stretch to be repeated, when somebody is choosing one
        std::function<void(double)> goTo;   // also past the end of the fight as it was
        Menu addCast, groups;            // no addCast: it can be added elsewhere
        std::function<void()> startRepeat;
        std::function<void(const fight_plan::SheetCast&)> castTip;
        const std::vector<uint16_t>& rooms;  // of the fight, that there are pictures of
    };

    // Works out how high the band is this frame; before render()
    void layOut(const Inputs& in);
    float height() const { return height_; }
    void render(const Inputs& in);
    // Asks for the name and the room of the stage that begins then
    void askStage(double at) { asked_ = at; }
    // Something on it is being moved
    bool dragging() const { return grab_ && grab_->moved; }

private:
    // What the mouse is on
    struct Hit {
        enum class On : uint8_t { Cast, Frame, End, Death, Stage };
        On on;
        size_t index;                    // of the plan's casts, moves, deaths or stages
        std::string says;
        double at = 0;                   // where a click goes
        bool moves = true;
        ImVec2 min, max;
    };
    struct Grab {
        Hit hit;
        double from = 0;                 // when it was
        float pressedAt = 0;             // of the mouse
        bool moved = false;
        double to = 0;
    };
    void drawControls(const Inputs& in, float left, float right, float midY);
    void drawStages(const Inputs& in, float top, float bottom);
    void openStage(const Inputs& in, size_t index, ImVec2 min, ImVec2 max);
    void drawStageMenu(const Inputs& in);
    void drawCasts(const Inputs& in, float top);
    void drawRows(const Inputs& in, float left, float right, float top);
    void drawFrame(const Inputs& in, const fight_plan::SheetFrame& frame, const std::string& who, float rowTop, bool dim);
    void hit(Hit::On on, size_t index, ImVec2 min, ImVec2 max, std::string says, double at, bool moves = true);
    void useMarks(const Inputs& in, float railY, float bandTop);
    void pick(const Inputs& in, const Hit& hit) const;
    double snapped(const Inputs& in, const Hit& hit, double seconds) const;
    float xAt(double seconds) const;
    bool isShown(double from, double to) const { return to >= from_ && from <= from_ + span_; }
    void follow(double now);             // the white line, when it leaves what is shown
    void useWheel(const PlaybackController& playback, ImVec2 min, ImVec2 max);
    void drawWhole(double now, float y); // which part of the fight is shown

    float height_ = 0;
    float x0_ = 0, x1_ = 0;              // where what is shown begins and ends
    double seconds_ = 1;                 // the whole fight
    double from_ = 0, span_ = 0;         // seconds that are shown
    double wanted_ = 0;                  // how many somebody asked for; 0: as many as there is room for
    double followed_ = -1;               // where the white line was
    bool wholeHeld_ = false;
    std::vector<int> castRows_;          // the row of each cast
    float castRow_ = 0.0f;               // how tall a lane of casts is; less when there is little room
    int castLanes_ = 1;
    bool rowsOpen_ = false;              // a row for everybody who goes somewhere, for when exactly
    int shownRows_ = 0;
    int firstRow_ = 0;
    std::optional<Hit> hit_;
    std::optional<Grab> grab_;
    uint64_t lengthTyped_ = UINT64_MAX;       // the version with the length that is being typed
    bool wasPlaying_ = false;            // before the playhead was dragged
    size_t stage_ = 0;                   // whose menu is open
    ImVec2 stageMin_, stageMax_;
    std::optional<double> asked_;        // whose menu is to open
    bool fresh_ = false;                 // it has just been opened
    char stageName_[96]{};
    bool naming_ = false;                // it was typed into since the menu opened
};

}  // namespace planner

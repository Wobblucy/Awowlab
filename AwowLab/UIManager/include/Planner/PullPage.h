#pragma once
#include "Core/Plan/PlanSheet.h"
#include "Core/Plan/PlanFromPull.h"
#include "UI/LandingPage/PullList.h"
#include "imgui.h"

#include <climits>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class ReportStrip;
namespace warcraftlogs { class ResponseCache; }

namespace planner {

// The part of the planner's page where a plan begins with a pull: which one, and then how much of it. The app reads the
// pull in between, the way it does for a replay.
class PullPage {
public:
    PullPage();
    ~PullPage();
    PullPage(const PullPage&) = delete;
    PullPage& operator=(const PullPage&) = delete;

    // Which reports are on this PC, so those are known to need no sign-in. May be null.
    void setReports(warcraftlogs::ResponseCache* reports) { reports_ = reports; }

    // Lists the raid pulls the app knows: all, or those of one boss
    void open(uint32_t encounter = 0, std::string boss = {});

    // The pull to read: of a combat log or of a report. Without a start or a fight the app asks which one.
    struct Wish {
        std::string log;
        int32_t startMs = INT32_MIN;
        std::string report;              // a link or a code
        int32_t fight = -1;
        std::string token;
        std::optional<uint32_t> lastOf;  // of the log its last pull of this boss; with 0, of any
    };
    std::optional<Wish> takeWish() { return std::exchange(wish_, std::nullopt); }
    bool wishes() const { return wish_.has_value(); }
    // How it went
    void take(fight_plan::PullSketch sketch, Wish from);
    // What to read to have the same pull again, without asking which
    const Wish& source() const { return source_; }
    void fail(std::string why);
    void reportFailed();                 // for the reason WclLoadFailure has
    void forget() { sketch_.reset(); }
    const fight_plan::PullSketch* sketch() const { return sketch_ ? &*sketch_ : nullptr; }
    std::optional<fight_plan::PullSketch> takeSketch() { return std::exchange(sketch_, std::nullopt); }
    bool has() const { return sketch_.has_value(); }

    // The strip under the title that a link brings up when something is to be settled first. It wants to be drawn each
    // time, also when it has no height.
    float stripHeight() const;
    void drawStrip(ImVec2 min, ImVec2 max, float margin);
    void drawChoice(ImVec2 min, ImVec2 max, const char* hint);
    // How much of the pull, and what comes along with that; true when it changed
    bool drawPull(const fight_plan::PlanSheet& sheet, float width);

    fight_plan::FightPlan plan() const;
    // Names it shows, once
    std::vector<std::string> takeNewNames() { return std::exchange(newNames_, {}); }

private:
    // What to make a plan of, in ms: the whole pull, a stage, or the change from one stage to the next
    struct Part {
        std::string name;
        int32_t from = 0, until = 0;
        bool change = false;
        int32_t first = 0, at = 0, last = 0;     // the two stages it is about
    };
    std::vector<Part> parts() const;
    void submit();
    void wishForLink();

    warcraftlogs::ResponseCache* reports_ = nullptr;
    std::unique_ptr<ReportStrip> strip_;
    char link_[256]{};
    std::string lastLink_;
    PullList pulls_;
    bool any_ = false;
    uint32_t encounter_ = 0;             // the only boss that is asked for
    std::string boss_;
    std::optional<Wish> wish_;
    Wish source_;
    std::string problem_;
    std::optional<fight_plan::PullSketch> sketch_;
    int32_t fromMs_ = 0, untilMs_ = 0;
    std::vector<std::string> newNames_;
};

}  // namespace planner

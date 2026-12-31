#pragma once
#include "Core/Plan/PlanEdit.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace fight_plan {

// What a change was, for the words on the undo button
enum class Did : uint8_t {
    Move, Shape, Crowd, Time, Arrival, Back, RemoveMove, AddCast, MoveCast, Aim, Caster, CastLength, RemoveCast, Jobs, Group,
    Stage, Repeat, Paste, Rename, Death, Keep, File, Body, Marker, Ignore, Between, Note, Take, Character, Health, Effect, Length, Count
};

// A plan while somebody works on it: the version on the table with all that is worked out from it, and the ones before
// it. A change that would leave a file the app can't read is not made.
class PlanDesk {
public:
    // Nothing in it changes once it is there, so a replay can go on pointing into it after the next one is made
    struct Version {
        FightPlan plan;
        PlannedFight fight;
        std::unique_ptr<PlanSheet> sheet;
    };
    using Edit = std::function<void(FightPlan&)>;

    explicit PlanDesk(FightPlan plan);

    const std::shared_ptr<Version>& now() const { return now_; }
    const FightPlan& plan() const { return now_->plan; }
    const PlanSheet& sheet() const { return *now_->sheet; }

    Picked picked;                       // goes back along with a change

    // One change. `t` is the moment on the timeline, to go back to. False when nothing came of it. With `more` it is
    // part of the last one when that was of the same kind, as a number that is counted up is one change.
    bool change(Did what, double t, const Edit& edit, bool more = false);

    // A change while the mouse is held. Every try starts from the plan as it was when it began.
    void begin(Did what, double t);
    bool attempt(const Edit& edit);
    bool finish();                       // false when it ended where it began
    void cancel();
    bool open() const { return open_.has_value(); }
    std::optional<Did> doing() const { return open_ ? std::optional(open_->what) : std::nullopt; }
    // What the change under way started from
    const Version& before() const { return open_ ? *open_->from : *now_; }

    // Takes a change back or makes it again; the moment it was made at
    std::optional<double> undo();
    std::optional<double> redo();
    std::optional<Did> nextUndo() const { return undo_.empty() ? std::nullopt : std::optional(undo_.back().what); }
    std::optional<Did> nextRedo() const { return redo_.empty() ? std::nullopt : std::optional(redo_.back().what); }

    // Another version of the file. It can be taken back too.
    void replace(FightPlan plan, double t);

    // Goes up with every version that is meant to be kept, so not while the mouse is held
    uint64_t revision() const { return revision_; }
    // Why the last change wasn't made, once; empty when it was
    std::string takeRefusal() { return std::exchange(refusal_, {}); }

private:
    struct Step {
        Did what;
        double t;
        Picked picked;
        FightPlan plan;
    };
    struct Open {
        Did what;
        double t;
        Picked picked;
        std::shared_ptr<Version> from;
    };
    static std::shared_ptr<Version> versionOf(FightPlan plan);
    std::shared_ptr<Version> edited(const Edit& edit, const Version& from);
    void remember(Step step, bool more = false);
    std::optional<double> swap(std::deque<Step>& from, std::deque<Step>& to);
    void forgetPicked();

    std::shared_ptr<Version> now_;
    std::deque<Step> undo_, redo_;
    std::optional<Open> open_;
    uint64_t revision_ = 0;
    std::string refusal_;
};

}  // namespace fight_plan

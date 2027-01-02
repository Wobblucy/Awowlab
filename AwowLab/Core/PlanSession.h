#pragma once
#include "Core/EncounterDataLoader.h"
#include "Core/Plan/PlanDesk.h"
#include "Core/Plan/PlanLinks.h"
#include "Core/Plan/PlanSheet.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanNames.h"
#include "UIManager/include/Planner/PlanView.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class UIManager;

// A plan as a replay like that of any pull. It has to live while the replay is on the screen.
class PlanReplay {
public:
    // `shared`: the text of the same plan as it may be given away, which is what a snapshot of it is made from
    PlanReplay(UIManager& ui, fight_plan::FightPlan plan, const std::string& shared);
    ~PlanReplay();

    PlanReplay(const PlanReplay&) = delete;
    PlanReplay& operator=(const PlanReplay&) = delete;

    // The pull with the names it may be given away with
    const ExtractedData* toShare();

private:
    UIManager& ui_;
    fight_plan::FightPlan plan_;
    fight_plan::PlannedFight fight_;
    std::optional<fight_plan::PlanSheet> sheet_;
    std::vector<fight_plan::Ring> rings_;
    DatabaseBundle bundle_;
    std::optional<fight_plan::FightPlan> shared_;
    std::optional<fight_plan::PlannedFight> sharedFight_;
};

// What a plan wants, over the replay of a pull. The replay is the one any pull has.
class PlanOverPull {
public:
    PlanOverPull(UIManager& ui, fight_plan::FightPlan plan, fight_plan::PullSketch pull);
    ~PlanOverPull();

    PlanOverPull(const PlanOverPull&) = delete;
    PlanOverPull& operator=(const PlanOverPull&) = delete;

private:
    UIManager& ui_;
    fight_plan::FightPlan plan_;
    fight_plan::PullSketch pull_;
    fight_plan::PlanSheet sheet_;
    fight_plan::PlanCheck check_;
};

// A fight plan open in the planner's view. What is changed there goes into the file by itself, without anybody's real
// name, and what somebody else writes into the file comes to the view. The replay loads each new version in place of the one on screen; the camera, the
// clock and the bosses' models stay as they are.
class PlanSession {
public:
    // `fresh`: the file was made for a new plan, and goes again when nothing is done with it
    PlanSession(UIManager& ui, std::filesystem::path file, bool fresh, fight_plan::NameBook& names);
    // Takes the plan off the screen, saved
    ~PlanSession();

    // Saves what isn't yet. When that can't be done: what to tell whoever made it, and where a copy is.
    std::string leave();

    PlanSession(const PlanSession&) = delete;
    PlanSession& operator=(const PlanSession&) = delete;

    // Reads the file and shows the plan, or says what is wrong with it
    std::expected<void, std::string> open();

    // Loads and saves what is new. Before each picture.
    void follow(double now);

    const fight_plan::FightPlan& plan() const { return desk_->plan(); }
    // The plan and the moment it was at, when somebody asked for it as a replay
    struct Watch {
        fight_plan::FightPlan plan;
        double at = 0;
    };
    std::optional<Watch> toWatch() const;
    void setRaids(std::vector<planner::RaidMenu::Raid> raids) { view_.setRaids(std::move(raids)); }
    bool wantsPull() const { return view_.wantsPull(); }
    void holdAgainst(fight_plan::PullSketch pull, std::optional<size_t> miss) { view_.holdAgainst(std::move(pull), miss); }
    std::optional<double> wantsPullReplay() const { return view_.wantsPullReplay(); }
    std::optional<size_t> miss() const { return view_.miss(); }
    bool holdsPull() const { return view_.holdsPull(); }
    void offerNight(size_t pulls) { view_.offerNight(pulls); }
    bool wantsNight() const { return view_.wantsNight(); }
    void holdNight(planner::PlanView::Night night) { view_.holdNight(std::move(night)); }
    bool holdsNight() const { return view_.holdsNight(); }

private:
    using Version = fight_plan::PlanDesk::Version;
    // The replay points into both
    struct Loaded {
        std::shared_ptr<Version> version;
        DatabaseBundle bundle;
    };
    void load(std::shared_ptr<Version> version);
    bool save();
    void saveSoon(double now);

    UIManager& ui_;
    fight_plan::NameBook& names_;
    std::filesystem::path file_;
    bool fresh_;
    bool left_ = false;
    std::optional<fight_plan::PlanFollower> follower_;
    std::unique_ptr<fight_plan::PlanDesk> desk_;
    uint64_t saved_ = 0;                 // the desk's revision that is in the file
    uint64_t seen_ = 0;                  // the last one that was noticed,
    double saveAt_ = 0;                  // and when it is to be saved
    std::unique_ptr<Loaded> loaded_;
    planner::PlanView view_;
};

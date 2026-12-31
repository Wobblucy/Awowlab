#pragma once
#include "Core/Plan/NewPlan.h"
#include "Core/Plan/PlanSheet.h"
#include "Core/Plan/PlanShelf.h"
#include "Planner/BossBook.h"
#include "Planner/PullPage.h"
#include "Planner/RaidMenu.h"
#include "Planner/ShareMenu.h"
#include "imgui.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace planner {

// The Fight Planner's own page: the plans on this PC, and what the one under the mouse looks like. A click opens it. New
// ones start empty or with a pull from a log.
class PlannerScreen {
public:
    // Who is in the other plans, for one that is for the same raid. Those with the same people are one.
    std::vector<RaidMenu::Raid> raids(const std::filesystem::path& except);

    PlannerScreen(std::filesystem::path folder, fight_plan::NameBook& names);

    // A picture of a boss's floor from above, north up, and where in the world its edges are
    struct Floor {
        ImTextureID texture{};
        float minX = 0, maxX = 0, minY = 0, maxY = 0;
    };
    void setFloors(std::function<std::optional<Floor>(uint32_t encounter)> floors) {
        floors_ = std::move(floors);
        preview_.reset();
    }

    // Looks for plans again; while the page is open it does so by itself
    void refresh();
    // Puts a file on the list, from wherever it is, and has the page show it from then on
    void remember(const std::filesystem::path& file);
    // A plan that comes from outside; what was downloaded gets a copy among the others, which is the one to open
    std::filesystem::path bring(const std::filesystem::path& file);
    // Says what is wrong with this one
    void explain(const std::filesystem::path& file);

    // Has the page ask for a pull to hold against this plan. It opens the plan again once there is one.
    void askForPull(const std::filesystem::path& file, uint32_t encounter, std::string boss);
    // That pull; once
    std::optional<fight_plan::PullSketch> takePull() { return std::exchange(checked_, std::nullopt); }

    enum class Outcome : uint8_t { Stay, Leave, Open, Read };
    Outcome render();
    void setIcons(const SpellIconLoader* icons) { icons_ = icons; }     // for pages made here
    // After Outcome::Read: which pull to read, and what to tell how that went
    PullPage& pulls() { return pulls_; }
    void pullIsThere() {
        if (form_) redraft();
    }
    // After Outcome::Open
    const std::filesystem::path& picked() const { return picked_; }
    // Whether that is a new plan, made just now; once
    bool takeFresh() { return std::exchange(fresh_, false); }

    // Names the page began to show since the last call; their Chinese, Japanese or Korean glyphs are loaded between frames
    std::vector<std::string> takeNewNames() { return std::exchange(newNames_, {}); }

private:
    using Entry = fight_plan::PlanShelf::Entry;
    // A plan as it begins, for the picture of it
    struct Preview {
        std::filesystem::path file;
        std::filesystem::file_time_type written;
        fight_plan::FightPlan plan;
        fight_plan::PlannedFight fight;
        std::unique_ptr<fight_plan::PlanSheet> sheet;
        std::optional<Floor> floor;
    };

    const Entry* shown();
    // Opens it. An example is copied among the player's own plans first.
    void pick(const Entry& entry);
    bool isExample(const Entry& entry) const { return entry.file.parent_path() == examples_.folder(); }
    void drawList(ImVec2 min, ImVec2 max);
    void drawRow(const Entry& entry, float width);
    void drawBroken(const Entry& entry, float width);
    void drawFacts(const Entry& entry, ImVec2 min, ImVec2 max);
    void drawPreview(const Entry& entry, ImVec2 min, ImVec2 max);
    void openFile();

    // What a new plan is to be
    struct Form {
        bool fromLog = false;
        size_t boss = 0;                 // of fight_plan::raidBosses()
        size_t stage = 0;                // of `stages`
        int difficulty = 2;              // Normal, Heroic, Mythic
        int32_t raid[4] = {2, 4, 6, 8};
        std::string problem;
        std::vector<BossBook::Stage> stages;     // of that boss, without what is in them
        bool filled = true;              // with what the boss casts, when that is known
        std::optional<fight_plan::FightPlan> timeline;   // which may be of another difficulty
        Entry draft;                     // the plan as it would begin
    };
    void openForm();
    void chooseBoss(size_t boss);
    void readTimeline();                 // of the boss and difficulty that are chosen
    void redraft();
    void drawForm(ImVec2 min, ImVec2 max);
    void drawEmptyForm(float width);
    void drawPullForm(float width);
    // The end of both: the button that makes the plan, and the way out. False when the form is gone.
    bool drawStart(const char* label, bool possible, float width);
    void start();
    const Preview& previewOf(const Entry& entry);
    void addLetters(std::string text);

    // A text of a plan as it may be shown
    std::string shownAs(const std::string& text) const;
    std::string titleOf(const fight_plan::FightPlan& plan) const { return shownAs(plan.name.empty() ? plan.encounterName : plan.name); }

    fight_plan::NameBook& names_;
    fight_plan::PlanShelf shelf_;
    fight_plan::PlanShelf examples_;     // that come with the app
    double looked_ = 0;
    std::function<std::optional<Floor>(uint32_t)> floors_;
    std::filesystem::path shown_;        // in the middle of the page
    std::filesystem::path unfolded_;     // what is wrong with it is shown
    std::filesystem::path picked_;
    bool open_ = false;
    bool fresh_ = false;
    std::optional<Form> form_;
    std::filesystem::path checks_;       // the plan a pull is picked for, while one is,
    uint32_t checksFor_ = 0;             // and its boss
    std::optional<fight_plan::PullSketch> checked_;
    PullPage pulls_;
    std::unique_ptr<Preview> preview_;
    ShareMenu share_;
    const SpellIconLoader* icons_ = nullptr;
    std::vector<std::string> newNames_;
    std::unordered_set<std::string> seenNames_;
};

}  // namespace planner

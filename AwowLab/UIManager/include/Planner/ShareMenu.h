#pragma once
#include "Core/Plan/PlanForGame.h"
#include "Core/Plan/PlanNames.h"
#include "imgui.h"

#include <filesystem>
#include <optional>

class SpellIconLoader;

namespace planner {

// Gives a plan away: a page to look at, a copy in a file of its own, without real names unless somebody wants them in it, or a text for the
// addon in the game
class ShareMenu {
public:
    void open() { asked_ = true; }
    // The panel, beside the button that opens it. True when they want steps out of a copy they got back.
    bool draw(const fight_plan::FightPlan& plan, const fight_plan::NameBook& names, const SpellIconLoader* icons, ImVec2 buttonMin, ImVec2 buttonMax);

private:
    void save(const fight_plan::FightPlan& plan, const fight_plan::NameBook& names, const SpellIconLoader* icons, bool page);

    bool asked_ = false;
    int real_ = 0;
    std::optional<size_t> stage_;        // that a page is about; none: the whole fight
    std::optional<std::filesystem::path> saved_;
    bool savedPage_ = false;             // and it can be looked at in the browser
    bool failed_ = false;
    enum class ForGame : uint8_t { No, Copied, TooLong };
    ForGame forGame_ = ForGame::No;
    struct {
        bool copied = false;
        int lines = 0, nameless = 0;
    } reminders_;
};

// Leads to the addon that shows what is copied for the game
void addonButton();

// How big enemies are and what with the game draws them, from the app's data
std::optional<fight_plan::GameLook> gameLook(uint32_t npc, uint32_t body);

// How players are shown, for a stream or a screenshot. The same for every plan.
enum class NamesShown : uint8_t { Real, StandIns, None };
NamesShown namesShown();
void showNamesAs(NamesShown how);

}  // namespace planner

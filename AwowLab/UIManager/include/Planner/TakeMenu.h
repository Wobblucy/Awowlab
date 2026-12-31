#pragma once
#include "Core/Plan/PlanDesk.h"
#include "Core/Plan/PlanTake.h"
#include "imgui.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class SpellIconLoader;

namespace fight_plan {
class NameBook;
}

namespace planner {

// Somebody else worked on a copy of the plan: which of their steps to have here
class TakeMenu {
public:
    TakeMenu();
    ~TakeMenu();

    // Asks for the file, with the next picture
    void ask() { asked_ = true; }
    // The list, beside the button that opens it. Changes the plan when somebody says so, and returns how many steps came.
    std::optional<size_t> draw(fight_plan::PlanDesk& desk, const fight_plan::NameBook& names, double t, SpellIconLoader* icons, ImVec2 buttonMin, ImVec2 buttonMax);

private:
    struct Theirs;
    void read(const fight_plan::PlanDesk& desk, const fight_plan::NameBook& names);
    void compare(const fight_plan::PlanDesk& desk);

    bool asked_ = false;
    std::string problem_;                // why there is nothing to choose from
    std::unique_ptr<Theirs> theirs_;
};

}  // namespace planner

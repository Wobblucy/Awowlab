#pragma once
#include "Core/Plan/FightPlan.h"
#include "imgui.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace planner {

// Where the game writes its combat logs
std::filesystem::path logsFolder();

// Whose raid a plan is for: everybody in it gets a name, from a list, the last pull or another plan
class RaidMenu {
public:
    using Players = std::vector<fight_plan::Player>;
    struct Raid {
        std::string plan;                // that these people are in
        std::string facts;               // which one that is, when two are called the same
        Players players;
    };

    void setRaids(std::vector<Raid> raids) { raids_ = std::move(raids); }
    // The list, with the next picture. With people, they are filled in already.
    void ask(Players people = {}) {
        asked_ = true;
        people_ = std::move(people);
    }
    // Beside the button that opens it: `players` with the names somebody chose, once they have. `says` has what each is to do.
    std::optional<Players> draw(const Players& players, const std::vector<std::string>& says, ImVec2 buttonMin, ImVec2 buttonMax);

private:
    struct Row {
        fight_plan::Player was;
        std::string place;               // "Tank 1", whoever that is
        uint16_t spec = 0;
        char name[64]{};
    };
    void start(const Players& players);
    void fill(const std::string& list);
    void drawRow(size_t row, const std::string& says, float room);

    bool asked_ = false;
    Players people_;
    std::vector<Raid> raids_;
    std::vector<Row> rows_;
    Players left_;                       // of a list that was filled in, whom the plan has no place for
    std::string found_;                  // what came of it
    bool bad_ = false;
};

// Whether nobody in it has a name yet
bool isNameless(const fight_plan::FightPlan& plan);

}  // namespace planner

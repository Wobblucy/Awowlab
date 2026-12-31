#pragma once
#include "Planner/ShareMenu.h"
#include "imgui.h"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace planner {

// Asks what a video of the plan is to be like
class FilmMenu {
public:
    struct Wish {
        std::filesystem::path file;
        double from = 0, to = 0;         // seconds into the plan
        std::vector<std::pair<double, double>> clips;    // instead: a file for each, with its number after the name
        NamesShown names = NamesShown::StandIns;
        bool explain = true;             // what each ability does, the first time it comes
        uint32_t width = 1920, height = 1080, rate = 60, bitsPerSecond = 0;
    };
    struct About {
        double seconds = 0;              // how long the plan is
        double now = 0;
        double stageFrom = 0, stageTo = 0;   // the stage it is; none when both are the same
        std::vector<std::pair<double, double>> clips;    // all of it in pieces that stay small
        std::string follows;             // the only player whose part is shown, if any
    };
    static constexpr double kLongestClip = 75;      // seconds, which look well enough in 10 MB
    void open() { asked_ = true; }
    bool isOpen() const;
    // The panel, beside the button that opens it. `clean` is the plan's title without anybody's name.
    std::optional<Wish> draw(const About& about, const std::string& title, const std::string& clean, ImVec2 buttonMin, ImVec2 buttonMax);

private:
    enum Part : int { All, Clips, HalfMinute, Stage };
    bool asked_ = false;
    int part_ = All, names_ = 0, size_ = 0;
    bool explain_ = true;
};

}  // namespace planner

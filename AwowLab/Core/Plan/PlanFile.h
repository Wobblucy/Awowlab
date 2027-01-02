#pragma once
#include "Core/Plan/FightPlan.h"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <string_view>

namespace fight_plan {

class NameBook;

// In a plan's web page, what comes before the plan itself; the end of a script comes after it
inline constexpr std::string_view kPlanInPage = "<script id=\"awplan\" type=\"application/json\">";

// The plan in the file, which may be its web page, or in plain words why it can't be read
std::expected<std::string, std::string> readPlanFile(const std::filesystem::path& file);

// Puts a text in a file, all of it or none
bool writeWhole(const std::filesystem::path& file, const std::string& text);

// The same for a plan. When the file holds something other than `known`, what was last read from it or written to it,
// somebody else wrote that: it is kept in a file beside it, which is returned. With `names` that copy has none in it.
std::expected<std::optional<std::filesystem::path>, std::string> writePlanFile(const std::filesystem::path& file, const std::string& text,
                                                                               const std::string& known, NameBook* names = nullptr);
// For a plan that is being left and can't be saved: puts it beside its file under another name, or else in the first of
// these folders that takes it. Where it is then.
std::optional<std::filesystem::path> rescuePlan(const std::filesystem::path& file, const std::string& text, const std::vector<std::filesystem::path>& folders,
                                                const NameBook* names = nullptr);

// A name in this folder for a plan called so that no file has yet
std::filesystem::path planFileFor(const std::filesystem::path& folder, const std::string& name);

// Keeps an eye on the file of a plan that is open, so whoever changes it, by hand or with another program, sees it at
// once. A file that is caught half-written or is broken doesn't count as a new version, however long it stays so.
class PlanFollower {
public:
    // `text` is what the plan that is open was read from
    PlanFollower(std::filesystem::path file, std::string text);

    struct News {
        std::optional<FightPlan> plan;   // the new version, when there is one
        std::string problem;             // what is wrong with the file as it is now; empty: nothing
    };
    // To be called often, with a clock in seconds. Something only when there is something new to say.
    std::optional<News> look(double now);

    // What the file held when it was last read, or was given here
    const std::string& known() const { return good_; }
    // The app wrote this itself, so it is no news
    void saved(std::string text);

private:
    // How the file looks from outside. Another one means it was written to.
    struct Stamp {
        bool there = false;
        std::filesystem::file_time_type written{};
        uintmax_t bytes = 0;

        bool operator==(const Stamp&) const = default;
    };
    static Stamp stampOf(const std::filesystem::path& file);
    std::optional<News> say(std::string problem);

    std::filesystem::path file_;
    std::string good_;                   // the text of the version on screen
    std::string problem_;                // as last said
    Stamp seen_;
    bool unread_ = false;                // it was written to since it was last read
    double changed_ = 0;                 // when that was noticed
    double next_ = 0;                    // when to look again
};

}  // namespace fight_plan

#pragma once
#include "Core/Plan/FightPlan.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fight_plan {

class NameBook;

// The plans on the planner's page: every .awplan file in a folder of its own, and those that were opened from somewhere
// else, which a small list in that folder keeps.
class PlanShelf {
public:
    struct Entry {
        std::filesystem::path file;
        std::filesystem::file_time_type written;
        std::optional<FightPlan> plan;
        std::string problem;             // why there is none
    };

    // With `names`, the plans have the names they have on this PC
    explicit PlanShelf(std::filesystem::path folder, NameBook* names = nullptr);

    // Looks again, and reads what is new or was written to since. The last written comes first.
    void look();
    const std::vector<Entry>& entries() const { return entries_; }
    const std::filesystem::path& folder() const { return folder_; }

    // A plan somebody sent: what sits in one of the `passing` folders, such as the browser's downloads, is copied into the
    // folder, and so is what is in a web page. Returns the file to work on.
    std::filesystem::path bring(const std::filesystem::path& file, const std::vector<std::filesystem::path>& passing);

    // Puts a plan from elsewhere on the list
    void remember(const std::filesystem::path& file);

private:
    std::filesystem::path listFile() const { return folder_ / "opened.txt"; }
    std::vector<std::filesystem::path> elsewhere() const;

    std::filesystem::path folder_;
    NameBook* names_;
    std::vector<Entry> entries_;
};

}  // namespace fight_plan

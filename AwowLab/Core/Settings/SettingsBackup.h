#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Saving the replay's settings to one file and loading them back, as the
// Backup rows offer it (Settings in the replay and on the home page). The
// rows are six categories; each covers one or two of the exportable
// settings registered with SettingsExportManager. No drawing here.
namespace settings_backup {

enum class Category : uint8_t { Shapes, Nameplates, Spells, BossCasts, MobWeights, Layout };
inline constexpr int kCategoryCount = 6;

// The localisation key of a category's name
const char* nameKey(Category category);
// The export keys a category covers
std::vector<std::string> exportKeys(Category category);

class SettingsBackup {
public:
    // One for the whole app, so the ticks hold for the session in both places
    static SettingsBackup& instance();

    // --- Saving ----------------------------------------------------------------
    bool saveTicked(Category category) const { return (saveTicks_ >> static_cast<int>(category)) & 1u; }
    void setSaveTicked(Category category, bool ticked);
    int saveTickedCount() const;
    // The user's changes a category holds now: the sum over what it covers,
    // or -1 when none of them can tell
    int changes(Category category) const;
    // Writes the ticked categories; false with the reason in `error`
    bool save(const std::string& path, std::string* error);
    // The file saved last, shown until the rows are left
    const std::string& savedPath() const { return savedPath_; }
    const std::string& saveError() const { return saveError_; }
    void forgetSaved();

    // --- Loading ---------------------------------------------------------------
    enum class FileProblem { None, NotSettings, Newer };
    // Reads what a file holds, once, when it is chosen; the categories in it
    // are ticked
    void choose(const std::string& path);
    bool hasFile() const { return !chosenPath_.empty(); }
    const std::string& chosenPath() const { return chosenPath_; }
    FileProblem problem() const { return problem_; }
    const std::string& fileAppVersion() const { return fileAppVersion_; }
    const std::string& fileSavedAt() const { return fileSavedAt_; }   // "2026-10-28", or empty
    bool inFile(Category category) const { return (inFile_ >> static_cast<int>(category)) & 1u; }
    int inFileCount() const;
    bool loadTicked(Category category) const { return (loadTicks_ >> static_cast<int>(category)) & 1u; }
    void setLoadTicked(Category category, bool ticked);
    int loadTickedCount() const;
    // How many of the user's changes loading the ticked categories would replace
    int replacedChanges() const;

    struct LoadResult {
        int loaded = 0;                      // categories read
        std::vector<Category> failed;        // in the file but couldn't be read
    };
    LoadResult load();
    // What the last load said, shown under the rows until the next choice
    const LoadResult& lastLoad() const { return lastLoad_; }
    bool loaded() const { return loadedOnce_; }
    void forgetFile();

private:
    SettingsBackup() = default;

    uint8_t saveTicks_ = 0x3F;
    std::string savedPath_;
    std::string saveError_;

    std::string chosenPath_;
    FileProblem problem_ = FileProblem::None;
    std::string fileAppVersion_;
    std::string fileSavedAt_;
    uint8_t inFile_ = 0;
    uint8_t loadTicks_ = 0;
    LoadResult lastLoad_;
    bool loadedOnce_ = false;
};

// "28 Oct 2026" from "2026-10-28" through a strftime pattern ("%d %b %Y");
// the text itself when it isn't a date
std::string displayDate(const std::string& isoDay, const char* pattern);

}  // namespace settings_backup

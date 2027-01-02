#include "SettingsBackup.h"
#include "SettingsExportManager.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <set>

namespace settings_backup {

namespace {

struct CategoryInfo {
    const char* nameKey;
    std::vector<std::string> keys;
};

const CategoryInfo& info(Category category) {
    // Nameplates and the facing cone are one row: both are what's drawn over a unit
    static const CategoryInfo kInfo[kCategoryCount] = {
        {"settings.hub.appearance", {"actor_appearance"}},
        {"common.nameplates", {"nameplate_settings", "facing_indicator"}},
        {"common.spells", {"spell_assignments"}},
        {"common.boss_casts_shown", {"boss_timers"}},
        {"common.mob_weights", {"mob_weights"}},
        {"backup.cat_layout", {"ui_layout"}},
    };
    return kInfo[static_cast<int>(category)];
}

uint8_t bitOf(Category category) {
    return static_cast<uint8_t>(1u << static_cast<int>(category));
}

int countBits(uint8_t bits) {
    int count = 0;
    for (int i = 0; i < kCategoryCount; ++i) count += (bits >> i) & 1u;
    return count;
}

}  // namespace

const char* nameKey(Category category) {
    return info(category).nameKey;
}

std::vector<std::string> exportKeys(Category category) {
    return info(category).keys;
}

SettingsBackup& SettingsBackup::instance() {
    static SettingsBackup backup;
    return backup;
}

void SettingsBackup::setSaveTicked(Category category, bool ticked) {
    saveTicks_ = ticked ? static_cast<uint8_t>(saveTicks_ | bitOf(category))
                        : static_cast<uint8_t>(saveTicks_ & ~bitOf(category));
}

int SettingsBackup::saveTickedCount() const {
    return countBits(saveTicks_);
}

int SettingsBackup::changes(Category category) const {
    const auto& manager = SettingsExportManager::instance();
    int total = 0;
    bool known = false;
    for (const std::string& key : info(category).keys) {
        const int count = manager.differencesFromDefault(key);
        if (count < 0) continue;
        total += count;
        known = true;
    }
    return known ? total : -1;
}

bool SettingsBackup::save(const std::string& path, std::string* error) {
    std::set<std::string> keys;
    for (int i = 0; i < kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        if (!saveTicked(category)) continue;
        for (const std::string& key : info(category).keys) keys.insert(key);
    }
    saveError_.clear();
    if (keys.empty() || path.empty()) {
        saveError_ = path.empty() ? "no file" : "nothing ticked";
        if (error) *error = saveError_;
        return false;
    }
    if (!SettingsExportManager::instance().exportToFile(path, keys)) {
        // The folder can't be made or the file can't be written; the log has which
        saveError_ = path;
        if (error) *error = saveError_;
        savedPath_.clear();
        return false;
    }
    savedPath_ = path;
    return true;
}

void SettingsBackup::forgetSaved() {
    savedPath_.clear();
    saveError_.clear();
}

void SettingsBackup::choose(const std::string& path) {
    chosenPath_ = path;
    inFile_ = 0;
    loadTicks_ = 0;
    fileAppVersion_.clear();
    fileSavedAt_.clear();
    lastLoad_ = {};
    loadedOnce_ = false;
    if (path.empty()) return;

    const auto summary = SettingsExportManager::instance().readSummary(path);
    fileAppVersion_ = summary.appVersion;
    fileSavedAt_ = summary.savedAt;
    switch (summary.problem) {
        case SettingsExportManager::FileSummary::Problem::NotSettings: problem_ = FileProblem::NotSettings; break;
        case SettingsExportManager::FileSummary::Problem::Newer: problem_ = FileProblem::Newer; break;
        default: problem_ = FileProblem::None; break;
    }
    if (problem_ != FileProblem::None) return;
    for (int i = 0; i < kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        for (const std::string& key : info(category).keys) {
            if (summary.keys.count(key)) inFile_ = static_cast<uint8_t>(inFile_ | bitOf(category));
        }
    }
    // A file with none of the six in it is no settings file to this app
    if (inFile_ == 0) problem_ = FileProblem::NotSettings;
    loadTicks_ = inFile_;
}

int SettingsBackup::inFileCount() const {
    return countBits(inFile_);
}

void SettingsBackup::setLoadTicked(Category category, bool ticked) {
    if (!inFile(category)) return;
    loadTicks_ = ticked ? static_cast<uint8_t>(loadTicks_ | bitOf(category))
                        : static_cast<uint8_t>(loadTicks_ & ~bitOf(category));
}

int SettingsBackup::loadTickedCount() const {
    return countBits(static_cast<uint8_t>(loadTicks_ & inFile_));
}

int SettingsBackup::replacedChanges() const {
    int total = 0;
    for (int i = 0; i < kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        if (!inFile(category) || !loadTicked(category)) continue;
        total += std::max(changes(category), 0);
    }
    return total;
}

SettingsBackup::LoadResult SettingsBackup::load() {
    LoadResult result;
    if (chosenPath_.empty() || problem_ != FileProblem::None) return result;
    std::set<std::string> keys;
    for (int i = 0; i < kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        if (!inFile(category) || !loadTicked(category)) continue;
        for (const std::string& key : info(category).keys) keys.insert(key);
    }
    std::vector<std::string> failedKeys;
    SettingsExportManager::instance().importFromFile(chosenPath_, keys, &failedKeys);
    for (int i = 0; i < kCategoryCount; ++i) {
        const Category category = static_cast<Category>(i);
        if (!inFile(category) || !loadTicked(category)) continue;
        bool failed = false;
        for (const std::string& key : info(category).keys) {
            failed = failed || std::find(failedKeys.begin(), failedKeys.end(), key) != failedKeys.end();
        }
        if (failed) {
            result.failed.push_back(category);
        } else {
            ++result.loaded;
        }
    }
    lastLoad_ = result;
    loadedOnce_ = true;
    return result;
}

void SettingsBackup::forgetFile() {
    chosenPath_.clear();
    problem_ = FileProblem::None;
    inFile_ = 0;
    loadTicks_ = 0;
    fileAppVersion_.clear();
    fileSavedAt_.clear();
    lastLoad_ = {};
    loadedOnce_ = false;
}

std::string displayDate(const std::string& isoDay, const char* pattern) {
    int year = 0;
    int month = 0;
    int day = 0;
    if (!pattern || std::sscanf(isoDay.c_str(), "%d-%d-%d", &year, &month, &day) != 3 || month < 1 || month > 12 ||
        day < 1 || day > 31) {
        return isoDay;
    }
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    char text[64];
    const size_t length = std::strftime(text, sizeof(text), pattern, &tm);
    return length > 0 ? std::string(text, length) : isoDay;
}

}  // namespace settings_backup

#pragma once

#include "IExportableSettings.h"
#include <string>
#include <vector>
#include <set>
#include <unordered_map>
#include <rapidjson/document.h>

// Manages export/import of settings to/from plaintext JSON files
// Settings classes register with this manager to appear in the Export/Import UI
class SettingsExportManager {
public:
    static SettingsExportManager& instance();

    // Register an exportable settings provider
    // The manager does not take ownership - provider must outlive the manager
    void registerProvider(IExportableSettings* provider);

    // Unregister a provider (optional, for cleanup)
    void unregisterProvider(const std::string& key);

    // Get list of available categories for UI (key, displayName pairs)
    std::vector<std::pair<std::string, std::string>> getAvailableCategories() const;

    // Export selected categories to file
    // Returns true on success
    bool exportToFile(const std::string& filepath, const std::set<std::string>& selectedKeys) const;

    // Probe a file to see which categories it contains
    // Returns set of keys found in the file
    std::set<std::string> probeFile(const std::string& filepath) const;

    // What a file holds, read once when it is chosen
    struct FileSummary {
        enum class Problem { None, NotSettings, Newer };
        Problem problem = Problem::None;
        std::string appVersion;   // the AwowLab that saved it, when the file says
        std::string savedAt;      // "2026-10-28", when the file says
        std::set<std::string> keys;
    };
    FileSummary readSummary(const std::string& filepath) const;

    // Import selected categories from file
    // Only imports categories that are both in selectedKeys and present in the file
    // Returns number of categories successfully imported; the keys that
    // were in the file but couldn't be read go in `failed`
    size_t importFromFile(const std::string& filepath, const std::set<std::string>& selectedKeys,
                          std::vector<std::string>* failed = nullptr);

    // The user's changes a category holds now (-1: it can't tell)
    int differencesFromDefault(const std::string& key) const;

    // Get the default export directory
    static std::string getExportDirectory();

    // Generate a default filename with timestamp
    static std::string generateDefaultFilename();

private:
    SettingsExportManager() = default;
    ~SettingsExportManager() = default;
    SettingsExportManager(const SettingsExportManager&) = delete;
    SettingsExportManager& operator=(const SettingsExportManager&) = delete;

    std::unordered_map<std::string, IExportableSettings*> providers_;

    // File format version
    static constexpr int FILE_VERSION = 1;
};

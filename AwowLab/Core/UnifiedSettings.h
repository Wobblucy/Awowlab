#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <filesystem>
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <atomic>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#endif

/**
 * All application settings in one AES-256-CBC encrypted file. If the file is
 * missing, corrupt or from another format version, every setting starts from
 * its default.
 */
class UnifiedSettings {
public:
    struct AllSettings {
        // Window settings
        int windowWidth = 1600;
        int windowHeight = 900;
        bool windowMaximized = false;

        // UI scaling
        float fontScale = 1.0f;  // Range: 0.5 to 2.0
        // False until a text size is saved; the first run then starts at the
        // monitor's Windows scale. Not written: fontScale being there is it.
        bool fontScaleSaved = false;

        // Locale/language setting (e.g., "en_US", "ko_KR")
        std::string locale = "en_US";

        // The home page's recent fights filters: "kind,difficulty,key,date",
        // each -1 or 0 when off (UILandingPage reads it)
        std::string recentFilters;

        // Where the tools write their packages, and the last season baseline
        // asked for: "specId,heroTree,content" (the home page's tool views)
        std::string toolsFolder;
        std::string baselineLast;

        // The World of Warcraft folder the user picked, where the app didn't
        // find it by itself; and the language they don't want spell names in
        std::string gameFolder;
        std::string spellNamesDeclined;

        // Ask before a fight is downloaded from WarcraftLogs, saying what it
        // costs from the user's points; off once "Don't ask again" is ticked
        bool wclAskBeforeSpending = true;

        // Look for a newer AwowLab at start, and the version whose notice the
        // user closed, so it isn't shown again
        bool lookForUpdates = true;
        std::string updateNoticeClosed;

        // The replay's panels: Free lets the user move and resize them,
        // otherwise each sits in its Beginner place
        bool replayLayoutFree = false;

        // The JSON-string fields below are owned and parsed by their panels
        std::string uiLayoutJson;

        // Actor appearance
        std::string actorAppearanceJson;

        // Spell grouping, per spec
        std::string spellGroupsJson;

        // The old spell display settings: read once into spellPlacesJson,
        // then emptied, and not written while empty
        std::string spellAssignmentJson;

        // Where each spec's spells show, as differences from their roles
        std::string spellPlacesJson;

        // Which spell data files to load from data/, by game version. Names
        // spell_data_{version}.bin, cooldown_modifiers_{version}.json and
        // haste_buffs_{version}.json, so a version with no matching files loads
        // no cooldowns, no GCDs and no haste buffs. A saved version older than
        // this one is replaced by it on load.
        std::string spellDataVersion = "12.2";

        // Nameplates
        std::string nameplateSettingsJson;

        // Raid frames
        std::string raidFrameConfigJson;

        // Boss timers
        std::string bossTimerSettingsJson;

        // Facing indicator
        std::string facingIndicatorSettingsJson;

        // Mob damage weighting
        std::string mobWeightSettingsJson;

        // Boss phase rules
        std::string phaseSettingsJson;

        // Meter bars use WoW class colors for players whose spec is
        // known (from COMBATANT_INFO); off falls back to the generated
        // per-actor colors
        bool meterClassColors = true;
        // The realm after a player's name, when the meter is wide enough
        bool meterShowRealms = false;
        // Breakdowns opened from a meter; its row tooltip stops saying how
        // to open one after the third
        int meterBreakdownsOpened = 0;

        // The spell's icon on each automatic map note, and everything the
        // game's data says about an ability in the Encounter Preview
        bool noteIcons = true;
        bool advancedSpellDetails = false;

        // How the Fight Planner shows players: 0 by name, 1 by role and class, 2 without a word on the map
        int plannerNames = 0;

        // Custom model rotations, as key=value lines
        std::string customModelRotationsJson;

        // Overlay logs folder, so the user picks it once
        std::string overlayLogsFolder;

        // Where the overlay window was and how big, so it opens there again.
        // A width of zero means it has never been placed.
        int overlayX = 0;
        int overlayY = 0;
        int overlayWidth = 0;
        int overlayHeight = 0;

        // Spell ids the user wants tracked as defensives. The death recap
        // shows, for each of these, whether the dying player pressed it in
        // the last 10s or had it active at death. Empty by default (the
        // feature shows nothing until the user adds ids in Settings), and
        // parsing only stores aura applies/removes for ids in this list, so
        // an empty list costs nothing.
        std::vector<uint32_t> trackedDefensiveSpellIds;

        // Top-level file entries not handled by the fields above, kept as
        // raw JSON (entry name -> JSON value text). They are read on load
        // and written back on save, so optional features can keep their
        // own values here and builds with different feature sets can share
        // one settings file without losing each other's data.
        std::map<std::string, std::string> extraValues;
    };

    // False if the file is missing or unreadable; settings is left at defaults
    static bool load(AllSettings& settings);

    static bool save(const AllSettings& settings);

    static bool exists();

    // For tests and reset
    static void clear();

    static std::filesystem::path getFilePath();

    // SHA-256 of the material. Public so tests can pin the derivation.
    static std::vector<uint8_t> deriveKey(std::string_view material);

    // The file's contents as JSON. False if it is missing or unreadable.
    static bool readJson(std::string& json);

    // Writes through a temporary file, so the other program never reads a
    // half-written file
    static bool writeJson(const std::string& json);

    static std::string serializeToJson(const AllSettings& settings);

    static bool deserializeFromJson(const std::string& json, AllSettings& settings);

    // The app and the overlay share the file and each keeps its own copy.
    // Merges by top-level entry: an entry `mine` changed since `base` (what
    // was on disk when this program last read or wrote it) keeps its value,
    // every other entry takes the one on `disk`. The names of the entries
    // taken from disk that differ from `mine` go in `fromDisk`.
    static std::string mergeJson(const std::string& base, const std::string& mine, const std::string& disk,
                                 std::vector<std::string>* fromDisk = nullptr);

private:
    static constexpr const char* FILENAME = "User Settings/settings.dat";
    static constexpr uint32_t MAGIC = 0x574F5741;  // "AWOW" in little-endian
    static constexpr uint32_t VERSION = 1;
    static constexpr size_t IV_SIZE = 16;
    static constexpr size_t KEY_SIZE = 32;  // AES-256

    // The key comes from settings_key in the builder's config, compiled into
    // the binary, so this keeps the file unreadable to casual inspection
    // rather than secret.
    static std::vector<uint8_t> deriveKey();

    // Fills iv with a fresh random IV; empty result on failure
    static std::vector<uint8_t> encrypt(const std::vector<uint8_t>& plaintext, std::vector<uint8_t>& iv);

    // Empty result on failure
    static std::vector<uint8_t> decrypt(const std::vector<uint8_t>& ciphertext, const std::vector<uint8_t>& iv);
};

/**
 * In-memory copy of the settings that every component reads and writes,
 * instead of calling UnifiedSettings::load/save. After changing a value,
 * call markDirty(); tick(), called each frame, writes the file once
 * AUTO_SAVE_INTERVAL_SECONDS have passed since the last save.
 *
 * The app and the overlay run as separate programs on the same file. A save
 * writes back only what this program changed and keeps what the other one
 * saved; tick() also picks up the other program's saves. The parts that keep
 * their own copy of a setting (phase rules, mob weights, the language) learn
 * of those through takeOutsideChanges().
 */
class SettingsCache {
public:
    static constexpr double AUTO_SAVE_INTERVAL_SECONDS = 10.0;

    static SettingsCache& instance();

    SettingsCache(const SettingsCache&) = delete;
    SettingsCache& operator=(const SettingsCache&) = delete;
    SettingsCache(SettingsCache&&) = delete;
    SettingsCache& operator=(SettingsCache&&) = delete;

    // Call once at startup
    void initialize();

    // Call markDirty() after modifying
    UnifiedSettings::AllSettings& get() { return settings_; }

    const UnifiedSettings::AllSettings& get() const { return settings_; }

    void markDirty();

    bool isDirty() const { return dirty_; }

    // Call each frame; saves when dirty and the interval has passed
    void tick();

    // Saves now if dirty. Call on exit.
    void flush();

    // Saves now even if nothing is dirty
    void forceSave();

    // Reads what the other program saved, if the file changed. tick() calls
    // it about once a second; call it directly when this program's window
    // comes back to the front.
    void reloadIfChanged();

    // Names of the settings the other program changed since the last call
    std::vector<std::string> takeOutsideChanges();

#if AWOWLAB_UI_CAPTURE
    // Starts from first-run defaults instead of the settings file and never
    // writes one, so a UI capture run neither sees nor changes the user's
    // settings. Call before initialize().
    void initializeWithoutFile();
#endif

private:
#if AWOWLAB_UI_CAPTURE
    bool neverSave_{false};
#endif

    SettingsCache() = default;
    ~SettingsCache();

    // Callers hold mutex_
    bool saveMerged();
    std::filesystem::file_time_type fileTime() const;

    UnifiedSettings::AllSettings settings_;
    // The file as this program last read or wrote it
    std::string baseJson_ = "{}";
    std::filesystem::file_time_type fileTime_{};
    std::vector<std::string> outsideChanges_;
    std::chrono::steady_clock::time_point lastReloadCheck_;
    std::atomic<bool> dirty_{false};
    std::chrono::steady_clock::time_point lastSaveTime_;
    bool initialized_{false};
    mutable std::mutex mutex_;
};

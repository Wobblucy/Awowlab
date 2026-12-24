#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_set>

// Where the WarcraftLogs zone listing is cached, beside the report cache.
// The season baselines and their Rebuild write it.
inline std::filesystem::path seasonZonesPath() {
    return std::filesystem::path("wcl_cache") / "season_zones.json";
}

// The listing shipped in data.zip, so the season is known without signing in
inline std::filesystem::path shippedSeasonZonesPath() {
    return std::filesystem::path("data") / "season_zones.json";
}

// The listing to read: the fetched copy when there is one, otherwise the shipped one
std::filesystem::path seasonZonesFile();

// The season's bosses and dungeons from the game data, shipped in data.zip.
// tools/spell-data-generator/build_boss_rules.py writes it with the boss notes.
inline std::filesystem::path shippedSeasonPath() {
    return std::filesystem::path("data") / "season_encounters.json";
}

// A season's raid bosses and keystone dungeons. Names are the English ones
// WarcraftLogs uses; a combat log has them in the player's language, so its
// fights are known by their ids.
struct SeasonFights {
    std::unordered_set<std::string> names;
    std::unordered_set<uint32_t> bossIds;          // as in ENCOUNTER_START
    std::unordered_set<uint32_t> challengeModes;   // as in CHALLENGE_MODE_START

    bool empty() const { return names.empty(); }
    bool has(const std::string& name, uint32_t bossId, uint32_t challengeMode) const {
        return names.count(name) || (bossId && bossIds.count(bossId)) ||
               (challengeMode && challengeModes.count(challengeMode));
    }
};

// The live season: what the zone listing has open, and the game data's season
// unless the listing shows it is over. The listing learns of a new season only
// when WarcraftLogs opens its zones and the user's copy is fetched again.
// Empty when there is neither file.
SeasonFights currentSeasonFights(const std::filesystem::path& zonesFile = seasonZonesFile(),
                                 const std::filesystem::path& seasonFile = shippedSeasonPath());

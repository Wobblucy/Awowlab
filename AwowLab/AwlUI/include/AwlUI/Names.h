#pragma once

// Localisation keys for game terms that every panel names the same way.
// Callers pass the key to L(); awlui itself never translates.
namespace awlui::names {

// Difficulty ids come in two numberings: the game's own (combat logs) and
// WarcraftLogs' (its API). The same number means different things in each.
enum class DifficultyIds {
    Game,
    WarcraftLogs,
};

inline const char* difficultyKey(int id, DifficultyIds ids) {
    if (ids == DifficultyIds::WarcraftLogs) {
        switch (id) {
            case 1:  return "common.lfr";
            case 3:  return "difficulty.normal";
            case 4:  return "difficulty.heroic";
            case 5:  return "difficulty.mythic";
            case 10: return "difficulty.mythic_keystone";
            default: return "difficulty.unknown";
        }
    }
    // https://warcraft.wiki.gg/wiki/DifficultyID
    switch (id) {
        case 1:  return "difficulty.normal";
        case 2:  return "difficulty.heroic";
        case 3:  return "difficulty.10_player";
        case 4:  return "difficulty.25_player";
        case 5:  return "difficulty.10_heroic";
        case 6:  return "difficulty.25_heroic";
        case 7:  return "common.lfr";
        case 8:  return "difficulty.mythic_keystone";
        case 9:  return "difficulty.40_player";
        case 11: return "difficulty.heroic_scenario";
        case 12: return "difficulty.normal_scenario";
        case 14: return "difficulty.normal";
        case 15: return "difficulty.heroic";
        case 16: return "difficulty.mythic";
        case 17: return "common.lfr";
        case 23: return "difficulty.mythic";
        case 24: return "difficulty.timewalking";
        default: return "difficulty.unknown";
    }
}

}  // namespace awlui::names

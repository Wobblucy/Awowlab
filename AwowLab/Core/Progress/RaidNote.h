#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A raid's cooldown plan as text, the way WowUtils exports it and Northern Sky
// Raid Tools reads it: a line that names the boss, then one line for each
// reminder, its fields between semicolons.
//
//   EncounterID:3429;Difficulty:Mythic;Name:The Coiled Altar
//   time:124.9;ph:2.5;tag:Name;spellid:51052;bossSpell:1299684;
namespace progress {

struct NoteLine {
    float phase = 1.0f;              // as the note counts them, 2.5 for an intermission
    int32_t atMs = 0;                // into that phase
    std::vector<std::string> who;    // names, a role, "melee", a spec's or class's number, ...
    uint32_t spellId = 0;            // 0 when it is only a text
    uint32_t bossSpellId = 0;        // what it is for, 0 when it doesn't say
};

struct RaidNote {
    uint32_t encounterId = 0;
    uint32_t difficulty = 0;         // the game's numbering, 0 when it doesn't say
    std::string name;
    std::vector<NoteLine> lines;     // in the note's order
    std::string text;                // its part of what was pasted
};

// A note and when it was pasted, on the clock of the logs. A raid changes its
// plan between pulls, so each pull is held to the note it was played with.
struct DatedNote {
    int64_t pastedAtMs = 0;
    RaidNote note;
};

// Every boss in the text; empty when there is no such note in it
std::vector<RaidNote> readNotes(std::string_view text);

// The same text again, for the add-on: the boss, then a line for each cooldown.
// `text` isn't used.
std::string writeNote(const RaidNote& note);

// All notes a raid had for one boss, the oldest first, as text to keep. A text
// without dates is one note, pasted who knows when.
std::vector<DatedNote> readHistory(std::string_view text);
std::string writeHistory(const std::vector<DatedNote>& notes);
constexpr int64_t kPastedAnytime = INT64_MAX;

// Lower case as far as names of characters go: Latin and Cyrillic letters
std::string lowerName(std::string_view name);

// Whether a line's word means a player, by name (either may have the realm),
// role, spec, class or place
bool isFor(const std::string& word, const std::string& name, uint16_t specId);
// A word for more than one player, "everyone" or "healer" for example
bool isGroupWord(const std::string& word);
// "group3": which group someone was in isn't in a combat log
bool isRaidGroup(const std::string& word);

}  // namespace progress

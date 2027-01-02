#pragma once
#include "PullSegment.h"
#include "Parser/Include/Actor/ActorMap.h"
#include "Database/EventTypes.h"
#include "Database/AuraDatabase.h"   // for AuraEvent

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// What the overlay keeps of a stretch of the combat log, and how a line gets
// into it. The live poll and the reading of a past segment both go through
// storeLogLine(), so a pull has the same numbers either way.

// First completed cast of a spell. Phase rules of the "first cast of X" kind
// resolve against these, and the phase editor lists the hostile ones as
// candidate split points.
struct LiveFirstCast {
    int32_t time_ms = 0;
    std::string spell_name;
    bool hostile_source = false;  // Cast by a boss or add
};

struct CombatDataBundle {
    ActorMap actorMap;
    std::vector<AbsorbEvent> absorbEvents;
    std::vector<MissedEvent> missedEvents;
    std::vector<DispelInterruptEvent> dispelEvents;
    std::vector<DeathEvent> deathEvents;
    std::vector<ResurrectEvent> resurrectEvents;
    std::vector<AuraEvent> auraEvents;  // Broken/BrokenSpell (CC breaks) +
                                        // Applied/Removed/Refresh for tracked
                                        // defensive spell ids only

    // What the phase rules look at. Both stay small: one entry per spell id,
    // and at most kMostEmotes emotes.
    static constexpr size_t kMostEmotes = 256;
    std::unordered_map<uint32_t, LiveFirstCast> firstCasts;
    std::vector<EmoteEvent> emotes;
};

// Who is who in a log. Kept across pulls, since a summon or a spec line can
// come long before the pull it matters in.
struct LogNames {
    std::unordered_map<std::string, std::string> guidToName;
    std::unordered_map<uint32_t, std::string> spellIdToName;
    std::unordered_map<std::string, uint16_t> guidToSpecId;  // from COMBATANT_INFO

    // Pet -> owner, from SPELL_SUMMON and from pets naming their owner in
    // their own casts. Short-lived pets (Wild Imps and the like) often have
    // no owner in the advanced block of their hits.
    std::unordered_map<std::string, std::string> petToOwner;

    // Takes over what the other one knows and this one doesn't
    void add(const LogNames& other);
};

// Damage, healing, absorbs, misses, dispels, interrupts and steals: what
// counts as fighting for pull tracking. Deaths, auras and encounter
// boundaries do not open a pull.
bool isCombatEventType(std::string_view eventType);

// Keeps the spec id of a COMBATANT_INFO line; gear and talents are skipped
void rememberSpec(const std::vector<std::string_view>& tokens, LogNames& names);

// Epoch milliseconds of a line's date and time
int64_t logLineTimeMs(std::string_view date, std::string_view time);

// Stores one line. Buffs are kept only for the tracked ids, for the death
// recap's defensives.
void storeLogLine(CombatDataBundle& data, LogNames& names,
                  const std::unordered_set<uint32_t>& trackedDefensives,
                  const std::vector<std::string_view>& tokens,
                  std::string_view eventType, int32_t timestamp_ms);

// Reads one segment of a log file into data, timed from the segment's start,
// so charts and per-second numbers are the pull's own, as in the replay.
// wanted is asked now and then; the reading stops when it says no. Works on
// what it is given alone, so it can run on any thread.
void readLogSegment(const std::filesystem::path& logPath, int64_t logStart_ms,
                    const PullSegment& segment,
                    const std::unordered_set<uint32_t>& trackedDefensives,
                    CombatDataBundle& data, LogNames& names,
                    const std::function<bool()>& wanted = {});

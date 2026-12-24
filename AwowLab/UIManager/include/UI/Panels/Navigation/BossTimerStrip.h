#pragma once

#include <vector>
#include <string>
#include <cstdint>

class PlaybackController;
class SpellCastDatabase;
class AuraDatabase;
class CombatDatabase;
class ActorColorGenerator;
struct BossTimerSettings;
struct HostileCreatureSpells;

// Kept for the band's run keys; every event is a cast now
enum class BossTimerEventType : uint8_t {
    Cast,
};

// Casts of one spell by one enemy within the grouping window
struct BossTimerEventGroup {
    int32_t timestamp_ms = 0;     // Earliest timestamp in group
    uint32_t spell_id = 0;
    uint32_t npc_id = 0;
    std::string source_name;
    BossTimerEventType type = BossTimerEventType::Cast;
    uint32_t count = 1;
    std::vector<int32_t> groupedTimestamps;  // every cast in the group (the lane's ticks)
};

// The enemies of the pull and their casts, for Boss casts shown
struct EnemyCasts {
    uint32_t npcId = 0;
    std::string name;
    bool isBoss = false;
    int32_t firstSeenMs = 0;
    struct Spell {
        uint32_t spellId = 0;
        int casts = 0;
    };
    std::vector<Spell> spells;   // most cast first
};

// The enemy casts the band's boss lane and its Next line show, grouped
class BossTimerStrip {
public:
    BossTimerStrip();
    ~BossTimerStrip();

    void setPlaybackController(PlaybackController* controller) { playback_ = controller; }
    void setSettings(BossTimerSettings* settings) { settings_ = settings; }

    // A new pull's enemies: only marks the casts to be read again. Nothing
    // about what is shown is written here.
    void setHostileCreatureSpells(const std::vector<HostileCreatureSpells>& creatureSpells);

    void setDatabases(const SpellCastDatabase* spellCastDb, const AuraDatabase* auraDb, const CombatDatabase* combatDb,
                      const ActorColorGenerator* colorGenerator);

    // The shown cast groups, worked out again first when the casts or the
    // choices changed
    const std::vector<BossTimerEventGroup>& groups();
    // Every enemy cast of the pull, in time order, shown or not
    struct Cast {
        int32_t ms = 0;
        uint32_t spellId = 0;
        uint32_t npcId = 0;
        bool isBoss = false;
        const std::string* sourceName = nullptr;
    };
    const std::vector<Cast>& casts();
    // The pull's enemies, bosses and trash each in the order first seen
    const std::vector<EnemyCasts>& enemies();
    int32_t minTime() const { return minTime_; }

    // Mark cache as needing rebuild
    void markDirty() { groupsDirty_ = true; }
    bool isDirty() const { return groupsDirty_; }

private:
    PlaybackController* playback_ = nullptr;
    BossTimerSettings* settings_ = nullptr;

    const SpellCastDatabase* spellCastDb_ = nullptr;
    const ActorColorGenerator* colorGenerator_ = nullptr;

    std::vector<std::string> names_;
    std::vector<Cast> casts_;
    std::vector<EnemyCasts> enemies_;
    std::vector<BossTimerEventGroup> eventGroups_;
    bool castsDirty_ = true;
    bool groupsDirty_ = true;
    uint32_t groupedWithin_ = 0;

    int32_t minTime_ = 0;

    void collectCasts();
    void groupShownCasts();
};

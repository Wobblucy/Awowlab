#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// What the game's own data says about an enemy's spell: how to answer it, what
// it does, how big and how long it is. From data/enemy_spell_facts.json, which
// tools/ability-preview/build_spell_facts.py writes.
namespace spell_facts {

enum class Dispel : uint8_t { None = 0, Magic, Curse, Disease, Poison, Enrage, Bleed, Count };

enum class Flag : uint8_t {
    Interruptible = 0, Channel, CasterLocked, OnEnemies, Dodge, Parry, Reflectable, IgnoresImmunity, PlayersOnly,
    IgnoresSight, IgnoresFeign, IgnoresCasterDebuffs, IgnoresReductions, IgnoresAbsorbs, Area, StaysThroughDeath,
    Private, CannotSteal, ImmunityRemoves, SeparateStacks, DispelsAllStacks, NotLogged, TicksAtOnce,
    CasterImmune, CasterUninterruptible, Block, ReflectProtects, RecastsAtOnce, UnbreakableChannel, CountsAsTick,
    NeedsSight, NoIcon, BossAura, Count
};

enum class Effect : uint8_t {
    MindControl = 0, AbsorbsHealing, Stuns, Silences, Pacifies, Disorients, Disarms, Roots, Fears, Slows, KnocksBack,
    PullsIn, Interrupts, Kills, SharesDamage, Charges, Summons, ShieldsCaster, Count
};

// The Adventure Guide's marks
enum class Mark : uint8_t { Deadly = 0, Important, Tanks, Healers, Damage, Heroic, Mythic, Interruptible, Count };

struct Facts {
    uint8_t school = 0;           // the combat log's school mask
    Dispel dispel = Dispel::None;
    uint64_t flags = 0;           // bit per Flag
    uint32_t effects = 0;         // bit per Effect
    int32_t castMs = 0;
    int32_t durationMs = 0;
    int32_t tickMs = 0;
    int32_t delayMs = 0;          // from the cast to the hit
    float radius = 0.0f;          // yards, as are the next two
    float width = 0.0f;
    float range = 0.0f;
    float cone = 0.0f;            // degrees
    float speed = 0.0f;           // yards a second
    int stacks = 0;
    int targets = 0;
    int jumps = 0;
    // Percent more or less
    float playerTaken = 0.0f;
    float playerDealt = 0.0f;
    float playerHealed = 0.0f;
    float enemyTaken = 0.0f;
    float enemyDealt = 0.0f;
    float playerHealing = 0.0f;   // the healing they do; playerHealed is what they receive
    float playerHaste = 0.0f;
    float enemyHaste = 0.0f;
    float playerHealth = 0.0f;    // their maximum
    float slow = 0.0f;            // below 0
    // Percent of maximum health
    float maxHealthHit = 0.0f;
    float maxHealthTick = 0.0f;
    float selfHeal = 0.0f;

    bool has(Flag flag) const { return (flags >> static_cast<int>(flag) & 1u) != 0; }
    bool does(Effect effect) const { return (effects >> static_cast<int>(effect) & 1u) != 0; }
};

// Who an ability is for, its helpers' spells counted in. All 0 where the data doesn't say.
struct Aims {
    int players = 0;              // the most it picks
    bool tank = false;
    bool everyone = false;
    float within = 0.0f;          // yards around where it lands
    float cone = 0.0f;            // degrees
    float line = 0.0f;            // yards wide
};

struct Spell {
    Facts base;
    Aims aims;
    std::vector<std::pair<int, Facts>> byDifficulty;   // where one differs, by the combat log's difficulty id
    uint16_t marks = 0;                                // bit per Mark
    std::vector<uint32_t> then;                        // the spells it sets off, such as its debuff

    bool marked(Mark mark) const { return (marks >> static_cast<int>(mark) & 1u) != 0; }
    const Facts& on(int difficulty) const;
};

class Store {
public:
    // False when the file is missing or isn't one. Names the app doesn't know
    // are left out, and listed in `unknown` when given.
    bool load(const std::string& path, std::vector<std::string>* unknown = nullptr);
    const Spell* find(uint32_t spellId) const;
    size_t size() const { return spells_.size(); }
    // Every spell another one sets off
    std::unordered_set<uint32_t> followUps() const;

private:
    std::unordered_map<uint32_t, Spell> spells_;
};

// The shipped file, read at first use
const Store& store();

}  // namespace spell_facts

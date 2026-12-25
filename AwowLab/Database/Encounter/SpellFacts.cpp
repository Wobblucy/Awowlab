#include "Encounter/SpellFacts.h"

#include <rapidjson/document.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

namespace spell_facts {

namespace {

constexpr std::string_view kDispels[] = {"", "magic", "curse", "disease", "poison", "enrage", "bleed"};
static_assert(std::size(kDispels) == static_cast<size_t>(Dispel::Count));

constexpr std::string_view kFlags[] = {
    "interruptible", "channel", "casterLocked", "onEnemies", "dodge", "parry", "reflectable", "ignoresImmunity",
    "playersOnly", "ignoresSight", "ignoresFeign", "ignoresCasterDebuffs", "ignoresReductions", "ignoresAbsorbs",
    "area", "staysThroughDeath", "private", "cannotSteal", "immunityRemoves", "separateStacks", "dispelsAllStacks",
    "notLogged", "ticksAtOnce", "casterImmune", "casterUninterruptible", "block", "reflectProtects", "recastsAtOnce",
    "unbreakableChannel", "countsAsTick", "needsSight", "noIcon", "bossAura"};
static_assert(std::size(kFlags) == static_cast<size_t>(Flag::Count) && std::size(kFlags) <= 64);

constexpr std::string_view kEffects[] = {"mind control", "absorbs healing", "stuns", "silences", "pacifies",
                                         "disorients", "disarms", "roots", "fears", "slows", "knocks back", "pulls in",
                                         "interrupts", "kills", "shares damage", "charges", "summons", "shields caster"};
static_assert(std::size(kEffects) == static_cast<size_t>(Effect::Count));

constexpr std::string_view kMarks[] = {"deadly", "important", "tank", "healer", "damage", "heroic", "mythic",
                                       "interruptible"};
static_assert(std::size(kMarks) == static_cast<size_t>(Mark::Count));

template <size_t N>
int indexOf(const std::string_view (&names)[N], std::string_view name, std::vector<std::string>* unknown) {
    for (size_t i = 0; i < N; ++i) {
        if (names[i] == name) return static_cast<int>(i);
    }
    if (unknown) unknown->emplace_back(name);
    return -1;
}

// A bit for each name in a list
template <size_t N>
uint64_t bitsOf(const rapidjson::Value& row, const char* key, const std::string_view (&names)[N],
                std::vector<std::string>* unknown) {
    const auto it = row.FindMember(key);
    if (it == row.MemberEnd() || !it->value.IsArray()) return 0;
    uint64_t bits = 0;
    for (const rapidjson::Value& name : it->value.GetArray()) {
        if (!name.IsString()) continue;
        const int i = indexOf(names, name.GetString(), unknown);
        if (i >= 0) bits |= uint64_t{1} << i;
    }
    return bits;
}

float numberOf(const rapidjson::Value& row, const char* key) {
    const auto it = row.FindMember(key);
    return it != row.MemberEnd() && it->value.IsNumber() ? it->value.GetFloat() : 0.0f;
}

int wholeOf(const rapidjson::Value& row, const char* key) {
    const auto it = row.FindMember(key);
    return it != row.MemberEnd() && it->value.IsInt() ? it->value.GetInt() : 0;
}

Facts factsFrom(const rapidjson::Value& row, std::vector<std::string>* unknown) {
    Facts facts;
    facts.school = static_cast<uint8_t>(wholeOf(row, "school"));
    if (const auto it = row.FindMember("dispel"); it != row.MemberEnd() && it->value.IsString()) {
        const int i = indexOf(kDispels, it->value.GetString(), unknown);
        if (i > 0) facts.dispel = static_cast<Dispel>(i);
    }
    facts.flags = bitsOf(row, "flags", kFlags, unknown);
    facts.effects = static_cast<uint32_t>(bitsOf(row, "does", kEffects, unknown));
    facts.castMs = wholeOf(row, "castMs");
    facts.durationMs = wholeOf(row, "durationMs");
    facts.tickMs = wholeOf(row, "tickMs");
    facts.delayMs = wholeOf(row, "delayMs");
    facts.radius = numberOf(row, "radius");
    facts.width = numberOf(row, "width");
    facts.range = numberOf(row, "range");
    facts.cone = numberOf(row, "cone");
    facts.speed = numberOf(row, "speed");
    facts.stacks = wholeOf(row, "stacks");
    facts.targets = wholeOf(row, "targets");
    facts.jumps = wholeOf(row, "jumps");
    facts.playerTaken = numberOf(row, "playerTakenPct");
    facts.playerDealt = numberOf(row, "playerDealtPct");
    facts.playerHealed = numberOf(row, "playerHealedPct");
    facts.enemyTaken = numberOf(row, "enemyTakenPct");
    facts.enemyDealt = numberOf(row, "enemyDealtPct");
    facts.playerHealing = numberOf(row, "playerHealingPct");
    facts.playerHaste = numberOf(row, "playerHastePct");
    facts.enemyHaste = numberOf(row, "enemyHastePct");
    facts.playerHealth = numberOf(row, "playerHealthPct");
    facts.slow = numberOf(row, "slowPct");
    facts.maxHealthHit = numberOf(row, "maxHealthPct");
    facts.maxHealthTick = numberOf(row, "maxHealthTickPct");
    facts.selfHeal = numberOf(row, "selfHealPct");
    return facts;
}

}  // namespace

const Facts& Spell::on(int difficulty) const {
    for (const auto& [id, facts] : byDifficulty) {
        if (id == difficulty) return facts;
    }
    return base;
}

bool Store::load(const std::string& path, std::vector<std::string>* unknown) {
    spells_.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::stringstream text;
    text << file.rdbuf();
    rapidjson::Document doc;
    if (doc.Parse(text.str().c_str()).HasParseError() || !doc.IsObject()) return false;
    const auto list = doc.FindMember("spells");
    if (list == doc.MemberEnd() || !list->value.IsObject()) return false;

    spells_.reserve(list->value.MemberCount());
    for (auto it = list->value.MemberBegin(); it != list->value.MemberEnd(); ++it) {
        const uint32_t id = static_cast<uint32_t>(std::strtoul(it->name.GetString(), nullptr, 10));
        const rapidjson::Value& row = it->value;
        if (id == 0 || !row.IsObject()) continue;
        Spell spell;
        spell.base = factsFrom(row, unknown);
        spell.marks = static_cast<uint16_t>(bitsOf(row, "marks", kMarks, unknown));
        if (const auto aims = row.FindMember("aims"); aims != row.MemberEnd() && aims->value.IsObject()) {
            const rapidjson::Value& to = aims->value;
            spell.aims = {wholeOf(to, "players"), wholeOf(to, "tank") != 0, wholeOf(to, "everyone") != 0,
                          numberOf(to, "within"), numberOf(to, "cone"), numberOf(to, "line")};
        }
        if (const auto then = row.FindMember("then"); then != row.MemberEnd() && then->value.IsArray()) {
            for (const rapidjson::Value& next : then->value.GetArray()) {
                if (next.IsUint()) spell.then.push_back(next.GetUint());
            }
        }
        if (const auto at = row.FindMember("at"); at != row.MemberEnd() && at->value.IsObject()) {
            for (auto d = at->value.MemberBegin(); d != at->value.MemberEnd(); ++d) {
                if (d->value.IsObject()) {
                    spell.byDifficulty.emplace_back(std::atoi(d->name.GetString()), factsFrom(d->value, unknown));
                }
            }
        }
        spells_.emplace(id, std::move(spell));
    }
    return true;
}

std::unordered_set<uint32_t> Store::followUps() const {
    std::unordered_set<uint32_t> ids;
    for (const auto& [id, spell] : spells_) ids.insert(spell.then.begin(), spell.then.end());
    return ids;
}

const Spell* Store::find(uint32_t spellId) const {
    const auto it = spells_.find(spellId);
    return it != spells_.end() ? &it->second : nullptr;
}

const Store& store() {
    static const Store shipped = [] {
        Store s;
        s.load("data/enemy_spell_facts.json");
        return s;
    }();
    return shipped;
}

}  // namespace spell_facts

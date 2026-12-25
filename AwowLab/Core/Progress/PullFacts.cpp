#include "Core/Progress/PullFacts.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace progress {

namespace {

constexpr size_t kMostUnits = 8;
constexpr int32_t kWaveMs = 1500;          // hits this close together are one wave
constexpr int32_t kBlowMs = 3000;          // how long before a death its killing blow can be
constexpr int32_t kLastHitMs = 10000;      // without one, how old the last hit can be
constexpr uint32_t kMine = 0x1;                       // the player who writes the log
constexpr uint32_t kReactionFriendly = 0x10;
constexpr uint32_t kControlledByPlayer = 0x100;       // also when an enemy took the player over

// --- One line ---------------------------------------------------------------------

// The fields of a line after its time, "SPELL_DAMAGE,Creature-0-...". Only as
// many as asked for are split off; names are quoted and may hold commas.
constexpr size_t kMostFields = 36;
struct Fields {
    std::array<std::string_view, kMostFields> at;
    size_t count = 0;
};

void split(std::string_view text, size_t most, Fields& out) {
    out.count = 0;
    const char* p = text.data();
    const char* const end = p + text.size();
    while (p < end && out.count < most) {
        const char* start = p;
        if (*p == '"') {
            const char* close = static_cast<const char*>(std::memchr(p + 1, '"', static_cast<size_t>(end - p - 1)));
            if (!close) close = end;
            out.at[out.count++] = std::string_view(start + 1, static_cast<size_t>(close - start - 1));
            p = close < end ? close + 1 : end;
            const char* comma = p < end ? static_cast<const char*>(std::memchr(p, ',', static_cast<size_t>(end - p))) : nullptr;
            p = comma ? comma + 1 : end;
        } else {
            const char* comma = static_cast<const char*>(std::memchr(p, ',', static_cast<size_t>(end - p)));
            if (!comma) comma = end;
            out.at[out.count++] = std::string_view(start, static_cast<size_t>(comma - start));
            p = comma < end ? comma + 1 : end;
        }
    }
}

template <typename T>
T number(std::string_view text) {
    T value{};
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

uint32_t hex(std::string_view text) {
    uint32_t value = 0;
    if (text.starts_with("0x")) text.remove_prefix(2);
    std::from_chars(text.data(), text.data() + text.size(), value, 16);
    return value;
}

// "10/15/2026 21:49:56.111-6" as milliseconds, treating the clock on the wall
// as UTC; 0 when it isn't a time
int64_t clockMs(std::string_view date, std::string_view time) {
    int month = 0, day = 0, year = 0, hour = 0, minute = 0, second = 0, ms = 0;
    const char* p = date.data();
    const char* end = p + date.size();
    const auto part = [&](int& out, char after) {
        const auto r = std::from_chars(p, end, out);
        if (r.ec != std::errc{} || (after && (r.ptr == end || *r.ptr != after))) return false;
        p = r.ptr + (after ? 1 : 0);
        return true;
    };
    if (!part(month, '/') || !part(day, '/') || !part(year, 0)) return 0;
    p = time.data();
    end = p + time.size();
    if (!part(hour, ':') || !part(minute, ':') || !part(second, '.')) return 0;
    end = (std::min)(end, p + 3);
    if (!part(ms, 0)) return 0;
    const std::chrono::year_month_day when{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
                                           std::chrono::day{static_cast<unsigned>(day)}};
    if (!when.ok()) return 0;
    const int64_t days = std::chrono::sys_days{when}.time_since_epoch().count();
    return (((days * 24 + hour) * 60 + minute) * 60 + second) * 1000 + ms;
}

bool isPlayer(std::string_view guid) { return guid.starts_with("Player-"); }
bool isCreature(std::string_view guid) { return guid.starts_with("Creature-") || guid.starts_with("Vehicle-"); }

// The creature id in "Creature-0-3017-3004-10881-260474-0002519EA4"
uint32_t npcOf(std::string_view guid) {
    for (int dashes = 0; dashes < 5; ++dashes) {
        const size_t dash = guid.find('-');
        if (dash == std::string_view::npos) return 0;
        guid.remove_prefix(dash + 1);
    }
    return number<uint32_t>(guid.substr(0, guid.find('-')));
}

// --- The pull ---------------------------------------------------------------------

struct Hit {
    int32_t atMs = 0;
    uint16_t player = 0;
};

struct Working {
    struct Player {
        PlayerFacts facts;
        std::unordered_map<uint32_t, size_t> hitSlot;                  // into facts.hits
        std::unordered_map<uint32_t, std::vector<int32_t>> casts;
        // The latest damage from anything, for what killed them
        uint32_t lastSpell = 0;
        int32_t lastMs = INT32_MIN / 2;
        uint32_t blowSpell = 0;
        int32_t blowMs = INT32_MIN / 2;
        bool present = false;                                          // the pull lists them
        bool dead = false;
        bool raised = false;                                           // resurrected, not yet acting
        int32_t aliveSince = 0;
    };
    struct Spell {
        std::string name;
        std::vector<Hit> hits;
    };

    std::vector<Player> players;
    std::unordered_map<std::string_view, uint16_t> playerByGuid;       // the keys are in the text
    std::unordered_map<uint32_t, Spell> spells;
    std::unordered_map<uint64_t, std::vector<int32_t>> marks;          // kind << 32 | spell
    struct Unit {
        uint32_t npcId = 0;
        int64_t health = 0;
        int64_t maxHealth = 0;
    };
    std::unordered_map<std::string_view, Unit> units;
    std::vector<DeathFact> deaths;
    std::unordered_set<uint32_t> raidSpells;                           // the raid hit enemies with
    uint32_t lastRaidSpell = 0;
    int self = -1;

    uint16_t player(std::string_view guid) {
        const auto [it, fresh] = playerByGuid.try_emplace(guid, static_cast<uint16_t>(players.size()));
        if (fresh) {
            players.emplace_back();
            players.back().facts.guid = std::string(guid);
        }
        return it->second;
    }

    Player& named(std::string_view guid, std::string_view name) {
        Player& p = players[player(guid)];
        if (p.facts.name.empty() && !name.empty() && name != "nil") p.facts.name = std::string(name);
        return p;
    }
};

void stand(Working::Player& p, int32_t now) {
    if (!p.dead) return;
    p.dead = false;
    p.raised = false;
    p.aliveSince = now;
}

void enemyHit(Working& w, std::string_view guid, std::string_view name, uint32_t spell, std::string_view spellName,
              int32_t now) {
    const uint16_t index = w.player(guid);
    Working::Player& p = w.named(guid, name);
    if (p.raised) stand(p, now);
    const auto [slot, fresh] = p.hitSlot.try_emplace(spell, p.facts.hits.size());
    if (fresh) p.facts.hits.push_back({spell, {}});
    std::vector<HitRun>& runs = p.facts.hits[slot->second].runs;
    if (!runs.empty() && now - runs.back().startMs <= kRunMs) {
        runs.back().lastMs = now;
        ++runs.back().hits;
    } else {
        runs.push_back({now, now, 1});
    }
    Working::Spell& s = w.spells[spell];
    if (s.name.empty()) s.name = std::string(spellName);
    s.hits.push_back({now, index});
}

void mark(Working& w, MarkKind kind, uint32_t spell, int32_t now) {
    std::vector<int32_t>& times = w.marks[static_cast<uint64_t>(kind) << 32 | spell];
    if (times.size() < kMarkTimes) times.push_back(now);
}

// Damage to a player, wherever it came from: what killed them is found here
void rememberBlow(Working::Player& p, uint32_t spell, bool overkill, int32_t now) {
    p.lastSpell = spell;
    p.lastMs = now;
    if (overkill) {
        p.blowSpell = spell;
        p.blowMs = now;
    }
}

struct Line {
    std::string_view event;      // "SPELL_DAMAGE"
    std::string_view rest;       // from the event's name on
    int32_t now = 0;
};

// Where a line's fields are, counted from the event's name
enum Field : size_t {
    kSource = 1, kSourceName, kSourceFlags, kSourceMarks, kDest, kDestName, kDestFlags, kDestMarks,
    kSpell, kSpellName, kSchool, kInfoGuid, kOwner, kHealth, kMaxHealth
};
constexpr size_t kAdvanced = 19;                       // fields from kInfoGuid on
constexpr size_t kSpellOverkill = kInfoGuid + kAdvanced + 2;
constexpr size_t kSwingOverkill = kSpellOverkill - 3;  // no spell fields

// An enemy, or the surroundings: not a player, and nothing on their side
bool hostile(const Fields& f) {
    return !isPlayer(f.at[kSource]) && !f.at[kSource].starts_with("Pet-") && !(hex(f.at[kSourceFlags]) & (kReactionFriendly | kControlledByPlayer));
}

void damage(Working& w, const Line& line, Fields& f, bool swing) {
    // Who it hit decides how much of the line matters, and is found first
    split(line.rest, kDestFlags, f);
    if (f.count < kDestFlags) return;
    const std::string_view dest = f.at[kDest];
    if (isPlayer(dest)) {
        split(line.rest, swing ? kSwingOverkill + 1 : kSpellOverkill + 1, f);
        if (f.count <= kSpell) return;
        const uint32_t spell = swing ? kMeleeSpell : number<uint32_t>(f.at[kSpell]);
        const size_t overkill = swing ? kSwingOverkill : kSpellOverkill;
        const bool killing = f.count > overkill && number<int64_t>(f.at[overkill]) > 0;
        if (hostile(f)) enemyHit(w, dest, f.at[kDestName], spell, swing ? std::string_view{} : f.at[kSpellName], line.now);
        rememberBlow(w.named(dest, f.at[kDestName]), spell, killing, line.now);
    } else if (!swing && isCreature(dest)) {
        // The struck enemy's health, when the line is about it
        split(line.rest, kMaxHealth + 1, f);
        if (f.count <= kMaxHealth || f.at[kInfoGuid] != dest || (hex(f.at[kDestFlags]) & kReactionFriendly)) return;
        const uint32_t spell = number<uint32_t>(f.at[kSpell]);
        if (spell != w.lastRaidSpell && (isPlayer(f.at[kSource]) || (hex(f.at[kSourceFlags]) & kControlledByPlayer))) {
            w.raidSpells.insert(spell);
            w.lastRaidSpell = spell;
        }
        const int64_t most = number<int64_t>(f.at[kMaxHealth]);
        Working::Unit& unit = w.units[dest];
        if (unit.npcId == 0) unit.npcId = npcOf(dest);
        unit.maxHealth = (std::max)(unit.maxHealth, most);
        unit.health = number<int64_t>(f.at[kHealth]);
    }
}

void readLine(Working& w, const Line& line, Fields& f) {
    const std::string_view e = line.event;
    if (e == "SPELL_DAMAGE" || e == "SPELL_PERIODIC_DAMAGE" || e == "RANGE_DAMAGE") {
        damage(w, line, f, false);
    } else if (e == "SWING_DAMAGE") {
        damage(w, line, f, true);
    } else if (e == "SPELL_MISSED" || e == "SPELL_PERIODIC_MISSED") {
        // A hit an absorb took all of is still a hit
        split(line.rest, kSchool + 2, f);
        if (f.count == kSchool + 2 && f.at[kSchool + 1] == "ABSORB" && isPlayer(f.at[kDest]) && hostile(f)) {
            enemyHit(w, f.at[kDest], f.at[kDestName], number<uint32_t>(f.at[kSpell]), f.at[kSpellName], line.now);
        }
    } else if (e == "SPELL_CAST_SUCCESS" || e == "SPELL_CAST_START") {
        split(line.rest, kSpellName, f);
        if (f.count < kSpellName) return;
        const uint32_t spell = number<uint32_t>(f.at[kSpell]);
        const bool done = e.size() == 18;
        if (isPlayer(f.at[kSource])) {
            if (w.self < 0 && (hex(f.at[kSourceFlags]) & kMine)) w.self = w.player(f.at[kSource]);
            if (!done) return;
            Working::Player& p = w.named(f.at[kSource], f.at[kSourceName]);
            if (p.raised) stand(p, line.now);
            p.casts[spell].push_back(line.now);
        } else if (isCreature(f.at[kSource]) && hostile(f)) {
            mark(w, done ? MarkKind::Cast : MarkKind::CastStart, spell, line.now);
        }
    } else if (e == "SPELL_AURA_APPLIED" || e == "SPELL_AURA_REMOVED") {
        split(line.rest, kSpellName, f);
        if (f.count < kSpellName || !isCreature(f.at[kDest]) || (hex(f.at[kDestFlags]) & kReactionFriendly) ||
            isPlayer(f.at[kSource]) || !hostile(f)) {
            return;
        }
        mark(w, e.ends_with("APPLIED") ? MarkKind::Gained : MarkKind::Lost, number<uint32_t>(f.at[kSpell]), line.now);
    } else if (e == "UNIT_DIED") {
        split(line.rest, kDestMarks + 2, f);
        if (f.count <= kDestName || !isPlayer(f.at[kDest])) return;
        // The last field is 1 for a unit only pretending
        if (f.count == kDestMarks + 2 && f.at[kDestMarks + 1].starts_with('1')) return;
        const uint16_t index = w.player(f.at[kDest]);
        Working::Player& p = w.named(f.at[kDest], f.at[kDestName]);
        if (p.dead) return;
        uint32_t spell = 0;
        if (line.now - p.blowMs <= kBlowMs) spell = p.blowSpell;
        else if (line.now - p.lastMs <= kLastHitMs) spell = p.lastSpell;
        w.deaths.push_back({line.now, index, spell});
        p.dead = true;
        p.raised = false;
        p.facts.alive.emplace_back(p.aliveSince, line.now);
    } else if (e == "SPELL_RESURRECT") {
        split(line.rest, kDestFlags, f);
        if (f.count > kDest && isPlayer(f.at[kDest])) {
            Working::Player& p = w.players[w.player(f.at[kDest])];
            if (p.dead) p.raised = true;
        }
    } else if (e == "SPELL_INSTAKILL") {
        split(line.rest, kSchool, f);
        if (f.count > kSpell && isPlayer(f.at[kDest])) {
            rememberBlow(w.named(f.at[kDest], f.at[kDestName]), number<uint32_t>(f.at[kSpell]), true, line.now);
        }
    } else if (e == "ENVIRONMENTAL_DAMAGE") {
        constexpr size_t kType = kSpell + kAdvanced;
        split(line.rest, kType + 4, f);
        if (f.count <= kType || !isPlayer(f.at[kDest])) return;
        const uint32_t spell = f.at[kType] == "Falling" ? kFallingSpell : kEnvironmentSpell;
        enemyHit(w, f.at[kDest], f.at[kDestName], spell, {}, line.now);
        rememberBlow(w.named(f.at[kDest], f.at[kDestName]), spell,
                     f.count > kType + 3 && number<int64_t>(f.at[kType + 3]) > 0, line.now);
    } else if (e == "COMBATANT_INFO") {
        // The spec comes right before the talents, the line's first bracket
        const size_t bracket = line.rest.find(",[");
        split(line.rest, 2, f);
        if (f.count < 2 || bracket == std::string_view::npos) return;
        Working::Player& p = w.players[w.player(f.at[1])];
        p.present = true;
        const std::string_view before = line.rest.substr(0, bracket);
        p.facts.specId = number<uint16_t>(before.substr(before.rfind(',') + 1));
    }
}

int living(const std::vector<PlayerFacts>& players, int32_t ms) {
    return static_cast<int>(std::ranges::count_if(players, [&](const PlayerFacts& p) { return p.aliveAt(ms); }));
}

// How often a spell landed, and how much of the raid each time
EnemySpell summary(uint32_t id, Working::Spell& spell, const std::vector<PlayerFacts>& players) {
    EnemySpell out;
    out.id = id;
    out.name = std::move(spell.name);
    std::vector<float> shares;
    std::vector<bool> struck(players.size());
    for (size_t i = 0; i < spell.hits.size();) {
        const int32_t start = spell.hits[i].atMs;
        std::fill(struck.begin(), struck.end(), false);
        int count = 0;
        for (; i < spell.hits.size() && spell.hits[i].atMs - start <= kWaveMs; ++i) {
            const uint16_t who = spell.hits[i].player;
            if (who < struck.size() && !struck[who]) {
                struck[who] = true;
                ++count;
            }
        }
        // Those the wave itself killed were alive when it came
        shares.push_back(static_cast<float>(count) / static_cast<float>((std::max)(living(players, start), (std::max)(count, 1))));
    }
    out.waves = static_cast<uint32_t>(shares.size());
    if (!shares.empty()) {
        const auto middle = shares.begin() + static_cast<std::ptrdiff_t>(shares.size() / 2);
        std::nth_element(shares.begin(), middle, shares.end());
        out.widePercent = static_cast<uint8_t>(*middle * 100.0f + 0.5f);
    }
    return out;
}

}  // namespace

bool PlayerFacts::aliveAt(int32_t ms) const {
    return std::ranges::any_of(alive, [&](const auto& span) { return span.first <= ms && ms <= span.second; });
}

const EnemySpell* PullFacts::spell(uint32_t id) const {
    const auto it = std::ranges::find(spells, id, &EnemySpell::id);
    return it == spells.end() ? nullptr : &*it;
}

int64_t clockOf(std::string_view line) {
    const std::string_view stamp = line.substr(0, line.find("  "));
    const size_t space = stamp.find(' ');
    return space == std::string_view::npos ? 0 : clockMs(stamp.substr(0, space), stamp.substr(space + 1));
}

PullFacts readPull(std::string_view text) {
    Working w;
    w.players.reserve(40);
    PullFacts out;
    Fields fields;
    int32_t now = 0;
    const char* p = text.data();
    const char* const end = p + text.size();
    // Most lines share their second with the one before; only the date and
    // time text is compared, so the clock is read once per distinct time
    std::string_view lastStamp;
    int64_t lastClock = 0;
    while (p < end) {
        const char* stop = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)));
        if (!stop) stop = end;
        std::string_view row(p, static_cast<size_t>(stop - p));
        p = stop < end ? stop + 1 : end;
        if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
        // "10/15/2026 21:49:56.111-6  SPELL_DAMAGE,..."
        const size_t gap = row.substr(0, 40).find("  ");
        if (gap == std::string_view::npos) continue;
        const std::string_view stamp = row.substr(0, gap);
        if (stamp != lastStamp) {
            const size_t space = stamp.find(' ');
            if (space == std::string_view::npos) continue;
            const int64_t clock = clockMs(stamp.substr(0, space), stamp.substr(space + 1));
            if (clock == 0) continue;
            lastStamp = stamp;
            lastClock = clock;
            if (out.startedAtMs == 0) out.startedAtMs = clock;
            // The log can be written a little out of order; time never goes back
            now = (std::max)(now, static_cast<int32_t>(lastClock - out.startedAtMs));
        }
        Line line;
        line.rest = row.substr(gap + 2);
        line.event = line.rest.substr(0, line.rest.find(','));
        line.now = now;
        readLine(w, line, fields);
    }
    out.durationMs = now;

    // Players the pull doesn't list were outside: someone else's damage near
    // the raid, or a log cut before its player lines
    const bool listed = std::ranges::any_of(w.players, &Working::Player::present);
    std::vector<uint16_t> place(w.players.size(), UINT16_MAX);
    for (size_t i = 0; i < w.players.size(); ++i) {
        Working::Player& from = w.players[i];
        if (listed && !from.present) continue;
        place[i] = static_cast<uint16_t>(out.players.size());
        if (!from.dead) from.facts.alive.emplace_back(from.aliveSince, now);
        const size_t most = static_cast<size_t>(now / kCooldownGapMs) + 2;
        for (auto& [spell, times] : from.casts) {
            if (times.size() <= most) from.facts.casts.push_back({spell, std::move(times)});
            else from.facts.often.push_back(spell);
        }
        std::ranges::sort(from.facts.casts, {}, &SpellCasts::spellId);
        std::ranges::sort(from.facts.often);
        out.players.push_back(std::move(from.facts));
    }
    if (w.self >= 0 && place[static_cast<size_t>(w.self)] != UINT16_MAX) out.self = place[static_cast<size_t>(w.self)];
    for (DeathFact death : w.deaths) {
        death.player = place[death.player];
        if (death.player != UINT16_MAX) out.deaths.push_back(death);
    }
    for (auto& [id, spell] : w.spells) {
        std::erase_if(spell.hits, [&](Hit& hit) { return (hit.player = place[hit.player]) == UINT16_MAX; });
        if (spell.hits.empty()) continue;
        out.spells.push_back(summary(id, spell, out.players));
        out.spells.back().raidToo = w.raidSpells.contains(id);
    }
    std::ranges::sort(out.spells, {}, &EnemySpell::id);
    for (auto& [key, times] : w.marks) {
        out.marks.push_back({static_cast<MarkKind>(key >> 32), static_cast<uint32_t>(key), std::move(times)});
    }
    std::ranges::sort(out.marks, [](const EnemyMark& a, const EnemyMark& b) {
        return a.spellId != b.spellId ? a.spellId < b.spellId : a.kind < b.kind;
    });
    for (const auto& [guid, unit] : w.units) out.units.push_back({unit.npcId, unit.maxHealth, unit.health});
    std::ranges::sort(out.units, [](const EnemyUnit& a, const EnemyUnit& b) {
        return a.maxHealth != b.maxHealth ? a.maxHealth > b.maxHealth : a.npcId < b.npcId;
    });
    if (out.units.size() > kMostUnits) out.units.resize(kMostUnits);
    return out;
}

// --- On disk ----------------------------------------------------------------------

namespace {

constexpr std::string_view kMagic = "AWPF";
// Files of another version are read again from the log. Once this has been
// released, older ones have to stay readable: by then their log may be gone.
constexpr uint8_t kVersion = 2;

// Whole numbers seven bits at a time, so the small ones take one byte
struct Writer {
    std::string out;
    void number(uint64_t v) {
        for (; v >= 0x80; v >>= 7) out.push_back(static_cast<char>(v | 0x80));
        out.push_back(static_cast<char>(v));
    }
    void text(std::string_view s) {
        number(s.size());
        out.append(s);
    }
};

struct Reader {
    std::string_view in;
    bool ok = true;
    uint64_t number() {
        uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (in.empty()) break;
            const auto byte = static_cast<uint8_t>(in.front());
            in.remove_prefix(1);
            v |= static_cast<uint64_t>(byte & 0x7F) << shift;
            if (byte < 0x80) return v;
        }
        ok = false;
        return 0;
    }
    template <typename T>
    void number(T& out) { out = static_cast<T>(number()); }
    void text(std::string& out) {
        const uint64_t size = number();
        if (size > in.size()) {
            ok = false;
            return;
        }
        out.assign(in.substr(0, size));
        in.remove_prefix(size);
    }
    // How many entries follow. Each takes a byte at least, so more than there
    // are bytes left means a damaged file.
    size_t count() {
        const uint64_t n = number();
        if (n > in.size()) ok = false;
        return ok ? static_cast<size_t>(n) : 0;
    }
};

void times(Writer& w, const std::vector<int32_t>& at) {
    w.number(at.size());
    int32_t before = 0;
    for (const int32_t ms : at) {
        w.number(static_cast<uint32_t>(ms - before));
        before = ms;
    }
}

void times(Reader& r, std::vector<int32_t>& at) {
    at.resize(r.count());
    int32_t before = 0;
    for (int32_t& ms : at) ms = before += static_cast<int32_t>(r.number());
}

}  // namespace

std::string pack(const PullFacts& facts) {
    Writer w;
    w.out = kMagic;
    w.out.push_back(static_cast<char>(kVersion));
    w.number(facts.encounterId);
    w.number(facts.difficulty);
    w.number(facts.kill ? 1 : 0);
    w.number(static_cast<uint64_t>(facts.startedAtMs));
    w.number(static_cast<uint32_t>(facts.durationMs));
    w.number(static_cast<uint32_t>(facts.self + 1));
    w.number(facts.players.size());
    for (const PlayerFacts& p : facts.players) {
        w.text(p.guid);
        w.text(p.name);
        w.number(p.specId);
        w.number(p.alive.size());
        for (const auto& [from, to] : p.alive) {
            w.number(static_cast<uint32_t>(from));
            w.number(static_cast<uint32_t>(to));
        }
        w.number(p.hits.size());
        for (const SpellHits& h : p.hits) {
            w.number(h.spellId);
            w.number(h.runs.size());
            int32_t before = 0;
            for (const HitRun& run : h.runs) {
                w.number(static_cast<uint32_t>(run.startMs - before));
                w.number(static_cast<uint32_t>(run.lastMs - run.startMs));
                w.number(run.hits);
                before = run.startMs;
            }
        }
        w.number(p.casts.size());
        for (const SpellCasts& c : p.casts) {
            w.number(c.spellId);
            times(w, c.atMs);
        }
        w.number(p.often.size());
        for (const uint32_t spell : p.often) w.number(spell);
    }
    w.number(facts.deaths.size());
    for (const DeathFact& d : facts.deaths) {
        w.number(static_cast<uint32_t>(d.atMs));
        w.number(d.player);
        w.number(d.spellId);
    }
    w.number(facts.spells.size());
    for (const EnemySpell& s : facts.spells) {
        w.number(s.id);
        w.text(s.name);
        w.number(s.waves);
        w.number(s.widePercent);
        w.number(s.raidToo ? 1 : 0);
    }
    w.number(facts.marks.size());
    for (const EnemyMark& m : facts.marks) {
        w.number(static_cast<uint8_t>(m.kind));
        w.number(m.spellId);
        times(w, m.atMs);
    }
    w.number(facts.units.size());
    for (const EnemyUnit& u : facts.units) {
        w.number(u.npcId);
        w.number(static_cast<uint64_t>(u.maxHealth));
        w.number(static_cast<uint64_t>(u.health));
    }
    return std::move(w.out);
}

bool unpack(std::string_view bytes, PullFacts& out) {
    out = {};
    if (!bytes.starts_with(kMagic) || bytes.size() <= kMagic.size() ||
        static_cast<uint8_t>(bytes[kMagic.size()]) != kVersion) {
        return false;
    }
    Reader r{bytes.substr(kMagic.size() + 1)};
    r.number(out.encounterId);
    r.number(out.difficulty);
    out.kill = r.number() != 0;
    r.number(out.startedAtMs);
    r.number(out.durationMs);
    const uint64_t self = r.number();
    out.players.resize(r.count());
    if (self > out.players.size()) r.ok = false;
    else out.self = static_cast<int>(self) - 1;
    for (PlayerFacts& p : out.players) {
        r.text(p.guid);
        r.text(p.name);
        r.number(p.specId);
        p.alive.resize(r.count());
        for (auto& [from, to] : p.alive) {
            r.number(from);
            r.number(to);
        }
        p.hits.resize(r.count());
        for (SpellHits& h : p.hits) {
            r.number(h.spellId);
            h.runs.resize(r.count());
            int32_t before = 0;
            for (HitRun& run : h.runs) {
                before = run.startMs = before + static_cast<int32_t>(r.number());
                run.lastMs = run.startMs + static_cast<int32_t>(r.number());
                r.number(run.hits);
            }
        }
        p.casts.resize(r.count());
        for (SpellCasts& c : p.casts) {
            r.number(c.spellId);
            times(r, c.atMs);
        }
        p.often.resize(r.count());
        for (uint32_t& spell : p.often) r.number(spell);
    }
    out.deaths.resize(r.count());
    for (DeathFact& d : out.deaths) {
        r.number(d.atMs);
        r.number(d.player);
        r.number(d.spellId);
        if (d.player >= out.players.size()) r.ok = false;
    }
    out.spells.resize(r.count());
    for (EnemySpell& s : out.spells) {
        r.number(s.id);
        r.text(s.name);
        r.number(s.waves);
        r.number(s.widePercent);
        s.raidToo = r.number() != 0;
    }
    out.marks.resize(r.count());
    for (EnemyMark& m : out.marks) {
        m.kind = static_cast<MarkKind>(r.number());
        r.number(m.spellId);
        times(r, m.atMs);
    }
    out.units.resize(r.count());
    for (EnemyUnit& u : out.units) {
        r.number(u.npcId);
        r.number(u.maxHealth);
        r.number(u.health);
    }
    if (!r.ok || !r.in.empty()) out = {};
    return r.ok && r.in.empty();
}

}  // namespace progress

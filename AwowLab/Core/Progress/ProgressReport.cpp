#include "Core/Progress/ProgressReport.h"

#include "Core/Progress/AssignedHits.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace progress {

namespace {

constexpr int64_t kNewNightMs = 5LL * 3600 * 1000;   // a break this long starts another night
constexpr int64_t kSamePullMs = 3000;                // two logs of one pull start this close together
constexpr int32_t kAgainMs = 3000;                   // hits this far apart are separate times
constexpr float kHardlyAnyone = 0.25f;               // of non-tanks in a kill: a spell to stay out of
constexpr float kNearlyNever = 0.02f;
constexpr float kWide = 0.5f;                        // of the raid at once
constexpr float kOneJob = 0.5f;                      // of all its hits on one player: they were told to
constexpr int kOneJobTimes = 15;
constexpr float kOneJobPulls = 0.7f;                 // and in this share of the pulls that got that far
constexpr float kEveryKill = 0.9f;                   // hits a few players in every kill: the boss picks them
constexpr float kFarMore = 1.5f;                     // times what is usual
constexpr float kEnoughMinutes = 10.0f;              // before a rate says anything about a player
constexpr float kLeastRate = 2.0f;                   // hits a minute worth a word
constexpr float kUsualRate = 1.0f;                   // below this most players get none: it's someone's job
constexpr int kLeastMistakes = 3;                    // over all pulls and players
constexpr int kStandsOutPulls = 3;                   // before one player's mistakes say anything
constexpr float kTwiceOurs = 2.0f;                   // times the raid's middle one, for a rare mistake
constexpr float kFarMoreDeaths = 1.75f;              // times the raid's average
constexpr double kWrong = 0.05;                      // of what the report claims, this much may be luck
constexpr int32_t kSlotMs = 10000;                   // how finely it is known when a mechanic comes
constexpr float kGotToIt = 0.05f;                    // of the most danger anyone was in: less is before it comes

// One counted pull: its facts, its phases, and where it stops counting
struct Counted {
    const PullFacts* facts = nullptr;
    std::vector<PhaseSpan> phases;
    std::vector<int> row;            // facts->players index to the player's row
};

std::string withoutRealm(const std::string& name) { return name.substr(0, name.find('-')); }

float healthLeft(const PullFacts& pull) {
    if (pull.kill) return 0.0f;
    // Bosses that share a fight have health of the same size; adds have far less
    double left = 0.0, most = 0.0;
    const int64_t largest = pull.units.empty() ? 0 : pull.units.front().maxHealth;
    std::vector<uint32_t> counted;
    for (const EnemyUnit& u : pull.units) {
        if (u.maxHealth * 3 < largest || std::ranges::contains(counted, u.npcId)) continue;
        counted.push_back(u.npcId);
        left += static_cast<double>(u.health);
        most += static_cast<double>(u.maxHealth);
    }
    return most > 0.0 ? static_cast<float>(left / most * 100.0) : 100.0f;
}

int phaseAt(const std::vector<PhaseSpan>& phases, int32_t ms) {
    int phase = phases.front().phase;
    for (const PhaseSpan& span : phases) {
        if (span.startMs <= ms) phase = span.phase;
    }
    return phase;
}

// Minutes a player was alive in each phase while the pull counted
std::map<int, float> minutesByPhase(const PlayerFacts& player, const std::vector<PhaseSpan>& phases, int32_t end) {
    std::map<int, float> out;
    for (const PhaseSpan& span : phases) {
        for (const auto& [from, to] : player.alive) {
            const int32_t a = (std::max)(from, span.startMs), b = (std::min)({to, span.endMs, end});
            if (b > a) out[span.phase] += static_cast<float>(b - a) / 60000.0f;
        }
    }
    return out;
}

// When a spell separately hit a player before `end`
std::vector<int32_t> occasions(const SpellHits& hits, int32_t end) {
    std::vector<int32_t> out;
    int32_t last = INT32_MIN / 2;
    for (const HitRun& run : hits.runs) {
        if (run.startMs > end) break;
        if (run.startMs - last > kAgainMs) out.push_back(run.startMs);
        last = run.lastMs;
    }
    return out;
}

// What a spell did over all pulls
struct Seen {
    std::string name;
    float wide = 0.0f;                          // the usual share of the raid at once
    std::vector<uint8_t> wides;
    int pulls = 0;
    std::unordered_map<int, int> times;         // by row
    int total = 0;
    int onTanks = 0;
    int struck = 0;                             // non-tanks it hit, pull by pull
    int couldBe = 0;                            // of this many
    bool raidToo = false;
    bool oneJob = false;                        // one player takes it nearly every time it comes
};

enum class Verdict { Skip, Mistake, TooLong };

// A spell nobody measured: judged by the group's own pulls
Verdict judgeUnmeasured(const Seen& seen, int pulls) {
    if (seen.wide >= kWide || seen.onTanks * 2 > seen.total || seen.oneJob) return Verdict::Skip;
    // In nearly every pull: the boss picks someone
    if (static_cast<float>(seen.pulls) >= kEveryKill * static_cast<float>(pulls)) return Verdict::Skip;
    return static_cast<float>(seen.struck) <= kHardlyAnyone * static_cast<float>(seen.couldBe) ? Verdict::Mistake : Verdict::Skip;
}

Verdict judge(const Seen& seen, const SpellNorm* norm, bool measured, int pulls) {
    if (seen.raidToo && !norm) return Verdict::Skip;
    if (!measured) return judgeUnmeasured(seen, pulls);
    const float inKills = norm ? norm->nonTanksHit : 0.0f;
    if (norm && inKills <= kNearlyNever && norm->tanksHit >= 0.5f) return Verdict::Skip;       // the tanks' own
    if (seen.wide >= kWide || (norm && norm->soak)) return Verdict::Skip;                      // nobody's own mistake
    if (inKills > kHardlyAnyone) return Verdict::TooLong;
    if (norm && norm->killsSeen >= kEveryKill &&
        static_cast<float>(seen.struck) < kFarMore * inKills * static_cast<float>(seen.couldBe)) {
        return Verdict::Skip;
    }
    if (!norm && seen.onTanks * 10 > seen.total * 9) return Verdict::Skip;
    return seen.oneJob ? Verdict::Skip : Verdict::Mistake;
}

// Whether one player takes a spell for the raid: most of its hits, and in
// most of their pulls that lasted until it usually comes. Someone who keeps
// walking into it alone has the first but not the second.
bool isOneJob(uint32_t id, const Seen& seen, const std::vector<Counted>& counted, const std::vector<PullLine>& pulls) {
    const auto most = std::ranges::max_element(seen.times, {}, [](const auto& t) { return t.second; });
    if (most == seen.times.end() || most->second < kOneJobTimes ||
        static_cast<float>(most->second) <= kOneJob * static_cast<float>(seen.total)) {
        return false;
    }
    std::vector<int32_t> firsts;                // when it first hit them, by pull
    std::vector<int32_t> missed;                // how long the pulls without it lasted
    for (size_t n = 0; n < counted.size(); ++n) {
        const auto at = std::ranges::find(counted[n].row, most->first);
        if (at == counted[n].row.end()) continue;
        const PlayerFacts& player = counted[n].facts->players[static_cast<size_t>(at - counted[n].row.begin())];
        const auto hits = std::ranges::find(player.hits, id, &SpellHits::spellId);
        if (hits != player.hits.end() && hits->runs.front().startMs <= pulls[n].countedMs) firsts.push_back(hits->runs.front().startMs);
        else missed.push_back(pulls[n].countedMs);
    }
    if (firsts.empty()) return false;
    const auto middle = firsts.begin() + static_cast<std::ptrdiff_t>(firsts.size() / 2);
    std::nth_element(firsts.begin(), middle, firsts.end());
    const auto without = std::ranges::count_if(missed, [&](int32_t lasted) { return lasted > *middle; });
    return static_cast<float>(firsts.size()) >= kOneJobPulls * static_cast<float>(firsts.size() + static_cast<size_t>(without));
}

// What hit a player in a pull, and whether they were there because the raid
// needs someone to be
struct OwnHit {
    HitRun run;
    bool job = false;
};
using Own = std::vector<OwnHit>;

// By pull, then by the pull's players
std::vector<std::vector<Own>> ownHits(const std::vector<uint32_t>& spells, const std::vector<Counted>& counted, const ProgressReport& report) {
    std::vector<std::vector<HitsInPull>> byRow(report.players.size());
    std::vector<std::vector<std::pair<size_t, size_t>>> from(report.players.size());
    std::vector<std::vector<Own>> out(counted.size());
    for (size_t n = 0; n < counted.size(); ++n) {
        const std::vector<PlayerFacts>& players = counted[n].facts->players;
        out[n].resize(players.size());
        for (size_t i = 0; i < players.size(); ++i) {
            HitsInPull in{&players[i], &counted[n].phases, report.pulls[n].countedMs, {}};
            for (const SpellHits& hits : players[i].hits) {
                if (std::ranges::contains(spells, hits.spellId)) in.runs.insert(in.runs.end(), hits.runs.begin(), hits.runs.end());
            }
            std::erase_if(in.runs, [&](const HitRun& run) { return run.startMs > in.endMs; });
            std::ranges::stable_sort(in.runs, {}, &HitRun::startMs);
            const size_t row = static_cast<size_t>(counted[n].row[i]);
            byRow[row].push_back(std::move(in));
            from[row].emplace_back(n, i);
        }
    }
    for (size_t row = 0; row < byRow.size(); ++row) {
        const std::vector<std::vector<bool>> jobs = assignedHits(byRow[row]);
        for (size_t k = 0; k < jobs.size(); ++k) {
            Own& own = out[from[row][k].first][from[row][k].second];
            for (size_t r = 0; r < jobs[k].size(); ++r) own.push_back({byRow[row][k].runs[r], jobs[k][r]});
        }
    }
    return out;
}

// Ten seconds of a phase
struct Slot {
    int phase = 1;
    int number = 0;
    int32_t startMs = 0;

    std::pair<int, int> key() const { return {phase, number}; }
};

std::vector<Slot> slotsAlive(const PlayerFacts& player, const std::vector<PhaseSpan>& phases, int32_t end) {
    std::vector<Slot> out;
    for (const PhaseSpan& span : phases) {
        const int32_t stop = (std::min)(span.endMs, end);
        for (int32_t at = span.startMs, n = 0; at < stop; at += kSlotMs, ++n) {
            const int32_t until = (std::min)(at + kSlotMs, stop);
            if (std::ranges::any_of(player.alive, [&](const auto& a) { return a.first < until && a.second > at; })) {
                out.push_back({span.phase, n, at});
            }
        }
    }
    return out;
}

// One player in one pull, for one mechanic
struct Chance {
    uint16_t pull = 0;
    size_t row = 0;
    std::optional<int32_t> hitMs;
    const std::vector<Slot>* slots = nullptr;
    float expected = 0.0f;

    size_t hitSlot() const {
        size_t at = 0;
        for (size_t i = 0; i < slots->size(); ++i) {
            if ((*slots)[i].startMs <= *hitMs) at = i;
        }
        return at;
    }
};

// Sets how likely each was to be hit, going by when the mechanic hit anyone
// in all pulls and how long they were alive for it
void expect(std::vector<Chance>& chances) {
    struct Danger {
        float hits = 0.0f, about = 0.0f;
    };
    std::map<std::pair<int, int>, Danger> when;
    for (const Chance& c : chances) {
        const size_t last = c.hitMs ? c.hitSlot() + 1 : c.slots->size();
        for (size_t i = 0; i < last && i < c.slots->size(); ++i) {
            Danger& d = when[(*c.slots)[i].key()];
            d.about += 1.0f;
            if (c.hitMs && i + 1 == last) d.hits += 1.0f;
        }
    }
    for (Chance& c : chances) {
        float danger = 0.0f;
        for (const Slot& slot : *c.slots) {
            if (const Danger& d = when[slot.key()]; d.about > 0.0f) danger += d.hits / d.about;
        }
        c.expected = 1.0f - std::exp(-danger);
    }
}

// Whether a rare thing happens to them so much more often that it matters,
// if it isn't luck
bool farMoreOften(const Course& course, float times, float usual) {
    return course.judged() && course.lately() && course.all.amount >= static_cast<float>(kStandsOutPulls) &&
           course.now.rate() >= (std::max)(times * course.others, kFarMore * usual);
}

// The same for what everyone gets some of
bool farMoreHits(const Course& course) {
    const Stretch& now = course.now;
    return course.judged() && course.lately() && now.of >= kEnoughMinutes && now.rate() >= kLeastRate && now.rate() > now.most / now.of * 0.75f &&
           now.rate() > course.others * kFarMore;
}

bool tankSpec(uint16_t spec) {
    return spec == 250 || spec == 581 || spec == 104 || spec == 268 || spec == 66 || spec == 73;
}

}  // namespace

bool wentFurther(const PullLine& a, const PullLine& b, bool phasesRepeat) {
    if (a.kill != b.kill) return a.kill;
    if (a.kill) return a.durationMs < b.durationMs;
    if (!phasesRepeat && a.phase != b.phase) return a.phase > b.phase;
    if (std::abs(a.healthPercent - b.healthPercent) > 0.05f) return a.healthPercent < b.healthPercent;
    return a.durationMs > b.durationMs;
}

ProgressReport build(const std::vector<PullFacts>& pulls, const EncounterNorm* norm, const ReportOptions& options) {
    ProgressReport out;
    out.measured = norm && !norm->spells.empty();

    // --- The pulls that count, by night ---
    std::vector<size_t> order(pulls.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::ranges::stable_sort(order, {}, [&](size_t i) { return pulls[i].startedAtMs; });
    std::vector<Counted> counted;
    int64_t lastStart = INT64_MIN / 2, lastEnd = INT64_MIN / 2;
    for (const size_t i : order) {
        const PullFacts& pull = pulls[i];
        if (pull.startedAtMs - lastStart < kSamePullMs) continue;
        lastStart = pull.startedAtMs;
        if (pull.durationMs < options.shortestMs && !pull.kill) {
            ++out.tooShort;
            continue;
        }
        if (out.nights.empty() || pull.startedAtMs - lastEnd > kNewNightMs) {
            out.nights.push_back({pull.startedAtMs, 0, static_cast<int>(out.pulls.size())});
        }
        lastEnd = pull.startedAtMs + pull.durationMs;

        Counted c{&pull, phasesOf(pull, norm), {}};
        PullLine line;
        line.source = i;
        line.startedAtMs = pull.startedAtMs;
        line.durationMs = pull.durationMs;
        const int lost = options.lostAfterDeaths > 0 ? options.lostAfterDeaths
                                                     : (std::max)(3, static_cast<int>(pull.players.size()) / 5);
        line.countedMs = static_cast<int>(pull.deaths.size()) >= lost ? pull.deaths[static_cast<size_t>(lost) - 1].atMs
                                                                      : pull.durationMs;
        line.night = static_cast<int>(out.nights.size()) - 1;
        line.kill = pull.kill;
        line.phase = c.phases.back().phase;
        line.stage = {line.phase, false};
        if (norm) {
            if (const auto it = norm->stages.find(line.phase); it != norm->stages.end()) line.stage = it->second;
        }
        line.healthPercent = healthLeft(pull);
        NightLine& night = out.nights.back();
        ++night.pulls;
        out.pulls.push_back(line);
        if (wentFurther(line, out.pulls[static_cast<size_t>(night.best)], norm && norm->phasesRepeat)) night.best = static_cast<int>(out.pulls.size()) - 1;
        counted.push_back(std::move(c));
    }
    const size_t nights = out.nights.size();

    // --- Who was there ---
    std::unordered_map<std::string, int> rowOf;
    std::vector<std::unordered_map<uint16_t, int>> specs;
    std::vector<bool> tank;
    std::vector<std::vector<Try>> earlyTries;
    for (size_t n = 0; n < counted.size(); ++n) {
        const PullFacts& pull = *counted[n].facts;
        const size_t night = static_cast<size_t>(out.pulls[n].night);
        counted[n].row.resize(pull.players.size());
        for (size_t i = 0; i < pull.players.size(); ++i) {
            const PlayerFacts& p = pull.players[i];
            const auto [it, fresh] = rowOf.try_emplace(p.guid, static_cast<int>(out.players.size()));
            if (fresh) {
                PlayerRow row;
                row.guid = p.guid;
                row.earlyByNight.assign(nights, 0);
                row.pullsByNight.assign(nights, 0);
                out.players.push_back(std::move(row));
                specs.emplace_back();
                earlyTries.emplace_back();
            }
            counted[n].row[i] = it->second;
            PlayerRow& row = out.players[static_cast<size_t>(it->second)];
            if (!p.name.empty()) row.name = withoutRealm(p.name);
            ++row.pulls;
            ++row.pullsByNight[night];
            ++specs[static_cast<size_t>(it->second)][p.specId];
            for (const auto& [phase, minutes] : minutesByPhase(p, counted[n].phases, out.pulls[n].countedMs)) {
                row.minutes += minutes;
            }
        }
        // The first players to die; one who was raised and died again is one
        std::vector<uint16_t> first;
        for (const DeathFact& death : pull.deaths) {
            if (static_cast<int>(first.size()) >= options.firstDeaths) break;
            if (std::ranges::contains(first, death.player)) continue;
            first.push_back(death.player);
            PlayerRow& row = out.players[static_cast<size_t>(counted[n].row[death.player])];
            ++row.earlyDeaths;
            ++row.earlyByNight[night];
            row.deathMoments.push_back({static_cast<uint16_t>(n), death.atMs});
            const auto killer = std::ranges::find(row.killers, death.spellId, &KillerCount::spellId);
            const EnemySpell* spell = pull.spell(death.spellId);
            KillerCount& by = killer != row.killers.end() ? *killer : row.killers.emplace_back(KillerCount{death.spellId});
            ++by.count;
            if (by.name.empty() && spell) by.name = spell->name;
        }
        const float each = static_cast<float>(first.size()) / static_cast<float>((std::max)(size_t{1}, pull.players.size()));
        for (size_t i = 0; i < pull.players.size(); ++i) {
            const bool died = std::ranges::contains(first, static_cast<uint16_t>(i));
            earlyTries[static_cast<size_t>(counted[n].row[i])].push_back({static_cast<uint16_t>(n), died ? 1.0f : 0.0f, 1.0f, each});
        }
    }
    for (size_t i = 0; i < out.players.size(); ++i) {
        PlayerRow& row = out.players[i];
        row.specId = std::ranges::max_element(specs[i], {}, [](const auto& s) { return s.second; })->first;
        row.tank = tankSpec(row.specId);
        tank.push_back(row.tank);
        std::ranges::reverse(row.deathMoments);
        std::ranges::stable_sort(row.killers, std::ranges::greater{}, &KillerCount::count);
        for (size_t night = 0; night < nights; ++night) {
            if (row.pullsByNight[night] == 0) row.earlyByNight[night] = -1;
        }
    }

    // --- What every spell did ---
    std::map<uint32_t, Seen> seen;
    for (size_t n = 0; n < counted.size(); ++n) {
        const PullFacts& pull = *counted[n].facts;
        std::unordered_set<uint32_t> here;
        const int others = static_cast<int>(std::ranges::count_if(
            counted[n].row, [&](int row) { return !tank[static_cast<size_t>(row)]; }));
        for (size_t i = 0; i < pull.players.size(); ++i) {
            const int row = counted[n].row[i];
            for (const SpellHits& hits : pull.players[i].hits) {
                const int times = static_cast<int>(occasions(hits, out.pulls[n].countedMs).size());
                if (times == 0) continue;
                Seen& s = seen[hits.spellId];
                here.insert(hits.spellId);
                s.times[row] += times;
                s.total += times;
                if (tank[static_cast<size_t>(row)]) s.onTanks += times;
                else ++s.struck;
            }
        }
        for (const uint32_t id : here) {
            Seen& s = seen[id];
            ++s.pulls;
            s.couldBe += others;
            if (const EnemySpell* spell = pull.spell(id)) {
                if (s.name.empty()) s.name = spell->name;
                s.wides.push_back(spell->widePercent);
                s.raidToo = s.raidToo || spell->raidToo;
            }
        }
    }

    // --- The mechanics worth a column ---
    std::map<std::string, size_t> mistakeByName;
    std::vector<Mechanic> mistakes;
    std::vector<int> mistakeTimes;
    std::vector<uint32_t> tooLong;
    for (auto& [id, s] : seen) {
        // Nameless damage is falling and the like, and the boss's own swings
        if (id == kMeleeSpell || id == kEnvironmentSpell || (s.name.empty() && id != kFallingSpell)) continue;
        if (!s.wides.empty()) {
            const auto middle = s.wides.begin() + static_cast<std::ptrdiff_t>(s.wides.size() / 2);
            std::nth_element(s.wides.begin(), middle, s.wides.end());
            s.wide = static_cast<float>(*middle) / 100.0f;
        }
        s.oneJob = isOneJob(id, s, counted, out.pulls);
        const SpellNorm* known = nullptr;
        if (norm) {
            if (const auto it = norm->spells.find(id); it != norm->spells.end()) known = &it->second;
        }
        switch (judge(s, known, out.measured, static_cast<int>(counted.size()))) {
            case Verdict::Mistake: {
                const auto [it, fresh] = mistakeByName.try_emplace(s.name, mistakes.size());
                if (fresh) {
                    mistakes.push_back({MechanicKind::Mistake, {}, s.name});
                    mistakeTimes.push_back(0);
                }
                mistakes[it->second].spells.push_back(id);
                mistakeTimes[it->second] += s.total;
                break;
            }
            case Verdict::TooLong:
                tooLong.push_back(id);
                break;
            default:
                break;
        }
    }

    // --- What everyone gets some of, and who gets far more ---
    struct Long {
        Mechanic mechanic;
        std::vector<Cell> cells;
        float excess = 0.0f;
    };
    std::vector<Long> longs;
    // How likely luck would explain each thing that could be claimed
    std::vector<double> lucks, trendLucks;
    const auto note = [&](const Course& course) {
        if (course.all.pulls == 0 || !course.judged()) return;
        lucks.push_back(course.luck);
        if (course.trendAsked) trendLucks.push_back(course.trendLuck);
    };
    for (const uint32_t id : tooLong) {
        const SpellNorm& known = norm->spells.at(id);
        Long entry{{MechanicKind::TooLong, {id}, seen[id].name}, std::vector<Cell>(out.players.size())};
        std::vector<std::vector<float>> minutes(out.players.size(), std::vector<float>(nights, 0.0f));
        std::vector<std::vector<float>> hitsBy = minutes;
        std::vector<std::vector<Try>> tries(out.players.size());
        const std::vector<std::vector<Own>> own = ownHits({id}, counted, out);
        float usual = 0.0f, high = 0.0f, all = 0.0f;
        int assigned = 0, total = 0;
        for (size_t n = 0; n < counted.size(); ++n) {
            const PullFacts& pull = *counted[n].facts;
            const size_t night = static_cast<size_t>(out.pulls[n].night);
            bool anyone = false;
            for (size_t i = 0; i < pull.players.size(); ++i) {
                const size_t row = static_cast<size_t>(counted[n].row[i]);
                // Only the phases it happens in, so an early wipe compares fairly
                float here = 0.0f, allowed = 0.0f, middle = 0.0f;
                for (const auto& [phase, m] : minutesByPhase(pull.players[i], counted[n].phases, out.pulls[n].countedMs)) {
                    const auto rate = known.perMinute.find(phase);
                    if (rate == known.perMinute.end()) continue;
                    here += m;
                    allowed += m * rate->second.highest;
                    middle += m * rate->second.middle;
                }
                usual += middle;
                if (here > 0.0f) tries[row].push_back({static_cast<uint16_t>(n), 0.0f, here, middle, allowed});
                minutes[row][night] += here;
                high += allowed;
                all += here;
                int count = 0, jobs = 0;
                std::optional<int32_t> worst;
                uint32_t most = 0;
                for (const auto& [run, job] : own[n][i]) {
                    if (!known.perMinute.contains(phaseAt(counted[n].phases, run.startMs))) continue;
                    if (job) {
                        jobs += static_cast<int>(run.hits);
                        continue;
                    }
                    count += static_cast<int>(run.hits);
                    if (run.hits > most) {
                        most = run.hits;
                        worst = run.startMs;
                    }
                }
                entry.cells[row].assigned += jobs;
                if (!tank[row]) {
                    assigned += jobs;
                    total += count + jobs;
                }
                if (count == 0) continue;
                anyone = true;
                hitsBy[row][night] += static_cast<float>(count);
                if (here > 0.0f) tries[row].back().amount = static_cast<float>(count);
                if (static_cast<float>(count) > allowed + 1.0f) {
                    ++entry.cells[row].pulls;
                    entry.cells[row].moments.push_back({static_cast<uint16_t>(n), *worst});
                }
            }
            entry.mechanic.pulls += anyone ? 1 : 0;
        }
        if (all <= 0.0f || usual / all < kUsualRate) continue;
        entry.mechanic.usual = usual / all;
        entry.mechanic.assigned = total > 0 ? static_cast<float>(assigned) / static_cast<float>(total) : 0.0f;
        entry.mechanic.high = high / all;
        std::vector<float> rates, alive(out.players.size(), 0.0f);
        for (size_t row = 0; row < out.players.size(); ++row) {
            Cell& cell = entry.cells[row];
            float m = 0.0f, h = 0.0f;
            for (size_t night = 0; night < nights; ++night) {
                m += minutes[row][night];
                h += hitsBy[row][night];
                cell.byNight.push_back(minutes[row][night] >= 1.0f ? hitsBy[row][night] / minutes[row][night] : -1.0f);
            }
            cell.perMinute = m > 0.0f ? h / m : 0.0f;
            alive[row] = m;
            // Tanks stand where the boss is; their numbers aren't compared
            if (!tank[row] && m >= kEnoughMinutes) rates.push_back(cell.perMinute);
        }
        if (rates.empty()) continue;
        // Everyone getting more than in a kill is the raid's plan, not a
        // player: only those well above their own raid stand out
        const auto middle = rates.begin() + static_cast<std::ptrdiff_t>(rates.size() / 2);
        std::nth_element(rates.begin(), middle, rates.end());
        const float ours = *middle;
        entry.mechanic.ours = ours;
        std::vector<bool> compared(out.players.size());
        for (size_t row = 0; row < out.players.size(); ++row) compared[row] = !tank[row] && alive[row] >= kEnoughMinutes;
        std::vector<Course> courses = coursesOf(tries, compared, Measure::Amount);
        for (size_t row = 0; row < out.players.size(); ++row) {
            Cell& cell = entry.cells[row];
            cell.theirJob = tank[row] && known.tanksHit > kHardlyAnyone;
            cell.course = std::move(courses[row]);
            if (tank[row]) {
                cell.course.trend = Trend::TooFew;
                continue;
            }
            note(cell.course);
            cell.standsOut = farMoreHits(cell.course);
            // A column stays for those who learned it, too
            const bool atAll = alive[row] >= kEnoughMinutes && cell.perMinute >= kLeastRate &&
                               cell.perMinute > entry.mechanic.high * 0.75f && cell.perMinute > ours * kFarMore;
            if (cell.standsOut || atAll) entry.excess += (std::max)(0.1f, cell.perMinute - ours);
        }
        if (entry.excess > 0.0f) longs.push_back(std::move(entry));
    }
    std::ranges::stable_sort(longs, std::ranges::greater{}, &Long::excess);

    // --- Each player's cells: mistakes ---
    std::vector<size_t> byTimes(mistakes.size());
    std::iota(byTimes.begin(), byTimes.end(), size_t{0});
    std::ranges::stable_sort(byTimes, std::ranges::greater{}, [&](size_t i) { return mistakeTimes[i]; });
    for (const size_t i : byTimes) {
        const bool alsoLong = std::ranges::any_of(longs, [&](const Long& l) { return l.mechanic.name == mistakes[i].name; });
        if (mistakeTimes[i] >= kLeastMistakes && !alsoLong) out.mechanics.push_back(std::move(mistakes[i]));
    }
    for (PlayerRow& row : out.players) row.cells.resize(out.mechanics.size());
    // What tanks get hit by in kills is their job
    std::vector<bool> tanksToo;
    for (const Mechanic& mechanic : out.mechanics) {
        tanksToo.push_back(norm && std::ranges::any_of(mechanic.spells, [&](uint32_t id) {
            const auto it = norm->spells.find(id);
            return it != norm->spells.end() && it->second.tanksHit > kHardlyAnyone;
        }));
    }
    std::vector<std::vector<std::vector<Slot>>> slots(counted.size());
    for (size_t n = 0; n < counted.size(); ++n) {
        for (const PlayerFacts& p : counted[n].facts->players) {
            slots[n].push_back(slotsAlive(p, counted[n].phases, out.pulls[n].countedMs));
        }
    }
    for (size_t m = 0; m < out.mechanics.size(); ++m) {
        Mechanic& mechanic = out.mechanics[m];
        std::vector<Chance> chances;
        const std::vector<std::vector<Own>> own = ownHits(mechanic.spells, counted, out);
        float assigned = 0.0f, missteps = 0.0f;
        for (size_t n = 0; n < counted.size(); ++n) {
            const PullFacts& pull = *counted[n].facts;
            bool anyone = false;
            for (size_t i = 0; i < pull.players.size(); ++i) {
                if (!tank[static_cast<size_t>(counted[n].row[i])]) {
                    for (const auto& [run, job] : own[n][i]) (job ? assigned : missteps) += static_cast<float>(run.hits);
                }
                if (tanksToo[m] && tank[static_cast<size_t>(counted[n].row[i])]) continue;
                const size_t row = static_cast<size_t>(counted[n].row[i]);
                std::optional<int32_t> first;
                for (const auto& [run, job] : own[n][i]) {
                    if (job) out.players[row].cells[m].assigned += static_cast<int>(run.hits);
                    else if (!first) first = run.startMs;
                }
                if (first || !slots[n][i].empty()) chances.push_back({static_cast<uint16_t>(n), row, first, &slots[n][i]});
                if (!first) continue;
                anyone = true;
                Cell& cell = out.players[row].cells[m];
                ++cell.pulls;
                cell.moments.push_back({static_cast<uint16_t>(n), *first});
            }
            mechanic.pulls += anyone ? 1 : 0;
        }
        if (assigned > 0.0f) mechanic.assigned = assigned / (assigned + missteps);
        if (norm) {
            for (const uint32_t id : mechanic.spells) {
                if (const auto it = norm->spells.find(id); it != norm->spells.end()) {
                    mechanic.usual = (std::max)(mechanic.usual, it->second.nonTanksHit);
                }
            }
        }
        expect(chances);
        const auto most = std::ranges::max_element(chances, {}, &Chance::expected);
        const float gotToIt = most == chances.end() ? 0.0f : kGotToIt * most->expected;
        std::vector<std::vector<Try>> tries(out.players.size());
        for (const Chance& c : chances) {
            if (c.hitMs || c.expected > gotToIt) tries[c.row].push_back({c.pull, c.hitMs ? 1.0f : 0.0f, 1.0f, c.expected});
        }
        std::vector<bool> compared(out.players.size());
        for (size_t row = 0; row < out.players.size(); ++row) compared[row] = !tank[row];
        std::vector<Course> courses = coursesOf(tries, compared, Measure::Happened, mechanic.usual);
        std::vector<float> shares;
        for (size_t row = 0; row < out.players.size(); ++row) {
            if (!tank[row] && out.players[row].pulls * 2 >= static_cast<int>(counted.size())) shares.push_back(courses[row].all.rate());
        }
        if (!shares.empty()) {
            const auto middle = shares.begin() + static_cast<std::ptrdiff_t>(shares.size() / 2);
            std::nth_element(shares.begin(), middle, shares.end());
            mechanic.ours = *middle;
        }
        for (size_t row = 0; row < out.players.size(); ++row) {
            Cell& cell = out.players[row].cells[m];
            cell.theirJob = tank[row] && tanksToo[m];
            cell.course = std::move(courses[row]);
            cell.standsOut = farMoreOften(cell.course, kTwiceOurs, mechanic.usual);
            if (!cell.theirJob) note(cell.course);
            std::vector<Stretch> byNight(nights);
            for (const Try& t : tries[row]) {
                Stretch& night = byNight[static_cast<size_t>(out.pulls[t.pull].night)];
                night.amount += t.amount;
                night.of += t.of;
            }
            for (const Stretch& night : byNight) cell.byNight.push_back(night.of > 0.0f ? night.rate() : -1.0f);
        }
    }

    for (Long& entry : longs) {
        out.mechanics.push_back(std::move(entry.mechanic));
        for (size_t row = 0; row < out.players.size(); ++row) out.players[row].cells.push_back(std::move(entry.cells[row]));
    }

    for (PlayerRow& row : out.players) {
        for (Cell& cell : row.cells) std::ranges::reverse(cell.moments);
    }
    std::vector<Course> courses = coursesOf(earlyTries, std::vector<bool>(out.players.size(), true), Measure::Happened);
    for (size_t i = 0; i < out.players.size(); ++i) {
        PlayerRow& row = out.players[i];
        row.early = std::move(courses[i]);
        row.earlyStandsOut = farMoreOften(row.early, kFarMoreDeaths, 0.0f);
        note(row.early);
    }

    // --- Only what luck is unlikely to explain is claimed ---
    const double limit = believable(lucks, kWrong), trendLimit = believable(trendLucks, kWrong);
    const auto settle = [&](Course& course, bool& claimed) {
        claimed = claimed && course.luck <= limit;
        if (course.trendLuck > trendLimit && (course.trend == Trend::Better || course.trend == Trend::Worse)) course.trend = Trend::Same;
    };
    for (PlayerRow& row : out.players) {
        settle(row.early, row.earlyStandsOut);
        for (Cell& cell : row.cells) settle(cell.course, cell.standsOut);
    }
    const auto columns = [](const PlayerRow& row) {
        return std::ranges::count_if(row.cells, &Cell::standsOut) + (row.earlyStandsOut ? 1 : 0);
    };
    std::ranges::stable_sort(out.players, [&](const PlayerRow& a, const PlayerRow& b) {
        if (columns(a) != columns(b)) return columns(a) > columns(b);
        const float x = a.early.now.rate(), y = b.early.now.rate();
        return x != y ? x > y : a.pulls > b.pulls;
    });
    for (auto c = counted.rbegin(); c != counted.rend() && out.self < 0; ++c) {
        if (c->facts->self < 0) continue;
        const std::string& guid = c->facts->players[static_cast<size_t>(c->facts->self)].guid;
        out.self = static_cast<int>(std::ranges::find(out.players, guid, &PlayerRow::guid) - out.players.begin());
    }

    for (size_t p = 0; p < out.players.size(); ++p) {
        const PlayerRow& row = out.players[p];
        const auto add = [&](int mechanic, const Course& course, bool standsOut) {
            if (standsOut) {
                out.findings.push_back({FindingKind::PlayerNeedsHelp, mechanic, static_cast<int>(p), course.luck});
            } else if (course.trend == Trend::Better && course.before().rate() >= kFarMore * course.othersBefore) {
                // Only for those it was a problem for
                out.findings.push_back({FindingKind::PlayerLearned, mechanic, static_cast<int>(p), course.trendLuck});
            }
        };
        add(Finding::kEarlyDeaths, row.early, row.earlyStandsOut);
        for (size_t m = 0; m < row.cells.size(); ++m) {
            if (!row.cells[m].theirJob) add(static_cast<int>(m), row.cells[m].course, row.cells[m].standsOut);
        }
    }
    std::ranges::stable_sort(out.findings, {}, [](const Finding& f) { return std::pair(f.kind, f.luck); });
    return out;
}

}  // namespace progress

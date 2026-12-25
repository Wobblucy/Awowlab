#include "Core/Progress/Assignments.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace progress {

namespace {

constexpr int32_t kNewPhaseMs = 5000;      // events closer than this are one change of phase
constexpr int32_t kFitMs = 15000;          // how far a note may count from another moment than ours
constexpr int32_t kFitWidthMs = 3000;      // its lines agree on that this closely
constexpr float kFits = 0.6f;              // of a phase's lines, over all pulls
constexpr float kDoesntFit = 0.25f;
constexpr int kLeastFits = 5;
constexpr int kLeastLines = 2;
constexpr int kLeastMissed = 3;            // before it says anything about someone
constexpr float kFarMore = 1.75f;          // times what the others miss
constexpr float kLeastShare = 0.2f;        // of the pulls it was due in
constexpr float kRarelyMissed = 0.02f;
constexpr double kWrong = 0.05;            // of what is claimed, this much may be luck
constexpr float kHabit = 0.6f;             // of the pulls that get there, for a cooldown to have its moment
constexpr int kLeastHabits = 5;            // pulls with it
constexpr int kLeastPresses = 3;           // before "usually" means something
constexpr float kFollowed = 0.25f;         // of its credit, for a line to speak for its note
constexpr float kImpossible = -1e9f;
constexpr int32_t kMovedMs = 60000;        // further away it is another cooldown, not a moved one
constexpr int32_t kTogetherMs = 8000;      // a cast this close to its line fits it, when placing a phase

bool samePhase(float a, float b) { return std::abs(a - b) < 0.01f; }

const EnemyMark* markOf(const PullFacts& pull, MarkKind kind, uint32_t spell) {
    for (const EnemyMark& m : pull.marks) {
        if (m.kind == kind && m.spellId == spell) return &m;
    }
    return nullptr;
}

// Where the norm says they start; without the first
NoteStarts knownStarts(const PullFacts& pull, const EncounterNorm& norm) {
    NoteStarts out;
    std::vector<int32_t> changes;
    for (const NotePhase& rule : norm.notePhases) {
        const EnemyMark* mark = markOf(pull, rule.on, rule.spellId);
        if (!mark) continue;
        if (rule.number <= 0.0f) {
            for (const int32_t ms : mark->atMs) {
                if (ms > kNewPhaseMs) changes.push_back(ms + rule.shiftMs);
            }
        } else if (mark->atMs.size() >= static_cast<size_t>(rule.time)) {
            out.emplace_back(rule.number, mark->atMs[static_cast<size_t>(rule.time) - 1] + rule.shiftMs);
        }
    }
    std::ranges::sort(changes);
    float number = 1.0f;
    int32_t last = INT32_MIN / 2;
    for (const int32_t ms : changes) {
        if (ms - last >= kNewPhaseMs) out.emplace_back(++number, ms);
        last = ms;
    }
    return out;
}

bool isKnown(float phase, const EncounterNorm* norm) {
    return norm && std::ranges::any_of(norm->notePhases, [&](const NotePhase& rule) {
        return rule.number <= 0.0f ? samePhase(phase, std::round(phase)) : samePhase(rule.number, phase);
    });
}

// One moment in each pull that has it
using Moments = std::vector<std::optional<int32_t>>;

struct Fit {
    float share = 0.0f;          // of the lines' boss casts that come when the note has them
    int times = 0;
    int32_t shiftMs = 0;
    bool asked = false;          // whether there was enough to go by
};

// How well a phase's lines go with counting from `from`, at most `reach` off
Fit fitOf(const std::vector<const NoteLine*>& lines, const std::vector<const PullFacts*>& pulls, const Moments& from,
          int32_t reach, int32_t width) {
    std::set<std::pair<uint32_t, int32_t>> casts;
    for (const NoteLine* line : lines) {
        if (line->bossSpellId != 0) casts.emplace(line->bossSpellId, line->atMs);
    }
    std::vector<int32_t> off;
    int expected = 0;
    for (size_t n = 0; n < pulls.size(); ++n) {
        if (!from[n]) continue;
        for (const auto& [spell, at] : casts) {
            const int32_t want = *from[n] + at;
            if (want + reach > pulls[n]->durationMs) continue;
            std::optional<int32_t> nearest;
            bool cut = false;    // only the first times are kept, and this would be a later one
            for (const MarkKind kind : {MarkKind::Cast, MarkKind::CastStart}) {
                const EnemyMark* mark = markOf(*pulls[n], kind, spell);
                if (!mark) continue;
                cut = cut || (mark->atMs.size() >= kMarkTimes && mark->atMs.back() < want - reach);
                for (const int32_t ms : mark->atMs) {
                    if (std::abs(ms - want) <= reach && (!nearest || std::abs(ms - want) < std::abs(*nearest))) nearest = ms - want;
                }
                if (nearest) break;
            }
            if (nearest) off.push_back(*nearest);
            else if (cut) continue;
            ++expected;
        }
    }
    Fit out;
    out.asked = casts.size() >= static_cast<size_t>(kLeastLines) && expected >= kLeastFits;
    std::ranges::sort(off);
    for (size_t from2 = 0, to = 0; from2 < off.size(); ++from2) {
        while (to < off.size() && off[to] - off[from2] <= width) ++to;
        const int times = static_cast<int>(to - from2);
        if (times > out.times) {
            out.times = times;
            out.shiftMs = off[from2 + (to - from2) / 2];
        }
    }
    out.share = expected > 0 ? static_cast<float>(out.times) / static_cast<float>(expected) : 0.0f;
    return out;
}

// The app's own phase a raider would call that: 2 is the second stage, 2.5
// the intermission after it
std::optional<int> stageOf(float phase, const EncounterNorm& norm) {
    const int whole = static_cast<int>(phase);
    const bool between = !samePhase(phase, static_cast<float>(whole));
    if (between && !samePhase(phase, static_cast<float>(whole) + 0.5f)) return std::nullopt;
    for (const auto& [id, stage] : norm.stages) {
        if (stage.intermission || stage.number != whole) continue;
        if (!between) return id;
        const auto next = norm.stages.find(id + 1);
        if (next != norm.stages.end() && next->second.intermission) return id + 1;
    }
    return std::nullopt;
}

// What a raid plans its healing and survival around. Some are only that for
// a healer: the same spell is damage for another spec.
bool isRaidCooldown(uint32_t spell, uint16_t spec) {
    constexpr std::array<uint32_t, 25> kForAll = {
        31821,                                                  // Paladin: Aura Mastery
        62618, 271466, 64843, 421453, 472433, 15286, 64901,     // Priest: Barrier, Luminous Barrier, Divine Hymn, Ultimate Penitence, Evangelism, Vampiric Embrace, Symbol of Hope
        51052,                                                  // Death Knight: Anti-Magic Zone
        98008, 108280, 207399,                                  // Shaman: Spirit Link, Healing Tide, Ancestral Protection
        115310, 388615, 322118, 325197, 443028,                 // Monk: Revival, Restoral, Yu'lon, Chi-Ji, Celestial Conduit
        740, 197721,                                            // Druid: Tranquility, Flourish
        196718,                                                 // Demon Hunter: Darkness
        363534, 374227, 359816, 370960,                         // Evoker: Rewind, Zephyr, Dream Flight, Emerald Communion
        97462,                                                  // Warrior: Rallying Cry
    };
    constexpr std::array<uint32_t, 6> kForHealers = {31884, 216331, 200183, 114052, 33891, 391528};
    return std::ranges::contains(kForAll, spell) || (std::ranges::contains(kForHealers, spell) && isFor("healer", "", spec));
}

Press pressOf(const std::vector<int32_t>* casts, int32_t due, std::optional<int32_t>& off) {
    off.reset();
    if (!casts) return Press::None;
    for (const int32_t ms : *casts) {
        if (!off || std::abs(ms - due) < std::abs(*off)) off = ms - due;
    }
    if (!off || std::abs(*off) > kOffTimeMs) {
        off.reset();
        return Press::None;
    }
    if (std::abs(*off) <= kFullCreditMs) return Press::OnTime;
    return *off < 0 ? Press::Early : Press::Late;
}

// A cooldown of one player in a note
struct Line {
    float phase = 1.0f;
    int32_t atMs = 0;
    uint32_t spellId = 0, bossSpellId = 0;
    int player = 0;
};

// What became of it in one pull
struct Pressed {
    enum What : uint8_t { NotDue, Dead, AllTheTime, Judged };
    What what = NotDue;
    Press press = Press::None;
    float credit = 0.0f;
    int32_t dueMs = 0;
    std::optional<int32_t> offMs;
};

struct Plan {
    std::vector<NoteStarts> starts;                // by pull
    std::vector<Line> lines;                       // by phase, then time
    std::vector<std::vector<Pressed>> presses;     // by line, then pull
    size_t certain = 0;                            // the first pull after it was pasted
};

std::vector<Line> whoGetsWhat(const RaidNote& note, const std::vector<NoteStarts>& starts, const EncounterNorm* norm,
                              const ProgressReport& report, Assignments& out) {
    std::vector<Line> lines;
    std::set<std::string> strangers;
    std::set<std::tuple<float, int32_t, uint32_t, int>> once;
    for (const NoteLine& line : note.lines) {
        if (line.spellId == 0) {
            ++out.texts;
            continue;
        }
        ++out.cooldowns;
        std::set<int> players;
        bool group = false;
        for (const std::string& word : line.who) {
            if (isRaidGroup(word)) {
                group = true;
                continue;
            }
            const size_t before = players.size();
            for (size_t p = 0; p < report.players.size(); ++p) {
                if (isFor(word, report.players[p].name, report.players[p].specId)) players.insert(static_cast<int>(p));
            }
            if (players.size() == before && !isGroupWord(word) &&
                std::ranges::none_of(report.players, [&](const PlayerRow& row) { return isFor(word, row.name, 0); })) {
                strangers.insert(word);
            }
        }
        if (group && players.empty()) ++out.groups;
        // Nobody has got there yet, or nobody knows where it is. Only the second is worth a word.
        const bool placed = samePhase(line.phase, 1.0f) || isKnown(line.phase, norm) || std::ranges::any_of(starts, [&](const NoteStarts& s) {
            return std::ranges::any_of(s, [&](const auto& start) { return samePhase(start.first, line.phase); });
        });
        if (!placed) {
            ++out.unplaced;
            continue;
        }
        if (line.atMs < 0) continue;   // before the pull, and so before the log
        for (const int player : players) {
            if (once.emplace(line.phase, line.atMs, line.spellId, player).second) {
                lines.push_back({line.phase, line.atMs, line.spellId, line.bossSpellId, player});
            }
        }
    }
    out.strangers.assign(strangers.begin(), strangers.end());
    std::ranges::stable_sort(lines, {}, [](const Line& line) { return std::tuple(line.phase, line.atMs, line.spellId); });
    return lines;
}

// Who cast what in which pull
class Usage {
public:
    Usage(const std::vector<const PullFacts*>& counted, const ProgressReport& report) : there_(counted.size()) {
        for (size_t n = 0; n < counted.size(); ++n) {
            there_[n].resize(report.players.size());
            for (const PlayerFacts& p : counted[n]->players) {
                const auto row = std::ranges::find(report.players, p.guid, &PlayerRow::guid);
                if (row == report.players.end()) continue;
                const int player = static_cast<int>(row - report.players.begin());
                there_[n][static_cast<size_t>(player)] = &p;
                for (const SpellCasts& c : p.casts) plays_.emplace(player, c.spellId, p.specId);
                for (const uint32_t spell : p.often) plays_.emplace(player, spell, p.specId);
            }
        }
    }

    bool never(const Line& line) const {
        const auto first = plays_.lower_bound({line.player, line.spellId, uint16_t{0}});
        return first == plays_.end() || std::get<0>(*first) != line.player || std::get<1>(*first) != line.spellId;
    }

    std::vector<Pressed> of(const Line& line, const std::vector<NoteStarts>& starts, const ProgressReport& report) const {
        std::vector<Pressed> out(there_.size());
        const bool cast = !never(line);
        for (size_t n = 0; n < there_.size(); ++n) {
            Pressed& pressed = out[n];
            const PlayerFacts* p = there_[n][static_cast<size_t>(line.player)];
            const auto start = std::ranges::find_if(starts[n], [&](const auto& s) { return samePhase(s.first, line.phase); });
            if (!p || start == starts[n].end()) continue;
            pressed.dueMs = start->second + line.atMs;
            const int32_t end = std::next(start) == starts[n].end() ? INT32_MAX : std::next(start)->second;
            // It counts once there was time to press it
            if (pressed.dueMs + kHalfCreditMs > (std::min)(end, report.pulls[n].countedMs)) continue;
            // A spell someone never cast with a spec isn't theirs while they play it
            if (cast && !plays_.contains({line.player, line.spellId, p->specId})) continue;
            if (std::ranges::contains(p->often, line.spellId)) {
                pressed.what = Pressed::AllTheTime;
                continue;
            }
            const auto casts = std::ranges::find(p->casts, line.spellId, &SpellCasts::spellId);
            pressed.press = pressOf(casts == p->casts.end() ? nullptr : &casts->atMs, pressed.dueMs, pressed.offMs);
            pressed.credit = pressed.offMs ? creditFor(*pressed.offMs) : 0.0f;
            const bool dead = pressed.credit <= 0.0f && (!p->aliveAt(pressed.dueMs) || !p->aliveAt(pressed.dueMs + kHalfCreditMs));
            pressed.what = dead ? Pressed::Dead : Pressed::Judged;
        }
        return out;
    }

private:
    std::vector<std::vector<const PlayerFacts*>> there_;       // by pull, then player
    std::set<std::tuple<int, uint32_t, uint16_t>> plays_;      // player, spell, spec
};

// For each pull the note it was played with, -1 for one from before them all.
// Notes come one after the other, each at the latest with the first pull after
// it was pasted; within that, where the pulls follow them best. A line that is
// followed now and then speaks for its note, one that never is against it.
std::vector<int> whichNote(const std::vector<Plan>& plans, size_t pulls) {
    const size_t notes = plans.size();
    std::vector<std::vector<float>> fits(pulls + 1, std::vector<float>(notes + 1, 0.0f));     // 0 is no note
    for (size_t i = 0; i < notes; ++i) {
        for (size_t line = 0; line < plans[i].lines.size(); ++line) {
            const std::vector<Pressed>& presses = plans[i].presses[line];
            // Never cast at all: it can't tell one note from another
            if (std::ranges::none_of(presses, [](const Pressed& p) { return p.offMs.has_value(); })) continue;
            for (size_t n = 0; n < pulls; ++n) {
                if (presses[n].what == Pressed::Judged) fits[n][i + 1] += presses[n].credit - kFollowed;
            }
        }
    }
    // The best from each pull on, for each note it can be in. Of two that fit the same the earlier note stays.
    for (size_t n = pulls; n-- > 0;) {
        for (size_t i = 0; i <= notes; ++i) {
            float best = fits[n + 1][i];
            for (size_t next = i + 1; next <= notes; ++next) best = (std::max)(best, fits[n + 1][next]);
            fits[n][i] = i < notes && plans[i].certain <= n ? kImpossible : fits[n][i] + best;
        }
    }
    std::vector<int> out(pulls);
    size_t now = 0;
    for (size_t n = 0; n < pulls; ++n) {
        for (size_t next = now + 1; next <= notes; ++next) {
            if (fits[n][next] > fits[n][now]) now = next;
        }
        out[n] = static_cast<int>(now) - 1;
    }
    return out;
}

// For each line of a note the one in the note before it that is the same
// cooldown, maybe moved; -1 for a new one
std::vector<int> sameLines(const std::vector<Line>& lines, const std::vector<Line>& before) {
    std::vector<std::tuple<int32_t, size_t, size_t>> pairs;
    for (size_t i = 0; i < lines.size(); ++i) {
        for (size_t k = 0; k < before.size(); ++k) {
            const int32_t moved = std::abs(lines[i].atMs - before[k].atMs);
            if (lines[i].player == before[k].player && lines[i].spellId == before[k].spellId && samePhase(lines[i].phase, before[k].phase) &&
                moved <= kMovedMs) {
                pairs.emplace_back(moved, i, k);
            }
        }
    }
    std::ranges::sort(pairs);
    std::vector<int> out(lines.size(), -1);
    std::vector<bool> taken(before.size());
    for (const auto& [moved, i, k] : pairs) {
        if (out[i] >= 0 || taken[k]) continue;
        out[i] = static_cast<int>(k);
        taken[k] = true;
    }
    return out;
}

}  // namespace

std::vector<NoteStarts> placePhases(const RaidNote& note, const std::vector<const PullFacts*>& pulls, const EncounterNorm* norm) {
    std::map<float, std::vector<const NoteLine*>> byPhase;
    for (const NoteLine& line : note.lines) byPhase[line.phase].push_back(&line);
    std::vector<NoteStarts> out(pulls.size(), NoteStarts{{1.0f, 0}});
    std::vector<NoteStarts> known(pulls.size());
    // Any of the app's phases, each time it comes, for a note that counts otherwise
    std::map<std::pair<int, int>, Moments> ours;
    for (size_t n = 0; n < pulls.size(); ++n) {
        if (norm) known[n] = knownStarts(*pulls[n], *norm);
        std::map<int, int> seen;
        for (const PhaseSpan& span : phasesOf(*pulls[n], norm)) {
            Moments& starts = ours[{span.phase, ++seen[span.phase]}];
            starts.resize(pulls.size());
            starts[n] = span.startMs;
        }
    }
    for (const auto& [phase, lines] : byPhase) {
        if (samePhase(phase, 1.0f)) continue;
        Moments starts(pulls.size());
        bool placed = isKnown(phase, norm);
        for (size_t n = 0; placed && n < pulls.size(); ++n) {
            for (const auto& [number, ms] : known[n]) {
                if (samePhase(number, phase)) starts[n] = ms;
            }
        }
        const Fit asKnown = placed ? fitOf(lines, pulls, starts, kTogetherMs, 2 * kTogetherMs) : Fit{};
        // Lines are often meant a little before or after what they are for. That
        // is the plan and not another way to count, so where the start is
        // known the note only has a say when hardly anything fits.
        if (!placed || (asKnown.asked && asKnown.share < kDoesntFit)) {
            Fit best;
            const Moments* from = nullptr;
            for (const auto& [which, moments] : ours) {
                const Fit fit = fitOf(lines, pulls, moments, kFitMs, kFitWidthMs);
                if (!fit.asked || fit.times < kLeastFits || fit.share < kFits || fit.share <= best.share) continue;
                best = fit;
                from = &moments;
            }
            const auto stage = !from && !placed && norm && !norm->noteSinglePhase && !norm->phasesRepeat ? stageOf(phase, *norm) : std::nullopt;
            if (const auto same = stage ? ours.find({*stage, 1}) : ours.end(); same != ours.end()) from = &same->second;
            if (from) {
                starts = *from;
                for (auto& start : starts) {
                    if (start) *start += best.shiftMs;
                }
            }
        }
        for (size_t n = 0; n < pulls.size(); ++n) {
            if (starts[n]) out[n].emplace_back(phase, (std::max)(0, *starts[n]));
        }
    }
    // A phase without lines still ends the one before it
    for (size_t n = 0; n < pulls.size(); ++n) {
        for (const auto& [number, ms] : known[n]) {
            const float phase = number;
            if (std::ranges::none_of(out[n], [&](const auto& s) { return samePhase(s.first, phase); })) out[n].emplace_back(number, ms);
        }
        std::ranges::stable_sort(out[n], {}, [](const auto& s) { return s.second; });
    }
    return out;
}

RaidNote habitsOf(const std::vector<PullFacts>& pulls, const EncounterNorm* norm, const ProgressReport& report) {
    RaidNote out;
    std::vector<const PullFacts*> counted;
    for (const PullLine& pull : report.pulls) counted.push_back(&pulls[pull.source]);
    if (counted.empty()) return out;
    out.encounterId = counted.front()->encounterId;
    out.difficulty = counted.front()->difficulty;
    std::vector<NoteStarts> starts = placePhases(out, counted, norm);
    // Nobody has looked how notes count this boss: as raiders do
    if (norm && norm->notePhases.empty() && !norm->noteSinglePhase && !norm->phasesRepeat) {
        for (size_t n = 0; n < counted.size(); ++n) {
            for (const PhaseSpan& span : phasesOf(*counted[n], norm)) {
                const auto stage = norm->stages.find(span.phase);
                if (span.startMs == 0 || stage == norm->stages.end()) continue;
                const auto before = norm->stages.find(span.phase - 1);
                const int number = !stage->second.intermission ? stage->second.number : (before == norm->stages.end() ? 0 : before->second.number);
                if (number > 0) starts[n].emplace_back(static_cast<float>(number) + (stage->second.intermission ? 0.5f : 0.0f), span.startMs);
            }
        }
    }

    // Every time someone used one, by where in the fight that was
    struct Use {
        size_t pull;
        int32_t atMs;            // into the phase
    };
    std::map<std::tuple<int, uint32_t, float>, std::vector<Use>> uses;
    const auto endOf = [&](size_t n, size_t s) {
        const int32_t lost = report.pulls[n].countedMs;
        return s + 1 < starts[n].size() ? (std::min)(lost, starts[n][s + 1].second) : lost;
    };
    for (size_t n = 0; n < counted.size(); ++n) {
        for (const PlayerFacts& p : counted[n]->players) {
            const auto row = std::ranges::find(report.players, p.guid, &PlayerRow::guid);
            if (row == report.players.end()) continue;
            for (const SpellCasts& c : p.casts) {
                if (!isRaidCooldown(c.spellId, p.specId)) continue;
                for (const int32_t ms : c.atMs) {
                    for (size_t s = 0; s < starts[n].size(); ++s) {
                        if (ms < starts[n][s].second || ms >= endOf(n, s)) continue;
                        uses[{static_cast<int>(row - report.players.begin()), c.spellId, starts[n][s].first}].push_back({n, ms - starts[n][s].second});
                    }
                }
            }
        }
    }
    for (auto& [key, list] : uses) {
        const auto& [player, spell, phase] = key;
        const std::string& guid = report.players[static_cast<size_t>(player)].guid;
        // For each pull with them in it, how long the phase was; and what it counts for
        std::map<size_t, int32_t> lasted;
        for (size_t n = 0; n < counted.size(); ++n) {
            const auto there = std::ranges::find(counted[n]->players, guid, &PlayerFacts::guid);
            if (there == counted[n]->players.end()) continue;
            for (size_t s = 0; s < starts[n].size(); ++s) {
                if (samePhase(starts[n][s].first, phase)) lasted[n] = endOf(n, s) - starts[n][s].second;
            }
        }
        const auto worth = [&](size_t n) { return std::exp2(-static_cast<float>(counted.size() - 1 - n) / static_cast<float>(kFadePulls)); };
        while (true) {
            std::ranges::sort(list, {}, &Use::atMs);
            int32_t best = -1;
            float share = 0.0f;
            for (const Use& centre : list) {
                std::set<size_t> with;
                float got = 0.0f, all = 0.0f;
                const auto gotThere = [&](size_t n) { return lasted[n] >= centre.atMs + kHalfCreditMs; };
                for (const Use& u : list) {
                    if (std::abs(u.atMs - centre.atMs) <= kHalfCreditMs && gotThere(u.pull) && with.insert(u.pull).second) got += worth(u.pull);
                }
                for (const auto& entry : lasted) {
                    if (gotThere(entry.first)) all += worth(entry.first);
                }
                if (static_cast<int>(with.size()) >= kLeastHabits && got / all > share) {
                    share = got / all;
                    best = centre.atMs;
                }
            }
            if (best < 0 || share < kHabit) break;
            std::vector<int32_t> times;
            for (const Use& u : list) {
                if (std::abs(u.atMs - best) <= kHalfCreditMs) times.push_back(u.atMs);
            }
            NoteLine& line = out.lines.emplace_back();
            line.phase = phase;
            line.atMs = times[times.size() / 2];
            line.who = {report.players[static_cast<size_t>(player)].name};
            line.spellId = spell;
            std::erase_if(list, [&](const Use& u) { return std::abs(u.atMs - best) <= 2 * kHalfCreditMs; });
        }
    }
    std::ranges::stable_sort(out.lines, {}, [](const NoteLine& line) { return std::pair(line.phase, line.atMs); });
    return out;
}

Assignments judge(const RaidNote& note, const std::vector<PullFacts>& pulls, const EncounterNorm* norm, ProgressReport& report, bool claims) {
    return judge(std::vector<DatedNote>{{INT64_MIN, note}}, pulls, norm, report, claims);
}

Assignments judge(const std::vector<DatedNote>& notes, const std::vector<PullFacts>& pulls, const EncounterNorm* norm, ProgressReport& report,
                  bool claims) {
    Assignments out;
    out.notes = static_cast<int>(notes.size());
    if (notes.empty()) return out;
    std::vector<const PullFacts*> counted;
    for (const PullLine& pull : report.pulls) counted.push_back(&pulls[pull.source]);
    const Usage usage(counted, report);

    std::vector<Plan> plans;
    for (const DatedNote& dated : notes) {
        // What is said about the lines is only of interest for the last one
        out.cooldowns = out.texts = out.groups = out.unplaced = 0;
        out.strangers.clear();
        Plan& plan = plans.emplace_back();
        plan.starts = placePhases(dated.note, counted, norm);
        plan.lines = whoGetsWhat(dated.note, plan.starts, norm, report, out);
        const auto after = std::ranges::find_if(counted, [&](const PullFacts* p) { return p->startedAtMs >= dated.pastedAtMs; });
        plan.certain = static_cast<size_t>(after - counted.begin());
        for (const Line& line : plan.lines) plan.presses.push_back(usage.of(line, plan.starts, report));
    }
    // A note was there before the next one was pasted, also when nobody knows since when
    for (size_t i = plans.size() - 1; i-- > 0;) plans[i].certain = (std::min)(plans[i].certain, plans[i + 1].certain);
    const std::vector<int> inForce = whichNote(plans, counted.size());
    const int last = static_cast<int>(plans.size()) - 1;
    if (const auto first = std::ranges::find(inForce, last); first != inForce.end()) out.since = static_cast<int>(first - inForce.begin());

    // The same cooldown in the notes before, by note: -1 where it isn't in one
    std::vector<std::vector<int>> before(plans.back().lines.size(), std::vector<int>(plans.size(), -1));
    for (size_t i = 0; i < before.size(); ++i) before[i].back() = static_cast<int>(i);
    for (size_t n = plans.size() - 1; n-- > 0;) {
        const std::vector<int> same = sameLines(plans[n + 1].lines, plans[n].lines);
        for (std::vector<int>& chain : before) {
            if (chain[n + 1] >= 0) chain[n] = same[static_cast<size_t>(chain[n + 1])];
        }
    }

    std::vector<std::vector<Try>> tries(plans.back().lines.size());
    for (size_t i = 0; i < plans.back().lines.size(); ++i) {
        const Line& line = plans.back().lines[i];
        const std::vector<int>& chain = before[i];
        Assignment& a = out.list.emplace_back();
        a.phase = line.phase;
        a.atMs = line.atMs;
        a.spellId = line.spellId;
        a.bossSpellId = line.bossSpellId;
        a.player = line.player;
        a.neverCast = usage.never(line);
        size_t oldest = plans.size() - 1;
        while (oldest > 0 && chain[oldest - 1] >= 0) --oldest;
        const auto pressOf = [&](size_t n) -> const Pressed* {
            const int note = inForce[n];
            return note < static_cast<int>(oldest) ? nullptr : &plans[static_cast<size_t>(note)].presses[static_cast<size_t>(chain[static_cast<size_t>(note)])][n];
        };
        for (size_t n = plans.size() - 1; n-- > oldest;) {
            if (const int32_t was = plans[n].lines[static_cast<size_t>(chain[n])].atMs; was != a.atMs) {
                a.wasAtMs = was;
                const auto moved = std::ranges::find_if(inForce, [&](int note) { return note > static_cast<int>(n); });
                if (moved != inForce.end()) a.movedIn = static_cast<int>(moved - inForce.begin());
                break;
            }
        }
        // Nobody can tell a line that isn't followed from one that wasn't there yet
        size_t from = 0;
        while (from < plans[oldest].certain && !(pressOf(from) && pressOf(from)->credit > 0.0f)) ++from;

        std::vector<int32_t> offs;
        bool gotThere = false;
        for (size_t n = 0; n < counted.size(); ++n) {
            // Before it was in a note: only whether they got there
            const Pressed* p = pressOf(n);
            const Pressed& now = p ? *p : plans.back().presses[i][n];
            if (n < from || !p) {
                gotThere = gotThere || now.what == Pressed::Judged;
                continue;
            }
            a.tooOften = a.tooOften || p->what == Pressed::AllTheTime;
            a.dead += p->what == Pressed::Dead ? 1 : 0;
            if (p->what != Pressed::Judged) continue;
            if (a.due++ == 0 && gotThere) a.since = static_cast<int>(n);
            ++(p->press == Press::OnTime ? a.onTime : p->press == Press::Early ? a.early : p->press == Press::Late ? a.late : a.none);
            // How they press it now, not how they did when it was elsewhere
            if (p->offMs && (a.movedIn < 0 || n >= static_cast<size_t>(a.movedIn))) offs.push_back(*p->offMs);
            tries[i].push_back({static_cast<uint16_t>(n), 1.0f - p->credit});
            if (p->press != Press::OnTime) {
                a.missed.push_back({static_cast<uint16_t>(n), p->dueMs});
                a.how.push_back({p->press, p->offMs.value_or(0)});
            }
        }
        a.notYet = a.due == 0 && gotThere && !a.neverCast && !a.tooOften;
        std::ranges::reverse(a.missed);
        std::ranges::reverse(a.how);
        if (offs.size() >= static_cast<size_t>(kLeastPresses)) {
            const auto middle = offs.begin() + static_cast<std::ptrdiff_t>(offs.size() / 2);
            std::nth_element(offs.begin(), middle, offs.end());
            a.usuallyMs = *middle;
        }
    }

    // --- What can be said about it ---
    float missed = 0.0f, due = 0.0f;
    std::vector<bool> compared(out.list.size());
    for (size_t i = 0; i < out.list.size(); ++i) {
        compared[i] = out.list[i].judged();
        for (const Try& t : tries[i]) {
            if (!compared[i]) break;
            missed += t.amount;
            due += t.of;
        }
    }
    const float usual = (std::max)(kRarelyMissed, due > 0.0f ? missed / due : 0.0f);
    for (auto& list : tries) {
        for (Try& t : list) t.expected = usual;
    }
    std::vector<Course> courses = coursesOf(tries, compared, Measure::Happened);
    std::vector<double> lucks, trendLucks;
    for (size_t i = 0; i < out.list.size(); ++i) {
        Assignment& a = out.list[i];
        std::vector<Stretch> nights(report.nights.size());
        for (const Try& t : tries[i]) {
            Stretch& night = nights[static_cast<size_t>(report.pulls[t.pull].night)];
            night.amount += t.amount;
            night.of += t.of;
        }
        for (const Stretch& night : nights) a.byNight.push_back(night.of > 0.0f ? night.rate() : -1.0f);
        a.course = std::move(courses[i]);
        if (!a.judged() || !claims) continue;
        if (a.course.judged()) lucks.push_back(a.course.luck);
        if (a.course.trendAsked) trendLucks.push_back(a.course.trendLuck);
    }
    const double limit = believable(lucks, kWrong), trendLimit = believable(trendLucks, kWrong);
    for (size_t i = 0; i < out.list.size(); ++i) {
        Assignment& a = out.list[i];
        Course& c = a.course;
        if (!claims) {
            // What someone usually does was picked by how often they do it
            c.trend = Trend::Same;
            continue;
        }
        a.standsOut = a.judged() && c.judged() && c.lately() && c.luck <= limit && c.all.amount >= static_cast<float>(kLeastMissed) &&
                      c.now.rate() >= (std::max)(kLeastShare, kFarMore * c.others);
        if (c.trendLuck > trendLimit && (c.trend == Trend::Better || c.trend == Trend::Worse)) c.trend = Trend::Same;
        Finding found{FindingKind::PlayerNeedsHelp, 0, a.player, c.luck, static_cast<int>(i)};
        if (!a.standsOut) {
            if (!a.judged() || c.trend != Trend::Better || c.before().rate() < kFarMore * c.othersBefore) continue;
            found.kind = FindingKind::PlayerLearned;
            found.luck = c.trendLuck;
        }
        // The same cooldown at several times is one thing to talk about
        const auto same = std::ranges::find_if(report.findings, [&](const Finding& f) {
            return f.kind == found.kind && f.player == found.player && f.assignment >= 0 &&
                   out.list[static_cast<size_t>(f.assignment)].spellId == a.spellId;
        });
        if (same == report.findings.end()) report.findings.push_back(found);
        else if (found.luck < same->luck) *same = found;
    }
    std::ranges::stable_sort(report.findings, {}, [](const Finding& f) { return std::pair(f.kind, f.luck); });
    return out;
}

}  // namespace progress

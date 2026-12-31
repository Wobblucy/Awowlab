#include "Core/Plan/PlanCheck.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanFight.h"
#include "Core/Plan/PlanMoments.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <set>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <utility>

namespace fight_plan {

namespace {

constexpr double kLook = 0.25;           // seconds between two looks at somebody who is late

constexpr double kRun = 12;              // yards a second, for somebody in a hurry

double apart(Spot a, Spot b) { return std::hypot(a.east - b.east, a.north - b.north); }

// Where a job's key frame is due, and what it says
struct Wanted {
    const Move* move = nullptr;
    double after = 0;                    // seconds from the beginning of the cast
};

class Checker {
public:
    Checker(const FightPlan& plan, const PlanSheet& sheet, const PullSketch& sketch) : plan_(plan), sheet_(sheet), sketch_(sketch), lookup_(plan) {}

    PlanCheck run() {
        const auto casts = matchCasts(plan_, sketch_);
        double last = 0;
        for (const auto& cast : casts) {
            if (cast) last = (std::max)(last, sketch_.casts[*cast].at);
        }
        for (size_t c = 0; c < plan_.casts.size(); ++c) {
            if (casts[c]) findBusy(plan_.casts[c], sketch_.casts[*casts[c]]);
        }
        for (size_t c = 0; c < plan_.casts.size(); ++c) {
            if (casts[c]) check(plan_.casts[c], *casts[c]);
            else if (lookup_.secondsOf(plan_.casts[c].at) < last) out_.skipped.push_back(c);
        }
        std::ranges::stable_sort(out_.verdicts, {}, &Verdict::at);
        return std::move(out_);
    }

private:
    using Task = PullSketch::Task;

    // Who had something the game gives to anybody, that the plan has a place for
    void findBusy(const Cast& cast, const PullSketch::Cast& was) {
        for (const Job& job : plan_.jobs) {
            if (job.cast != cast.id || cast.id.empty() || job.whoever.empty()) continue;
            for (const Task& task : was.tasks) {
                if (task.does == job.does && task.person && (job.debuff == 0 || task.debuff == 0 || task.debuff == job.debuff)) busy_.push_back({*task.person, was.at, was.at + (std::max)(task.by, task.until)});
            }
        }
    }

    bool isBusy(size_t person, double at) const {
        return std::ranges::any_of(busy_, [&](const Busy& b) { return b.person == person && at >= b.from && at <= b.to + kLook; });
    }
    bool isDead(size_t person, double at) const {
        return std::ranges::any_of(sketch_.people[person].dead, [&](const auto& time) { return at >= time.first && at < time.second; });
    }

    void check(const Cast& cast, size_t c) {
        std::vector<size_t> steppedIn;               // for this cast
        const PullSketch::Cast& was = sketch_.casts[c];
        struct Slot {
            size_t job;
            Wanted wanted;
        };
        std::map<std::tuple<Does, uint32_t, std::string>, std::vector<Slot>> open;   // whose people the game or the raid picked
        for (size_t j = 0; j < plan_.jobs.size(); ++j) {
            const Job& job = plan_.jobs[j];
            if (job.cast != cast.id || cast.id.empty() || job.does == Does::Kick || job.does == Does::Boss || job.does == Does::Add || job.does == Does::Knock) continue;
            const std::optional<Wanted> wanted = frameOf(cast, job);
            if (!wanted) continue;
            const auto who = plan_.assigned.find(job.id);
            if (!job.whoever.empty() || who == plan_.assigned.end() || who->second.empty()) {
                open[{job.does, job.debuff, job.name}].push_back({j, *wanted});
                continue;
            }
            const std::vector<std::string> people = lookup_.membersOf(who->second, lookup_.secondsOf(wanted->move->at));
            for (size_t i = 0; i < people.size(); ++i) {
                const auto person = personCalled(people[i]);
                if (!person) continue;               // wasn't in this pull
                // A debuff somebody was planned to have, and the game gave to others
                const Task* task = taskOf(was, job, *person);
                if ((job.does == Does::Debuff || job.does == Does::Linked) && !task) continue;
                const double at = was.at + (task && job.does == Does::Debuff ? task->by : wanted->after);
                const Spot spot = spotOf(*wanted->move, i, people.size(), at);
                const bool out = hasStandIns(job) && isBusy(*person, at), dead = isDead(*person, at);
                // Out for a debuff isn't a mistake. Whoever did it all the same needs nobody else
                if (out && !dead) {
                    const auto stood = where(*person, at);
                    if (!stood || apart(*stood, spot) > closeTo(*wanted->move)) steps(job, j, c, at, spot, people, steppedIn);
                    else judge(j, c, *person, at, spot);
                    continue;
                }
                judge(j, c, *person, at, spot);
                if (dead) steps(job, j, c, at, spot, people, steppedIn);
            }
        }
        for (const auto& [kind, slots] : open) {
            const auto& [does, debuff, name] = kind;
            // A name somebody gave it says nothing about the pull
            const bool named = std::ranges::contains(was.tasks, name, &Task::name);
            std::vector<const Task*> had;
            for (const Task& task : was.tasks) {
                if (task.does == does && task.person && (!named || task.name == name) && (debuff == 0 || task.debuff == 0 || task.debuff == debuff)) had.push_back(&task);
            }
            // Whoever is nearest to a spot had that one. They agree on it in the raid, and the log can't tell
            struct Pair {
                double away;
                size_t slot, task;
            };
            std::vector<Pair> pairs;
            for (size_t s = 0; s < slots.size(); ++s) {
                for (size_t t = 0; t < had.size(); ++t) {
                    const double at = was.at + had[t]->by;
                    const auto stood = where(*had[t]->person, at);
                    pairs.push_back({stood ? apart(*stood, spotOf(*slots[s].wanted.move, 0, 1, at)) : std::numeric_limits<double>::max(), s, t});
                }
            }
            std::ranges::stable_sort(pairs, {}, &Pair::away);
            std::vector<bool> taken(slots.size()), placed(had.size());
            for (const Pair& pair : pairs) {
                if (taken[pair.slot] || placed[pair.task]) continue;
                taken[pair.slot] = placed[pair.task] = true;
                const double at = was.at + had[pair.task]->by;
                judge(slots[pair.slot].job, c, *had[pair.task]->person, at, spotOf(*slots[pair.slot].wanted.move, 0, 1, at));
            }
        }
    }

    // The first who is alive and free is to be there instead
    void steps(const Job& job, size_t j, size_t c, double at, Spot spot, const std::vector<std::string>& people, std::vector<size_t>& taken) {
        for (const std::string& id : lookup_.membersOf(job.instead, at)) {
            const auto person = personCalled(id);
            if (!person || std::ranges::contains(people, id) || std::ranges::contains(taken, *person) || isDead(*person, at) || isBusy(*person, at)) continue;
            taken.push_back(*person);
            const size_t before = out_.verdicts.size();
            judge(j, c, *person, at, spot);
            if (out_.verdicts.size() > before) out_.verdicts.back().steppedIn = true;
            return;
        }
    }

    const Task* taskOf(const PullSketch::Cast& cast, const Job& job, size_t person) const {
        const auto it = std::ranges::find_if(cast.tasks, [&](const Task& t) { return t.does == job.does && t.person == person; });
        return it == cast.tasks.end() ? nullptr : &*it;
    }

    std::optional<Wanted> frameOf(const Cast& cast, const Job& job) const {
        const double begins = lookup_.secondsOf(cast.at);
        std::optional<Wanted> best;
        for (const Move& move : plan_.moves) {
            if (move.who != std::vector<std::string>{job.id}) continue;
            // The one that is due with the job, when it has several
            const double after = lookup_.secondsOf(move.at) - begins, due = dueFor(plan_, job).seconds;
            if (!best || std::abs(after - due) < std::abs(best->after - due)) best = Wanted{&move, after};
        }
        return best;
    }

    // Nobody has a spot of their own where everyone stacks: anywhere in the circle will do
    bool inOneCircle(const Move& move) const {
        return move.shape == Shape::Stack && move.places.empty() && move.who.size() == 1 && does(move.who.front()) == Does::Everyone;
    }
    Does does(const std::string& id) const {
        const Job* job = jobCalled(plan_, id);
        return job ? job->does : Does::Other;
    }
    double closeTo(const Move& move) const {
        if (move.close > 0) return move.close;
        return inOneCircle(move) ? (std::max)(kCloseEnough, move.size) : kCloseEnough;
    }

    // Beside an enemy it goes with that one, wherever it was in the pull
    Spot spotOf(const Move& move, size_t one, size_t people, double at) const {
        Spot from;
        if (!move.to.unit.empty()) {
            from = sheet_.whereIs(move.to.unit, lookup_.secondsOf(move.at));
            const Enemy* enemy = enemyCalled(plan_, move.to.unit);
            const auto unit = !enemy ? sketch_.units.end() : std::ranges::find_if(sketch_.units, [&](const PullSketch::Unit& u) { return enemy->npc != 0 ? u.npc == enemy->npc : u.name == enemy->name; });
            if (unit != sketch_.units.end()) {
                if (const auto was = whereWas(unit->track, at)) from = here(*was);
            }
        }
        const Spot aside = inOneCircle(move) ? Spot{} : placeIn(move, one, people);
        return {from.east + move.to.spot.east + aside.east, from.north + move.to.spot.north + aside.north};
    }

    Spot here(Spot spot) const { return inPlan(plan_, sketch_, spot); }

    std::optional<Spot> where(size_t person, double t) const {
        const auto was = whereWas(sketch_.people[person].track, t);
        return was ? std::optional(here(*was)) : std::nullopt;
    }

    // Between two places the log gives, was there time to run there and back on the way?
    bool couldHaveBeen(const PullSketch::Track& track, double at, Spot planned, double close) const {
        const auto next = std::ranges::lower_bound(track, at, {}, &PullSketch::Point::t);
        const auto reaches = [&](const PullSketch::Point& p) { return apart(here(p.at), planned) - close <= kRun * std::abs(p.t - at); };
        return (next == track.begin() || reaches(*std::prev(next))) && (next == track.end() || reaches(*next));
    }

    std::optional<size_t> personCalled(const std::string& id) const {
        const Player* player = playerCalled(plan_, id);
        if (!player) return std::nullopt;
        // As somebody typed it: "anna", "Anna-Realm"
        const auto person = std::ranges::find_if(sketch_.people, [&](const PullSketch::Person& one) { return isCalled(one.name, player->name); });
        return person == sketch_.people.end() ? std::nullopt : std::optional(static_cast<size_t>(person - sketch_.people.begin()));
    }

    void judge(size_t job, size_t cast, size_t person, double at, Spot planned) {
        Verdict verdict{.job = job, .cast = cast, .person = person, .at = at, .planned = planned};
        if (at > sketch_.seconds) return;            // the pull was over
        const PullSketch::Person& who = sketch_.people[person];
        const Move& move = *frameOf(*castCalled(plan_, plan_.jobs[job].cast), plan_.jobs[job])->move;
        const double close = closeTo(move);
        // People run, and a log says where they are only now and then
        for (const double look : {0.0, -kLook, kLook}) {
            const auto then = where(person, at + look);
            if (then && (look == 0 || !verdict.was || apart(*then, planned) < verdict.away)) {
                verdict.was = then;
                verdict.away = apart(*then, planned);
            }
        }
        if (isDead(person, at)) verdict.is = Verdict::Is::Dead;
        else if (!verdict.was) verdict.is = Verdict::Is::Unknown;
        else if (verdict.away <= close) verdict.is = Verdict::Is::There;
        else {
            verdict.is = couldHaveBeen(who.track, at, planned, close) ? Verdict::Is::Unknown : Verdict::Is::Away;
            for (double late = kLook; verdict.is == Verdict::Is::Away && late <= kLate; late += kLook) {
                const auto then = where(person, at + late);
                if (!then || apart(*then, planned) > close) continue;
                verdict.is = late <= kOnTime ? Verdict::Is::There : Verdict::Is::Late;
                verdict.late = verdict.missed() ? late : 0;
            }
        }
        out_.verdicts.push_back(std::move(verdict));
    }

    const FightPlan& plan_;
    const PlanSheet& sheet_;
    const PullSketch& sketch_;
    PlanLookup lookup_;
    PlanCheck out_;
    struct Busy {
        size_t person;
        double from, to;
    };
    std::vector<Busy> busy_;
};

}  // namespace

NightCheck checkNight(const FightPlan& plan, const PlanSheet& sheet, const std::vector<PullSketch>& pulls) {
    using Key = std::tuple<std::string, uint32_t, Does, std::string>;
    struct Seen {
        Habit habit;
        std::set<size_t> judged, missed;
        std::map<size_t, size_t> jobs;
    };
    constexpr int kRaidful = 5;              // fewer can all be wrong
    std::map<Key, Seen> all;
    NightCheck night;
    for (size_t pull = 0; pull < pulls.size(); ++pull) {
        const PlanCheck check = checkPull(plan, sheet, pulls[pull]);
        std::map<size_t, std::pair<int, int>> casts;     // how many were away, of how many
        for (const Verdict& verdict : check.verdicts) {
            if (verdict.is != Verdict::Is::There && !verdict.missed()) continue;
            casts[verdict.cast].first += verdict.is == Verdict::Is::Away;
            ++casts[verdict.cast].second;
        }
        const auto elsewhere = [](const std::pair<int, int>& cast) { return cast.second >= kRaidful && cast.first * 2 > cast.second; };
        for (const auto& [cast, counts] : casts) night.elsewhere += elsewhere(counts);
        for (const Verdict& verdict : check.verdicts) {
            if ((verdict.is != Verdict::Is::There && !verdict.missed()) || elsewhere(casts[verdict.cast])) continue;
            const PullSketch::Person& person = pulls[pull].people[verdict.person];
            const Job& job = plan.jobs[verdict.job];
            Seen& seen = all[{person.name, castCalled(plan, job.cast)->spell, job.does, job.name}];
            seen.habit.person = person.name;
            seen.habit.spec = person.spec;
            seen.judged.insert(pull);
            if (!verdict.missed()) continue;
            seen.missed.insert(pull);
            ++seen.jobs[verdict.job];
            seen.habit.misses.push_back({pull, verdict});
        }
    }
    for (auto& [key, seen] : all) {
        if (seen.missed.size() < 2) continue;
        seen.habit.missedIn = seen.missed.size();
        seen.habit.judgedIn = seen.judged.size();
        seen.habit.job = std::ranges::max_element(seen.jobs, {}, &std::pair<const size_t, size_t>::second)->first;
        night.habits.push_back(std::move(seen.habit));
    }
    // Of as many, whoever had fewer chances
    std::ranges::stable_sort(night.habits, [](const Habit& a, const Habit& b) { return a.missedIn != b.missedIn ? a.missedIn > b.missedIn : a.judgedIn < b.judgedIn; });
    return night;
}

Spot inPlan(const FightPlan& plan, const PullSketch& sketch, Spot spot) {
    return {spot.east + plan.middleY - sketch.middleY, spot.north + sketch.middleX - plan.middleX};
}

std::vector<std::optional<size_t>> matchCasts(const FightPlan& plan, const PullSketch& sketch) {
    const PlanLookup lookup(plan);
    // Stages count only when both have them
    const bool staged = !plan.stages.empty() && !sketch.stages.empty();
    using Key = std::tuple<int, uint32_t, uint32_t>;
    const auto stageOf = [&](double t) {
        int stage = -1;
        for (const PullInfo::Stage& s : sketch.stages) stage += s.at <= t + 1e-6;
        return staged ? stage : 0;
    };
    // Its place among the pull's: by the number raid notes give it, or its name, or how many came before
    std::vector<int> stages;
    for (size_t i = 0; i < plan.stages.size(); ++i) {
        const FightStage& stage = plan.stages[i];
        // A boss may come back to a stage: the second time is after the first
        const auto from = sketch.stages.begin() + (stages.empty() ? 0 : (std::min)(stages.back() + 1, static_cast<int>(sketch.stages.size())));
        const auto it = std::find_if(from, sketch.stages.end(), [&](const PullInfo::Stage& s) { return stage.phase != 0 ? s.phase == stage.phase : s.name == stage.name; });
        stages.push_back(it != sketch.stages.end() ? static_cast<int>(it - sketch.stages.begin()) : (stages.empty() ? static_cast<int>(i) : stages.back() + 1));
    }
    std::map<Key, size_t> known;
    std::map<std::pair<int, uint32_t>, uint32_t> count;
    for (size_t c = 0; c < sketch.casts.size(); ++c) {
        const PullSketch::Cast& cast = sketch.casts[c];
        const int stage = stageOf(cast.at);
        known.try_emplace({stage, cast.ability.spell, ++count[{stage, cast.ability.spell}]}, c);
    }
    // Another difficulty may have another number for it
    const auto spellOf = [&](const Cast& cast) {
        const auto same = [&](const PullSketch::Cast& c) { return c.ability.spell == cast.spell; };
        if (std::ranges::any_of(sketch.casts, same)) return cast.spell;
        const auto named = std::ranges::find_if(sketch.casts, [&](const PullSketch::Cast& c) { return !cast.name.empty() && c.ability.name == cast.name; });
        return named == sketch.casts.end() ? cast.spell : named->ability.spell;
    };
    std::vector<size_t> order(plan.casts.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::ranges::stable_sort(order, {}, [&](size_t i) { return lookup.secondsOf(plan.casts[i].at); });
    count.clear();
    std::vector<std::optional<size_t>> match(plan.casts.size());
    for (const size_t i : order) {
        const Cast& cast = plan.casts[i];
        const int in = staged ? fight_plan::stageOf(plan, lookup.secondsOf(cast.at)) : 0, stage = staged ? (in < 0 ? 0 : stages[in]) : 0;
        const uint32_t spell = spellOf(cast);
        uint32_t& nth = count[{stage, spell}];
        nth = staged && cast.nth > 0 ? cast.nth : nth + 1;
        if (const auto it = known.find({stage, spell, nth}); it != known.end()) match[i] = it->second;
    }
    return match;
}

bool isCalled(std::string_view name, std::string_view other) {
    name = name.substr(0, name.find('-')), other = other.substr(0, other.find('-'));
    const auto plain = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return !name.empty() && std::ranges::equal(name, other, {}, plain, plain);
}

PlanCheck checkPull(const FightPlan& plan, const PlanSheet& sheet, const PullSketch& sketch) { return Checker(plan, sheet, sketch).run(); }

}  // namespace fight_plan

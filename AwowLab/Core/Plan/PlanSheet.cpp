#include "Core/Plan/PlanSheet.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/LocalizationManager.h"
#include "Core/SpecJobs.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <tuple>

namespace fight_plan {

namespace {

constexpr double kTogether = 1;          // seconds within which casts of a spell are one turn
constexpr double kGetsHere = 1;          // seconds, from another room
constexpr double kSoon = 3;              // seconds before its key frame that a job begins to matter
constexpr double kHolds = 5;             // seconds after it, when the key frame has no end
constexpr double kElsewhere = 4;         // yards between two places nobody can be in at once
constexpr double kRun = 7;               // yards a second

struct Own {
    const char* id;
    const char* title;
};
constexpr Own kOwn[] = {{"everyone", "progress.everyone"}, {"tanks", "common.tanks"}, {"healers", "common.healers"},
                        {"melee", "common.melee"}, {"ranged", "common.ranged"}};

}  // namespace

Role roleOf(uint16_t spec) {
    const spec_jobs::Spec* known = spec_jobs::find(spec);
    if (!known) return Role::Melee;
    if (known->job == spec_jobs::Job::Tank) return Role::Tank;
    if (known->job == spec_jobs::Job::Healer) return Role::Healer;
    return known->melee && known->wowClass != spec_jobs::kEvoker ? Role::Melee : Role::Ranged;
}

std::string groupTitle(const std::string& name) {
    for (const Own& own : kOwn) {
        if (name == own.id) return L(own.title);
    }
    if (name == kSides[0]) return L("planner.left");
    if (name == kSides[1]) return L("planner.right");
    std::string title = name;
    if (!title.empty() && title[0] >= 'a' && title[0] <= 'z') title[0] = static_cast<char>(title[0] - 'a' + 'A');
    return title;
}

PlanSheet::PlanSheet(const FightPlan& plan, const PlannedFight& fight, std::map<std::string, std::string> groups)
    : plan_(plan), says_(std::move(groups)), lookup_(plan), told_(fight.told), rests_(fight.rests) {
    for (size_t i = 0; i < plan.players.size(); ++i) players_[plan.players[i].id] = i;
    readTracks(fight);
    addCasts();
    addJobs();
    addRows(fight);
    addGroups();
    findTwoPlaces();
    findTooSoon();
    addSteps();
}

std::vector<size_t> PlanSheet::playersOf(const std::vector<std::string>& ids) const {
    std::vector<size_t> players;
    for (const std::string& id : ids) {
        if (const auto it = players_.find(id); it != players_.end()) players.push_back(it->second);
    }
    return players;
}

void PlanSheet::readTracks(const PlannedFight& fight) {
    std::unordered_map<std::string_view, std::vector<std::pair<double, Spot>>*> byGuid;
    for (const auto& [id, guid] : fight.guids) byGuid[guid] = &tracks_[id];
    for (const ActorEvent& e : fight.data->actorEvents) {
        const auto it = byGuid.find(e.source_guid);
        if (it == byGuid.end()) continue;
        // The way PlanFight writes them
        it->second->push_back({e.timestamp_ms / 1000.0, {plan_.middleY - e.y_loc, e.x_loc - plan_.middleX}});
    }
}

Spot PlanSheet::whereIs(const std::string& id, double seconds) const {
    const auto it = tracks_.find(id);
    if (it == tracks_.end() || it->second.empty()) return {};
    const auto& track = it->second;
    const auto after = std::ranges::upper_bound(track, seconds, {}, &std::pair<double, Spot>::first);
    if (after == track.begin()) return track.front().second;
    const auto& [t0, a] = *std::prev(after);
    if (after == track.end() || after->first <= t0) return a;
    const double part = (seconds - t0) / (after->first - t0);
    return {a.east + (after->second.east - a.east) * part, a.north + (after->second.north - a.north) * part};
}

Spot PlanSheet::where(const Place& place, double seconds) const {
    if (place.unit.empty()) return place.spot;
    const Spot at = whereIs(place.unit, seconds);
    return {at.east + place.spot.east, at.north + place.spot.north};
}

PlanSheet::Aimed PlanSheet::aimedAt(const Place& target, double seconds) const {
    std::optional<size_t> player;
    if (const auto known = players_.find(target.unit); known != players_.end()) player = known->second;
    const auto job = std::ranges::find(plan_.jobs, target.unit, &Job::id);
    if (target.unit.empty() || job == plan_.jobs.end()) return {where(target, seconds), player};
    const size_t index = static_cast<size_t>(job - plan_.jobs.begin());
    if (const std::vector<size_t>& people = jobs_[index].people; !people.empty()) return {whereIs(plan_.players[people.front()].id, seconds), people.front()};
    return {where(placeOf(index, seconds), seconds), std::nullopt};
}

bool PlanSheet::isThere(const std::string& id, double seconds) const {
    if (const auto enemy = std::ranges::find(plan_.enemies, id, &Enemy::id); enemy != plan_.enemies.end()) {
        if (seconds < lookup_.secondsOf(enemy->from) || (enemy->until && seconds >= lookup_.secondsOf(*enemy->until))) return false;
    }
    return std::ranges::none_of(plan_.deaths, [&](const Death& d) {
        return d.who == id && seconds >= lookup_.secondsOf(d.at) && (!d.back || seconds < lookup_.secondsOf(*d.back));
    });
}

std::pair<Spot, Spot> PlanSheet::ground(double seconds) const {
    Spot low{1e9, 1e9}, high{-1e9, -1e9};
    const auto add = [&](Spot at) {
        low = {(std::min)(low.east, at.east), (std::min)(low.north, at.north)};
        high = {(std::max)(high.east, at.east), (std::max)(high.north, at.north)};
    };
    const uint16_t room = roomAt(seconds);
    for (size_t i = 0; i < (std::max)(plan_.stages.size(), size_t(1)); ++i) {
        if (!plan_.stages.empty() && plan_.stages[i].room != room) continue;
        // Whoever comes from another room has a moment to get here
        const bool same = i == 0 || plan_.stages[i - 1].room == room;
        const double from = i == 0 ? 0 : lookup_.secondsOf(plan_.stages[i].at) + (same ? 0 : kGetsHere);
        const double to = i + 1 < plan_.stages.size() ? lookup_.secondsOf(plan_.stages[i + 1].at) : 1e9;
        for (const auto& [id, track] : tracks_) {
            if (isThere(id, from)) add(whereIs(id, from));
            for (const auto& [t, at] : track) {
                if (t >= from && t < to && isThere(id, t)) add(at);
            }
        }
    }
    if (low.east > high.east) return {};
    return {low, high};
}

uint16_t PlanSheet::roomAt(double seconds) const { return plan_.stages.empty() ? uint16_t(0) : plan_.stages[stageAt(seconds)].room; }

size_t PlanSheet::stageAt(double seconds) const {
    size_t stage = 0;
    for (size_t i = 0; i < plan_.stages.size(); ++i) {
        if (lookup_.secondsOf(plan_.stages[i].at) <= seconds + 1e-6) stage = i;
    }
    return stage;
}

void PlanSheet::addCasts() {
    std::unordered_map<uint32_t, std::string_view> names;
    for (const Cast& c : plan_.casts) {
        if (!c.name.empty()) names.try_emplace(c.spell, c.name);
    }
    for (const Cast& c : plan_.casts) {
        SheetCast cast{&c};
        const auto name = names.find(c.spell);
        cast.name = !c.name.empty() ? c.name : name != names.end() ? std::string(name->second) : std::string();
        cast.begins = lookup_.secondsOf(c.at);
        cast.lands = cast.begins + c.seconds;
        cast.ends = cast.lands + c.shows;
        std::vector<std::string> aims;
        for (const Place& target : c.targets) {
            if (!target.unit.empty()) aims.push_back(target.unit);
        }
        if (!aims.empty()) cast.people = playersOf(lookup_.membersOf(aims, cast.begins));
        casts_.push_back(std::move(cast));
    }
    std::ranges::stable_sort(casts_, {}, &SheetCast::begins);
    std::unordered_map<uint32_t, int> times, nth;
    for (const SheetCast& cast : casts_) ++times[cast.cast->spell];
    for (SheetCast& cast : casts_) {
        const uint32_t spell = cast.cast->spell;
        cast.title = times[spell] > 1 ? cast.name + " " + std::to_string(++nth[spell]) : cast.name;
    }
}

void PlanSheet::addJobs() {
    jobFrames_.resize(plan_.jobs.size());
    for (const Move& move : plan_.moves) {
        const double at = lookup_.secondsOf(move.at);
        for (const Job* job : lookup_.jobsOf(move.who, at)) {
            jobFrames_[job - plan_.jobs.data()].push_back({at, move.until ? std::optional(lookup_.secondsOf(*move.until)) : std::nullopt, &move});
        }
    }
    for (auto& frames : jobFrames_) std::ranges::stable_sort(frames, {}, &JobFrame::at);
    for (const Job& job : plan_.jobs) {
        const Cast* cast = lookup_.castCalled(job.cast);
        const double at = cast ? lookup_.secondsOf(cast->at) : 0;
        const std::vector<std::string> who = lookup_.membersOf({job.id}, at);
        SheetJob& made = jobs_.emplace_back(&job, 0, playersOf(who));
        made.placed = !jobFrames_[&job - plan_.jobs.data()].empty();
        if (who.empty()) continue;
        if (const auto enemy = std::ranges::find(plan_.enemies, who.front(), &Enemy::id); enemy != plan_.enemies.end()) made.enemy = enemy->name;
    }

    for (const SheetCast& cast : casts_) {
        std::vector<size_t> needs;
        for (size_t i = 0; i < jobs_.size(); ++i) {
            if (!cast.cast->id.empty() && jobs_[i].job->cast == cast.cast->id) needs.push_back(i);
        }
        if (needs.empty()) continue;
        auto ability = std::ranges::find(abilities_, cast.cast->spell, &SheetAbility::spell);
        if (ability == abilities_.end()) ability = abilities_.insert(ability, {cast.cast->spell, cast.name, {}});
        if (ability->turns.empty() || cast.begins - ability->turns.back().begins >= kTogether) {
            ability->turns.push_back({cast.begins, cast.lands, {}});
        }
        std::vector<size_t>& turn = ability->turns.back().jobs;
        turn.insert(turn.end(), needs.begin(), needs.end());
    }
    for (SheetAbility& ability : abilities_) {
        // A spell that brings several of a kind has them counted each time, also when it is only one for once
        std::map<std::pair<Does, std::string_view>, int> most;
        for (SheetTurn& turn : ability.turns) {
            std::map<std::pair<Does, std::string_view>, std::pair<size_t, int>> kinds;     // where it comes, and how many
            for (const size_t job : turn.jobs) {
                const std::pair kind(jobs_[job].job->does, std::string_view(jobs_[job].job->name));
                int& count = kinds.try_emplace(kind, kinds.size(), 0).first->second.second;
                jobs_[job].number = ++count;
                most[kind] = (std::max)(most[kind], count);
            }
            std::ranges::stable_sort(turn.jobs, {}, [&](size_t job) { return kinds.at({jobs_[job].job->does, jobs_[job].job->name}).first; });
        }
        for (const SheetTurn& turn : ability.turns) {
            for (const size_t job : turn.jobs) {
                if (most[{jobs_[job].job->does, jobs_[job].job->name}] < 2) jobs_[job].number = 0;
            }
        }
    }
}

std::vector<size_t> PlanSheet::alike(size_t index) const {
    const Job& job = *jobs_[index].job;
    const Cast* cast = lookup_.castCalled(job.cast);
    std::vector<size_t> found;
    for (size_t i = 0; i < jobs_.size(); ++i) {
        const Job& other = *jobs_[i].job;
        const Cast* its = lookup_.castCalled(other.cast);
        if (other.does == job.does && other.name == job.name && its && cast && its->spell == cast->spell) found.push_back(i);
    }
    return found;
}

std::string PlanSheet::whichOf(size_t index) const {
    const SheetJob& job = jobs_[index];
    std::string which = job.job->does == Does::Add && job.job->name.empty() ? job.enemy : job.job->name;
    if (job.number > 0) which += (which.empty() ? "" : " ") + std::to_string(job.number);
    return which;
}

std::string PlanSheet::titleIn(size_t index, const std::string& cast) const {
    const SheetJob& job = jobs_[index];
    std::string which = whichOf(index), title = cast;
    if (title.empty()) return groupTitle(which);
    switch (job.job->does) {
        case Does::Boss: return LF("planner.boss_for_fmt", job.enemy.empty() ? L("planner.the_boss") : job.enemy.c_str(), title.c_str());
        case Does::Everyone: return LF("planner.everyone_for_fmt", title.c_str());
        case Does::Knock: return LF("planner.knock_fmt", title.c_str());
        case Does::Add: return groupTitle(which);
        case Does::Bait: title = LF("planner.bait_fmt", title.c_str()); break;
        case Does::Soak: title = LF("planner.soak_fmt", title.c_str()); break;
        case Does::Linked: title = LF("planner.linked_fmt", title.c_str()); break;
        case Does::Kick: title = LF("planner.kick_fmt", title.c_str()); break;
        case Does::Debuff:
        case Does::Other: break;
    }
    return which.empty() ? title : title + ", " + which;
}

std::string PlanSheet::jobTitle(size_t index) const {
    std::string title;
    for (const SheetCast& cast : casts_) {
        if (cast.cast->id == jobs_[index].job->cast) title = cast.title;
    }
    // "Gold crystal 2 (Crystalline Sling 3)"
    if (hasOwnName(index)) return title.empty() ? rowTitle(index) : rowTitle(index) + " (" + title + ")";
    return titleIn(index, title);
}

bool PlanSheet::hasOwnName(size_t index) const {
    const Job& job = *jobs_[index].job;
    return !job.name.empty() && job.does != Does::Other && !isOnce(job.does);
}

std::string PlanSheet::rowTitle(size_t index) const {
    // A name of its own says enough: "Gold crystal 2"
    const SheetJob& job = jobs_[index];
    if (hasOwnName(index)) {
        return job.number > 0 ? kindTitle(index) + " " + std::to_string(job.number) : kindTitle(index);
    }
    const auto cast = std::ranges::find_if(casts_, [&](const SheetCast& c) { return c.cast->id == jobs_[index].job->cast; });
    return titleIn(index, cast == casts_.end() ? std::string() : cast->name);
}

std::string PlanSheet::kindTitle(size_t index) const {
    const SheetJob& job = jobs_[index];
    const std::string name = groupTitle(job.job->name);
    const auto with = [&](const char* kind) { return name.empty() ? std::string(kind) : name; };
    switch (job.job->does) {
        case Does::Debuff: return with(L("planner.kind_debuff"));
        case Does::Bait: return name.empty() ? L("planner.kind_bait") : LF("planner.bait_fmt", name.c_str());
        case Does::Soak: return name.empty() ? L("planner.kind_soak") : LF("planner.soak_fmt", name.c_str());
        case Does::Linked: return with(L("planner.kind_linked"));
        case Does::Boss: return L("planner.kind_boss");
        case Does::Add: return name.empty() ? job.enemy : name;
        case Does::Everyone: return L("planner.kind_everyone");
        case Does::Knock: return L("planner.kind_knock");
        case Does::Kick: return name.empty() ? L("planner.kind_kick") : LF("planner.kick_fmt", name.c_str());
        case Does::Other: break;
    }
    return name;
}

std::string PlanSheet::groupName(const std::string& name) const {
    return groupTitle(groupSays(name));
}

const std::string& PlanSheet::groupSays(const std::string& name) const {
    const auto it = says_.find(name);
    return it == says_.end() ? name : it->second;
}

std::string PlanSheet::titleOf(const std::vector<std::string>& who) const {
    constexpr size_t kMostNames = 3;
    if (who.size() > kMostNames) return LF("planner.players_fmt", static_cast<int>(who.size()));
    std::string title;
    for (const std::string& name : who) {
        if (!title.empty()) title += ", ";
        if (const auto player = players_.find(name); player != players_.end()) {
            title += plan_.players[player->second].name;
        } else if (const auto enemy = std::ranges::find(plan_.enemies, name, &Enemy::id); enemy != plan_.enemies.end()) {
            title += enemy->name;
        } else if (const Job* job = lookup_.jobCalled(name)) {
            title += jobTitle(job - plan_.jobs.data());
        } else {
            title += groupName(name);
        }
    }
    return title;
}

void PlanSheet::addRows(const PlannedFight& fight) {
    // Enemies, everyone, then each role with its players under it, the plan's own groups by name, and the rest as it comes
    const auto placeIn = [&](const std::vector<std::string>& who) -> std::pair<int, std::string> {
        const std::string& name = who.front();
        if (who.size() == 1) {
            if (std::ranges::contains(plan_.enemies, name, &Enemy::id)) return {0, {}};
            for (int i = 0; i < static_cast<int>(std::size(kOwn)); ++i) {
                if (name == kOwn[i].id) return {1 + 2 * i, {}};
            }
            if (const auto player = players_.find(name); player != players_.end()) {
                return {4 + 2 * static_cast<int>(roleOf(plan_.players[player->second].spec)), {}};
            }
            if (!lookup_.jobCalled(name)) return {20, name};
        }
        return {21, {}};
    };
    struct Placed {
        int group;
        std::string name;
        size_t first;
        SheetRow row;
        // Jobs of one spell stay together, and among them those of a kind by their numbers
        size_t kind = 0;
        int number = 0;
    };
    std::vector<Placed> placed;
    std::map<std::string, size_t> firstOf;
    std::map<std::string, size_t> rowOf;
    for (size_t m = 0; m < plan_.moves.size(); ++m) {
        const Move& move = plan_.moves[m];
        // The same job of each cast of a spell shares a row, and so do two orders for the same names
        std::string key;
        const Job* job = move.who.size() == 1 ? lookup_.jobCalled(move.who.front()) : nullptr;
        if (job) {
            const Cast* cast = lookup_.castCalled(job->cast);
            const int number = jobs_[job - plan_.jobs.data()].number;
            key = "job/" + std::to_string(cast ? cast->spell : 0) + "/" + std::string(nameOf(job->does)) + "/" + std::to_string(number) + "/" + job->name;
        } else {
            for (const std::string& name : move.who) key += name + "/";
        }
        const auto [it, isNew] = rowOf.try_emplace(key, placed.size());
        if (isNew) {
            const auto [group, name] = placeIn(move.who);
            const bool under = move.who.size() == 1 && players_.contains(move.who.front());
            size_t first = m;
            if (under) first = players_.at(move.who.front());
            if (group == 0) first = std::ranges::find(plan_.enemies, move.who.front(), &Enemy::id) - plan_.enemies.begin();
            placed.push_back({group, name, first, {titleOf(move.who), under, {}}});
            // For all of the spell's casts, so without the number of one
            if (job) placed.back().row.name = rowTitle(job - plan_.jobs.data());
            placed.back().kind = first;
            if (job && job->does != Does::Other) {
                const Cast* cast = lookup_.castCalled(job->cast);
                const std::string spell = std::to_string(cast ? cast->spell : 0);
                placed.back().first = firstOf.try_emplace(spell, m).first->second;
                placed.back().kind = firstOf.try_emplace(spell + "/" + std::string(nameOf(job->does)) + "/" + job->name, m).first->second;
                placed.back().number = jobs_[job - plan_.jobs.data()].number;
            }
        }
        SheetFrame frame{m, lookup_.secondsOf(move.at), fight.walks[m]};
        if (move.until) frame.until = lookup_.secondsOf(*move.until);
        frame.people = playersOf(lookup_.membersOf(move.who, frame.at));
        if (frame.at > 0.05) stops_.push_back((std::max)(frame.walk.there, frame.at));
        placed[it->second].row.frames.push_back(std::move(frame));
    }
    std::ranges::stable_sort(placed, [](const Placed& a, const Placed& b) {
        return std::tie(a.group, a.name, a.first, a.kind, a.number) < std::tie(b.group, b.name, b.first, b.kind, b.number);
    });
    for (Placed& p : placed) {
        std::ranges::stable_sort(p.row.frames, {}, &SheetFrame::at);
        rows_.push_back(std::move(p.row));
    }
    std::ranges::sort(stops_);
    frames_.resize(plan_.moves.size());
    for (size_t row = 0; row < rows_.size(); ++row) {
        for (size_t i = 0; i < rows_[row].frames.size(); ++i) frames_[rows_[row].frames[i].move] = {row, i};
    }
}

const SheetFrame& PlanSheet::frame(size_t move) const {
    const auto [row, place] = frames_[move];
    return rows_[row].frames[place];
}

void PlanSheet::addGroups() {
    const auto add = [&](const Groups& groups, double from) {
        for (const auto& [name, ids] : groups) {
            SheetGroup group{name, groupName(name), from, playersOf(lookup_.membersOf({name}, from))};
            if (!group.people.empty()) groups_.push_back(std::move(group));
        }
    };
    add(plan_.groups, 0);
    for (const FightStage& stage : plan_.stages) add(stage.groups, lookup_.secondsOf(stage.at));
    std::ranges::stable_sort(groups_, [](const SheetGroup& a, const SheetGroup& b) { return std::tie(a.name, a.from) < std::tie(b.name, b.from); });
}

const PlanSheet::JobFrame* PlanSheet::frameOf(size_t job, double seconds) const {
    const std::vector<JobFrame>& frames = jobFrames_[job];
    const JobFrame* best = nullptr;
    for (const JobFrame& frame : frames) {
        if (!best || (seconds >= frame.at - kSoon && (!frame.until || seconds < *frame.until))) best = &frame;
    }
    return best;
}

bool PlanSheet::jobOn(size_t job, double seconds) const {
    for (const SheetCast& cast : casts_) {
        if (cast.cast->id == jobs_[job].job->cast && seconds >= cast.begins && seconds < cast.ends + 0.5) return true;
    }
    const JobFrame* frame = frameOf(job, seconds);
    return frame && seconds >= frame->at - kSoon && seconds < frame->until.value_or(frame->at + kHolds);
}

Place PlanSheet::placeOf(size_t job, double seconds) const {
    if (const JobFrame* frame = frameOf(job, seconds)) return frame->move->to;
    // Beside the caster, as PlanFight has it
    const Cast* cast = lookup_.castCalled(jobs_[job].job->cast);
    if (!cast) return {};
    double before = 0;
    for (size_t i = 0; i < job; ++i) before += jobs_[i].job->cast == jobs_[job].job->cast;
    return {cast->by, {10 + 5 * before, -10}};
}

std::vector<size_t> PlanSheet::busy(double seconds) const {
    std::vector<size_t> players;
    for (const SheetRow& row : rows_) {
        for (const SheetFrame& frame : row.frames) {
            if (!frame.until || seconds < frame.walk.leaves || seconds >= *frame.until) continue;
            players.insert(players.end(), frame.people.begin(), frame.people.end());
        }
    }
    std::ranges::sort(players);
    const auto [first, last] = std::ranges::unique(players);
    players.erase(first, last);
    return players;
}

const std::vector<std::pair<double, double>>& PlanSheet::restsOf(std::string_view id) const {
    static const std::vector<std::pair<double, double>> none;
    const auto it = rests_.find(id);
    return it != rests_.end() ? it->second : none;
}

bool PlanSheet::rests(std::string_view id, double seconds) const {
    return std::ranges::any_of(restsOf(id), [&](const auto& span) { return seconds >= span.first && seconds < span.second; });
}

std::optional<size_t> PlanSheet::doing(std::string_view id, double seconds) const {
    if (rests(id, seconds)) return std::nullopt;
    const auto it = told_.find(id);
    if (it == told_.end()) return std::nullopt;
    const Told* now = countsAt(it->second, seconds, std::identity{});
    return now ? std::optional(now->move) : std::nullopt;
}

std::vector<size_t> PlanSheet::alsoHas(size_t player, size_t job) const {
    std::vector<size_t> others;
    const auto [from, to] = jobSpans_[job];
    for (size_t other = 0; other < jobs_.size(); ++other) {
        if (other == job || !std::ranges::contains(jobs_[other].people, player)) continue;
        if (jobSpans_[other].first < to - 0.01 && jobSpans_[other].second > from + 0.01) others.push_back(other);
    }
    return others;
}

void PlanSheet::findTwoPlaces() {
    for (size_t job = 0; job < jobs_.size(); ++job) {
        std::pair<double, double> span{1e9, -1e9};
        for (const SheetCast& cast : casts_) {
            if (cast.cast->id == jobs_[job].job->cast) span = {cast.begins, cast.ends};
        }
        for (const JobFrame& frame : jobFrames_[job]) {
            span.first = (std::min)(span.first, frame.at);
            span.second = (std::max)(span.second, frame.until.value_or(span.second));
        }
        jobSpans_.push_back(span);
    }
    for (size_t a = 0; a < jobs_.size(); ++a) {
        const auto [aFrom, aTo] = jobSpans_[a];
        const JobFrame* one = frameOf(a, aFrom + kSoon);
        if (!one || jobs_[a].people.empty() || one->move->thrown > 0) continue;     // a knock asks nobody
        for (size_t b = a + 1; b < jobs_.size(); ++b) {
            const auto shared = std::ranges::find_if(jobs_[a].people, [&](size_t p) { return std::ranges::contains(jobs_[b].people, p); });
            if (shared == jobs_[a].people.end()) continue;
            const auto [bFrom, bTo] = jobSpans_[b];
            if (aFrom >= bTo - 0.01 || bFrom >= aTo - 0.01) continue;
            const JobFrame* other = frameOf(b, bFrom + kSoon);
            if (!other || other->move == one->move || other->move->thrown > 0) continue;
            const Spot x = where(one->move->to, one->at), y = where(other->move->to, other->at);
            // Done with one, there may be time to walk to the other. In a pull that is as soon as it went off.
            const JobFrame &first = one->at <= other->at ? *one : *other, &then = one->at <= other->at ? *other : *one;
            const double leaves = first.move->rough ? first.at : (std::max)(first.at, first.until.value_or(first.at));
            if (std::hypot(x.east - y.east, x.north - y.north) <= kElsewhere + kRun * (std::max)(0.0, then.at - leaves)) continue;
            for (const auto& [mine, theirs] : {std::pair(a, b), std::pair(b, a)}) {
                if (jobs_[mine].twoPlaces) continue;
                jobs_[mine].twoPlaces = true;
                jobs_[mine].clashPlayer = *shared;
                jobs_[mine].clashJob = theirs;
            }
        }
    }
}

// The same thing twice, with too little time between
void PlanSheet::findTooSoon() {
    for (size_t job = 0; job < jobs_.size(); ++job) {
        if (jobs_[job].job->rest <= 0 || jobs_[job].people.empty()) continue;
        const double at = secondsOf(plan_, dueFor(plan_, *jobs_[job].job));
        double last = -1e9;
        for (const size_t other : alike(job)) {
            const double before = secondsOf(plan_, dueFor(plan_, *jobs_[other].job));
            if (other == job || before >= at - 0.01 || at - before >= jobs_[job].job->rest - 0.01 || before <= last) continue;
            const auto shared = std::ranges::find_if(jobs_[job].people, [&](size_t p) { return std::ranges::contains(jobs_[other].people, p); });
            if (shared == jobs_[job].people.end()) continue;
            last = before;
            jobs_[job].tooSoon = other;
            jobs_[job].tiredPlayer = *shared;
        }
    }
}

std::vector<Part> PlanSheet::partsOf(size_t player) const {
    std::vector<Part> parts;
    std::vector<const Move*> told;
    for (const SheetRow& row : rows_) {
        for (const SheetFrame& frame : row.frames) {
            if (!std::ranges::contains(frame.people, player)) continue;
            told.push_back(&plan_.moves[frame.move]);
            if (frame.at <= 0.05) continue;
            parts.push_back({(std::max)(frame.walk.there, frame.at), frame.walk.leaves, frame.until.value_or((std::max)(frame.walk.there, frame.at) + 1), row.name});
        }
    }
    // Jobs no key frame says where to do
    for (size_t j = 0; j < jobs_.size(); ++j) {
        if (!std::ranges::contains(jobs_[j].people, player)) continue;
        if (std::ranges::any_of(jobFrames_[j], [&](const JobFrame& f) { return std::ranges::contains(told, f.move); })) continue;
        for (const SheetCast& cast : casts_) {
            if (cast.cast->id == jobs_[j].job->cast) parts.push_back({cast.lands, cast.begins, (std::max)(cast.ends, cast.lands + 1), jobTitle(j)});
        }
    }
    std::ranges::stable_sort(parts, {}, &Part::at);
    return parts;
}

std::optional<double> hopTo(const std::vector<double>& stops, double seconds, int way) {
    if (stops.empty()) return std::nullopt;
    constexpr double kAtIt = 0.05;
    if (way > 0) {
        const auto next = std::ranges::find_if(stops, [&](double s) { return s > seconds + kAtIt; });
        return next != stops.end() ? *next : stops.front();
    }
    const auto last = std::ranges::find_last_if(stops, [&](double s) { return s < seconds - kAtIt; });
    return last.empty() ? stops.back() : last.front();
}

std::vector<int> stacked(const std::vector<std::pair<float, float>>& spans, float gap, int most) {
    std::vector<int> rows;
    std::vector<float> ends;
    for (const auto& [from, to] : spans) {
        auto free = std::ranges::find_if(ends, [&](float end) { return from >= end + gap; });
        if (free == ends.end()) {
            free = static_cast<int>(ends.size()) < most ? ends.insert(ends.end(), to) : std::ranges::min_element(ends);
        }
        *free = to;
        rows.push_back(static_cast<int>(free - ends.begin()));
    }
    return rows;
}

}  // namespace fight_plan

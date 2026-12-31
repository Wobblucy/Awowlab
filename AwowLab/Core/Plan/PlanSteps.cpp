// A plan the way somebody builds it: what the boss does one after the other, and what is done about each of them
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <utility>

namespace fight_plan {

namespace {

constexpr double kTogether = 1;          // seconds within which casts of a spell, or people who only move, are one step

}  // namespace

bool hasSpot(Does does) { return does != Does::Other && does != Does::Knock && does != Does::Kick; }

void PlanSheet::addSteps() {
    std::unordered_map<std::string_view, size_t> stepOfCast;
    std::unordered_map<uint32_t, size_t> latest;             // step of each spell
    for (size_t i = 0; i < casts_.size(); ++i) {
        const Cast& cast = *casts_[i].cast;
        const auto last = latest.find(cast.spell);
        size_t step = steps_.size();
        if (last != latest.end() && casts_[i].begins - steps_[last->second].at < kTogether) {
            step = last->second;
        } else {
            steps_.push_back({cast.id, {}, casts_[i].begins});
        }
        steps_[step].casts.push_back(i);
        latest[cast.spell] = step;
        if (!cast.id.empty()) stepOfCast[cast.id] = step;
    }
    // Those of a kind are next to each other, in the order the kinds come
    for (size_t i = 0; i < jobs_.size(); ++i) {
        const Job& job = *jobs_[i].job;
        const auto step = stepOfCast.find(job.cast);
        if (step == stepOfCast.end()) continue;
        auto& kinds = steps_[step->second].jobs;
        const auto kind = std::ranges::find_if(kinds, [&](const std::vector<size_t>& jobs) {
            const Job& first = *jobs_[jobs.front()].job;
            return first.does == job.does && first.name == job.name;
        });
        if (kind != kinds.end()) kind->push_back(i);
        else kinds.push_back({i});
    }
    // Key frames of people who have no job, by time
    std::vector<size_t> loose;
    for (size_t i = 0; i < plan_.moves.size(); ++i) {
        const Move& move = plan_.moves[i];
        if (std::ranges::any_of(move.who, [&](const std::string& who) { return lookup_.jobCalled(who) != nullptr; })) continue;
        if (const auto step = stepOfCast.find(move.at.cast); step != stepOfCast.end()) steps_[step->second].moves.push_back(i);
        else loose.push_back(i);
    }
    const auto when = [&](size_t move) { return lookup_.secondsOf(plan_.moves[move].at); };
    std::ranges::stable_sort(loose, {}, when);
    const size_t casts = steps_.size();
    for (const size_t move : loose) {
        if (steps_.size() == casts || when(move) - steps_.back().at >= kTogether) {
            steps_.push_back({"move" + std::to_string(plan_.moves[move].number), {}, when(move)});
        }
        steps_.back().moves.push_back(move);
    }

    for (Step& step : steps_) {
        const bool nothing = step.jobs.empty() && step.moves.empty();
        const bool ignored = !step.casts.empty() && std::ranges::all_of(step.casts, [&](size_t cast) { return casts_[cast].cast->ignored; });
        bool open = nothing, rough = false;
        const auto isLate = [&](size_t move) { return frame(move).walk.late; };
        for (const std::vector<size_t>& kind : step.jobs) {
            for (const size_t job : kind) {
                const Does does = jobs_[job].job->does;
                open = open || (hasSpot(does) && !jobs_[job].placed && !ignored) || (jobs_[job].people.empty() && jobs_[job].enemy.empty());
                rough = rough || std::ranges::any_of(jobFrames_[job], [](const JobFrame& frame) { return frame.move->rough; });
                step.late = step.late || std::ranges::any_of(jobFrames_[job], [&](const JobFrame& one) { return isLate(static_cast<size_t>(one.move - plan_.moves.data())); });
            }
        }
        for (const size_t move : step.moves) {
            rough = rough || plan_.moves[move].rough;
            step.late = step.late || isLate(move);
        }
        step.state = ignored && nothing ? Step::State::Ignored : open ? Step::State::Open : rough ? Step::State::Rough : Step::State::Done;
    }
    // Who only moves does so before the boss casts something at the same time
    std::ranges::stable_sort(steps_, [](const Step& a, const Step& b) { return a.at < b.at || (a.at == b.at && a.casts.empty() && !b.casts.empty()); });
}

std::optional<size_t> PlanSheet::turnOf(const SheetAbility& ability, const std::string& cast) const {
    for (size_t i = 0; i < ability.turns.size(); ++i) {
        if (std::ranges::any_of(ability.turns[i].jobs, [&](size_t job) { return jobs_[job].job->cast == cast; })) return i;
    }
    return std::nullopt;
}

std::optional<size_t> PlanSheet::stepOf(const Picked& picked, double seconds) const {
    const auto among = [&](auto holds) -> std::optional<size_t> {
        const auto it = std::ranges::find_if(steps_, holds);
        return it == steps_.end() ? std::nullopt : std::optional(static_cast<size_t>(it - steps_.begin()));
    };
    if (picked.kind == Picked::Kind::Cast) {
        return among([&](const Step& step) { return std::ranges::any_of(step.casts, [&](size_t cast) { return casts_[cast].cast->id == picked.who.front(); }); });
    }
    if (picked.kind != Picked::Kind::People) return std::nullopt;
    if (const Job* job = picked.who.empty() ? nullptr : lookup_.jobCalled(picked.who.front())) return stepOf(Picked::cast(job->cast), seconds);
    const auto frame = frameAt(plan_, *this, picked.who, seconds);
    if (!frame) return std::nullopt;
    return among([&](const Step& step) { return std::ranges::contains(step.moves, *frame); });
}

// ---- Changing one ---------------------------------------------------------------------------------------------------

const std::string& noteOf(const FightPlan& plan, const PlanSheet& sheet, const Step& step) {
    static const std::string kNone;
    for (const size_t cast : step.casts) {
        if (const std::string& note = sheet.casts()[cast].cast->note; !note.empty()) return note;
    }
    if (!step.casts.empty()) return kNone;
    for (const size_t move : step.moves) {
        if (!plan.moves[move].note.empty()) return plan.moves[move].note;
    }
    return kNone;
}

void setNote(FightPlan& plan, const PlanSheet& sheet, const Step& step, std::string note) {
    // As much of it as a file may have, and no half letters
    if (note.size() > kLongestNote) {
        size_t end = kLongestNote;
        while (end > 0 && (static_cast<unsigned char>(note[end]) & 0xC0) == 0x80) --end;
        note.resize(end);
    }
    for (const size_t cast : step.casts) {
        const auto one = std::ranges::find(plan.casts, sheet.casts()[cast].cast->id, &Cast::id);
        if (one != plan.casts.end()) one->note = std::exchange(note, {});
    }
    if (!step.casts.empty()) return;
    for (const size_t move : step.moves) plan.moves[move].note = std::exchange(note, {});
}

void ignoreCast(FightPlan& plan, const std::string& id, bool ignored, bool everyTime) {
    const Cast* cast = castCalled(plan, id);
    if (!cast) return;
    const uint32_t spell = cast->spell;
    for (Cast& one : plan.casts) {
        if (one.id == id || (everyTime && one.spell == spell)) one.ignored = ignored;
    }
}

std::string oneMore(FightPlan& plan, const std::string& id) {
    const Job* like = jobCalled(plan, id);
    if (!like) return {};
    Job job = *like;
    job.instead.clear();
    const std::string made = addJob(plan, job.cast, job, {});
    if (!job.whoever.empty()) giveToWhoever(plan, made, job.whoever);
    return made;
}

void lookedAt(FightPlan& plan, const PlanSheet& sheet, const Step& step) {
    Names jobs;
    for (const std::vector<size_t>& kind : step.jobs) {
        for (const size_t job : kind) jobs.push_back(sheet.jobs()[job].job->id);
    }
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        Move& move = plan.moves[i];
        if (std::ranges::contains(step.moves, i) || std::ranges::any_of(move.who, [&](const std::string& who) { return std::ranges::contains(jobs, who); })) move.rough = false;
    }
}

void lookedAtAll(FightPlan& plan, const PlanSheet& sheet, uint32_t spell) {
    for (const Step& step : sheet.steps()) {
        if (spell == 0 || (!step.casts.empty() && sheet.casts()[step.casts.front()].cast->spell == spell)) lookedAt(plan, sheet, step);
    }
}

const Cast* lastTime(const FightPlan& plan, const std::string& id) {
    const PlanLookup lookup(plan);
    const Cast* cast = lookup.castCalled(id);
    if (!cast) return nullptr;
    const double at = lookup.secondsOf(cast->at);
    const Cast* last = nullptr;
    double when = -std::numeric_limits<double>::infinity();
    for (const Cast& one : plan.casts) {
        const double then = lookup.secondsOf(one.at);
        if (one.spell != cast->spell || one.id.empty() || then > at - kTogether || then <= when) continue;
        last = &one;
        when = then;
    }
    if (!last) return nullptr;
    // Of several at once the second is like the second
    const auto atOnce = [&](double moment) {
        std::vector<const Cast*> group;
        for (const Cast& one : plan.casts) {
            if (one.spell == cast->spell && !one.id.empty() && std::abs(lookup.secondsOf(one.at) - moment) < kTogether) group.push_back(&one);
        }
        return group;
    };
    const std::vector<const Cast*> now = atOnce(at), before = atOnce(when);
    const auto nth = static_cast<size_t>(std::ranges::find(now, cast) - now.begin());
    return nth < before.size() ? before[nth] : last;
}

void sendTo(FightPlan& plan, const PlanSheet& sheet, const Names& who, const Moment& at, Spot spot) {
    const Spot there{tenth(spot.east), tenth(spot.north)};
    // Whoever has a job goes where its first key frame says
    const Job* job = onlyJob(plan, who);
    if (job) {
        if (const auto frame = std::ranges::find(plan.moves, who, &Move::who); frame != plan.moves.end()) {
            frame->to = {{}, there};
            frame->rough = false;
            return;
        }
    }
    const double t = (std::max)(0.0, secondsOf(plan, job ? dueFor(plan, *job) : at));
    const size_t before = plan.moves.size(), frame = frameFor(plan, sheet, who, t);
    // They come together from wherever they were around the boss. Healers and ranged keep apart by themselves.
    const bool loose = who == Names{"healers"} || who == Names{"ranged"};
    if (const Names ids = membersOf(plan, who, t); plan.moves.size() > before && !loose && ids.size() > 1 &&
        std::ranges::any_of(ids, [&](const std::string& id) { return sheet.rests(id, t + 1e-4); })) {
        setShape(plan.moves[frame], Shape::Stack, ids.size());
    }
    if (plan.moves.size() > before && !at.cast.empty() && !job) {
        setMoveTime(plan, frame, at);
        const Cast* cast = castCalled(plan, at.cast);
        if (cast && !plan.between.empty() && !enemyCalled(plan, who.front())) {
            plan.moves[frame].until = Moment{cast->id, tenth((std::max)(cast->seconds + cast->shows, at.seconds + 1))};
        }
    }
    plan.moves[frame].to = {{}, there};
    plan.moves[frame].rough = false;
}

void sendTogether(FightPlan& plan, const PlanSheet& sheet, const Names& jobs, Spot spot) {
    const Move stack{.shape = Shape::Stack, .size = usualSize(Shape::Stack)};
    for (size_t i = 0; i < jobs.size(); ++i) {
        const Spot own = placeIn(stack, i, jobs.size());
        sendTo(plan, sheet, {jobs[i]}, {}, {spot.east + own.east, spot.north + own.north});
    }
}

}  // namespace fight_plan

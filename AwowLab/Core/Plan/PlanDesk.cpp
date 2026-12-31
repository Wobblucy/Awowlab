#include "Core/Plan/PlanDesk.h"

#include <algorithm>
#include <utility>

namespace fight_plan {

namespace {

constexpr size_t kMostSteps = 200;

// A key frame from a pull is no longer rough once somebody has put its people somewhere
void settle(FightPlan& plan, const FightPlan& before) {
    for (Move& move : plan.moves) {
        if (!move.rough) continue;
        const auto was = std::ranges::find(before.moves, move.number, &Move::number);
        if (was == before.moves.end()) continue;
        move.rough = move.to == was->to && move.shape == was->shape && move.size == was->size && move.turn == was->turn && move.thrown == was->thrown && move.places == was->places;
    }
}

}  // namespace

PlanDesk::PlanDesk(FightPlan plan) {
    nameCasts(plan);
    now_ = versionOf(std::move(plan));
}

std::shared_ptr<PlanDesk::Version> PlanDesk::versionOf(FightPlan plan) {
    auto version = std::make_shared<Version>();
    version->plan = std::move(plan);
    version->fight = playPlan(version->plan);
    version->sheet = std::make_unique<PlanSheet>(version->plan, version->fight);
    return version;
}

std::shared_ptr<PlanDesk::Version> PlanDesk::edited(const Edit& edit, const Version& from) {
    refusal_.clear();
    FightPlan plan = from.plan;
    edit(plan);
    settle(plan, from.plan);
    nameCasts(plan);
    tidy(plan);
    if (plan == from.plan) return nullptr;
    // What will be in the file is what counts
    auto read = readPlan(writePlan(plan));
    if (!read) {
        refusal_ = std::move(read.error());
        return nullptr;
    }
    return versionOf(std::move(*read));
}

void PlanDesk::remember(Step step, bool more) {
    if (!more || undo_.empty() || undo_.back().what != step.what) undo_.push_back(std::move(step));
    if (undo_.size() > kMostSteps) undo_.pop_front();
    redo_.clear();
    ++revision_;
}

bool PlanDesk::change(Did what, double t, const Edit& edit, bool more) {
    cancel();
    const Picked was = picked;
    std::shared_ptr<Version> next = edited([&](FightPlan& plan) {
        edit(plan);
        pickWithinReach(plan, now_->plan, *now_->sheet);
    }, *now_);
    if (!next) {
        picked = was;
        return false;
    }
    remember({what, t, was, now_->plan}, more);
    now_ = std::move(next);
    forgetPicked();
    return true;
}

void PlanDesk::begin(Did what, double t) {
    cancel();
    open_ = Open{what, t, picked, now_};
}

bool PlanDesk::attempt(const Edit& edit) {
    if (!open_) return false;
    std::shared_ptr<Version> next = edited(edit, *open_->from);
    if (!next && !refusal_.empty()) return false;
    now_ = next ? std::move(next) : open_->from;
    return true;
}

bool PlanDesk::finish() {
    if (!open_) return false;
    const Open done = std::move(*open_);
    open_.reset();
    if (now_ == done.from) return false;
    remember({done.what, done.t, done.picked, done.from->plan});
    forgetPicked();
    return true;
}

void PlanDesk::cancel() {
    if (!open_) return;
    now_ = open_->from;
    picked = open_->picked;
    open_.reset();
}

std::optional<double> PlanDesk::swap(std::deque<Step>& from, std::deque<Step>& to) {
    cancel();
    if (from.empty()) return std::nullopt;
    Step step = std::move(from.back());
    from.pop_back();
    to.push_back({step.what, step.t, picked, now_->plan});
    now_ = versionOf(std::move(step.plan));
    picked = std::move(step.picked);
    ++revision_;
    return (std::min)(step.t, now_->plan.seconds);
}

std::optional<double> PlanDesk::undo() { return swap(undo_, redo_); }
std::optional<double> PlanDesk::redo() { return swap(redo_, undo_); }

void PlanDesk::replace(FightPlan plan, double t) {
    cancel();
    nameCasts(plan);
    if (plan == now_->plan) return;
    remember({Did::File, t, picked, now_->plan});
    now_ = versionOf(std::move(plan));
    forgetPicked();
}

// Nothing stays picked that isn't there any more
void PlanDesk::forgetPicked() {
    const FightPlan& plan = now_->plan;
    if (picked.kind == Picked::Kind::Cast && !castCalled(plan, picked.who.front())) picked = {};
    if (picked.kind == Picked::Kind::Death && !std::ranges::contains(plan.deaths, picked.who.front(), &Death::who)) picked = {};
    if (picked.kind == Picked::Kind::Marker && picked.markerIndex() >= plan.markers.size()) picked = {};
    if (picked.kind != Picked::Kind::People) return;
    const Names groups = groupsOf(plan);
    std::erase_if(picked.who, [&](const std::string& name) {
        return !std::ranges::contains(ownGroups(), name) && !std::ranges::contains(groups, name) && !playerCalled(plan, name) &&
               !enemyCalled(plan, name) && !jobCalled(plan, name);
    });
    if (picked.who.empty()) picked = {};
}

}  // namespace fight_plan

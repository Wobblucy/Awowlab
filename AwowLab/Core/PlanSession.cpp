#include "Core/PlanSession.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanCrowds.h"
#include "Core/CurrentEncounter.h"
#include "Core/ErrorLogger.h"
#include "Core/SessionFilm.h"
#include "Core/LocalizationManager.h"
#include "Core/Utils/FileNameUtils.h"
#include "UIManager/include/Core/UIManager.h"
#include "UIManager/include/AbilityPreview/NoteEffects.h"
#include "UIManager/include/Camera/Camera3D.h"
#include "UIManager/include/Planner/PlanMarks.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "AwlUI/Layout.h"
#include "Database/EventTypes.h"

#include <cmath>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr double kSaveAfter = 0.5;       // seconds without another change
constexpr double kTryAgain = 5;

// Another room, or another boss in it, is a new pull to the replay
bool samePlace(const fight_plan::FightPlan& a, const fight_plan::FightPlan& b) {
    return a.encounter == b.encounter && a.encounterName == b.encounterName && a.map == b.map && a.middleX == b.middleX && a.middleY == b.middleY;
}

// Everything the view writes that comes from the plan
std::vector<std::string> textsOf(const fight_plan::FightPlan& plan) {
    std::vector<std::string> texts{plan.name, plan.encounterName};
    for (const auto& player : plan.players) texts.push_back(player.name);
    for (const auto& enemy : plan.enemies) texts.push_back(enemy.name);
    for (const auto& cast : plan.casts) texts.push_back(cast.name);
    for (const auto& job : plan.jobs) texts.push_back(job.name);
    for (const auto& stage : plan.stages) texts.push_back(stage.name);
    for (const auto& [name, who] : plan.groups) texts.push_back(name);
    return texts;
}

void chooseBodies(UIManager& ui, const fight_plan::PlannedFight& fight) {
    ability_preview::NoteEffects* art = ui.enemyArt();
    if (!art) return;
    ability_preview::NoteEffects::ChosenBodies chosen;
    for (const auto& [guid, bodies] : fight.bodies) {
        for (const fight_plan::ChosenBody& one : bodies) chosen[guid].push_back({one.fromMs, one.body, one.size});
    }
    art->setChosen(std::move(chosen));
}

}  // namespace

PlanSession::PlanSession(UIManager& ui, std::filesystem::path file, bool fresh, fight_plan::NameBook& names)
    : ui_(ui), names_(names), file_(std::move(file)), fresh_(fresh) {
    ui_.setPlanView(&view_);
}

std::string PlanSession::leave() {
    if (!desk_ || std::exchange(left_, true)) return {};
    desk_->cancel();
    if (desk_->revision() == saved_) {
        if (fresh_ && desk_->revision() == 0 && !view_.comesBack()) {
            std::error_code error;
            std::filesystem::remove(file_, error);
        }
        return {};
    }
    if (save()) return {};
    // Without the names when it is their record that can't be written
    const auto text = names_.textOf(desk_->plan());
    std::error_code error;
    const auto rescued = fight_plan::rescuePlan(file_, text ? *text : names_.shared(desk_->plan(), false), {std::filesystem::temp_directory_path(error)}, &names_);
    AWOW_LOG_INFO("PLAN", rescued ? "Left unsaved, with a copy" : "Left unsaved");
    return rescued ? LF("plan.rescued_note_fmt", awow::files::utf8FromPath(*rescued).c_str()) : std::string(L("plan.lost_note"));
}

PlanSession::~PlanSession() {
    leave();
    ui_.setPlanView(nullptr);
    if (loaded_) ui_.unloadDatabases();
}

std::optional<PlanSession::Watch> PlanSession::toWatch() const {
    if (!desk_ || !view_.wantsReplay()) return std::nullopt;
    return Watch{desk_->plan(), view_.now()};
}

std::expected<void, std::string> PlanSession::open() {
    auto text = fight_plan::readPlanFile(file_);
    if (!text) return std::unexpected(std::move(text.error()));
    auto plan = fight_plan::readPlan(*text);
    if (!plan) return std::unexpected(std::move(plan.error()));
    names_.dress(*plan);
    names_.part(*plan, file_);
    follower_.emplace(file_, std::move(*text));
#if AWOWLAB_UI_CAPTURE
    session_film::setFloor(plan->middleX, plan->middleY);
#endif
    desk_ = std::make_unique<fight_plan::PlanDesk>(std::move(*plan));
    load(desk_->now());
    return {};
}

void PlanSession::follow(double now) {
    if (!desk_) return;
    // While something is dragged the file waits, and so does the replay. A film is of the plan as it was.
    if (desk_->open()) return;
    if (view_.filmSize()) return saveSoon(now);
    if (auto news = follower_->look(now)) {
        if (news->plan) {
            const bool clean = desk_->revision() == saved_;
            // Whoever wrote it may have left out what says that it is the same plan
            if (news->plan->names.empty()) news->plan->names = desk_->plan().names;
            names_.dress(*news->plan);
            names_.part(*news->plan, file_);
            desk_->replace(std::move(*news->plan), view_.now());
            // It is what the file has. Changes that weren't saved yet can be had back with undo.
            saved_ = seen_ = desk_->revision();
            if (!clean) AWOW_LOG_INFO("PLAN", "The file changed before the last change was saved");
        }
        // Not what is wrong with it, which may have somebody's name in it
        if (!news->problem.empty()) AWOW_LOG_INFO("PLAN", "The new version can't be shown");
        view_.setProblem(news->problem);
    }
    saveSoon(now);
    if (desk_->now() != loaded_->version && ui_.canSwap()) load(desk_->now());
}

void PlanSession::saveSoon(double now) {
    if (desk_->revision() != seen_) {
        seen_ = desk_->revision();
        saveAt_ = now + kSaveAfter;
        view_.setSaving(planner::PlanView::Saving::Soon);
    }
    if (seen_ == saved_ || now < saveAt_) return;
    if (!save()) saveAt_ = now + kTryAgain;
}

bool PlanSession::save() {
    const auto text = names_.textOf(desk_->plan());
    const auto kept = text ? fight_plan::writePlanFile(file_, *text, follower_->known(), &names_) : std::unexpected(text.error());
    if (!kept) {
        AWOW_LOG_INFO("PLAN", "Not saved: " + kept.error());
        view_.setSaving(planner::PlanView::Saving::Failed);
        view_.say(kept.error());
        return false;
    }
    follower_->saved(*text);
    saved_ = seen_ = desk_->revision();
    view_.setSaving(planner::PlanView::Saving::Done);
    view_.setProblem({});
    if (*kept) view_.say(LF("planner.kept_other_fmt", awow::files::utf8FromPath((*kept)->filename()).c_str()));
    return true;
}

void PlanSession::load(std::shared_ptr<Version> version) {
    const fight_plan::FightPlan& plan = version->plan;
    const bool swap = loaded_ && samePlace(loaded_->version->plan, plan);
    if (loaded_ && !swap) {
        ui_.unloadDatabases();
        loaded_.reset();
    }
    auto next = std::make_unique<Loaded>();
    next->version = std::move(version);
    ui_.loadLetters(textsOf(plan));
    CurrentEncounter::instance().set(plan.encounterName, plan.encounter, plan.difficulty, plan.map, static_cast<int32_t>(std::lround(plan.seconds * 1000)));

    auto& data = *next->version->fight.data;   // the databases take what they need out of it, so a version is loaded once
    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(false);
    next->bundle = loader.loadFromExtractedData(data);
    next->bundle.combatDb->setClipStart(0);
    if (swap) {
        loader.swapIntoUI(&ui_, next->bundle, data, plan.encounter);
    } else {
        loader.loadIntoUI(&ui_, next->bundle, data, plan.encounter);
    }
    if (AutoAnnotationTriggerManager* notes = ui_.getAutoAnnotationTriggerManager()) notes->deserializeTriggersFromJson(next->version->fight.notes);
    chooseBodies(ui_, next->version->fight);
    if (!swap) {
        view_.setRooms(ui_.roomsOf(plan.encounter));
        std::vector<planner::PlanView::BodyChoice> bodies;
        if (ability_preview::NoteEffects* art = ui_.enemyArt()) {
            for (auto& one : art->choices()) bodies.push_back({std::move(one.name), one.display, one.height});
        }
        view_.setBodies(std::move(bodies));
        view_.show(*desk_, names_, true);
    }
    loaded_ = std::move(next);
}

namespace {

// Where a place of the plan's is on the screen
auto onScreen(Camera3D& camera, const fight_plan::FightPlan& plan) {
    return [&camera, &plan, display = awlui::DisplaySize()](fight_plan::Spot spot) {
        const auto at = camera.worldToScreen(static_cast<float>(plan.middleX + spot.north), static_cast<float>(plan.middleY - spot.east), 0, display.x, display.y);
        return at.visible ? std::optional(ImVec2(at.x, at.y)) : std::nullopt;
    };
}

}  // namespace

PlanReplay::PlanReplay(UIManager& ui, fight_plan::FightPlan plan, const std::string& shared) : ui_(ui), plan_(std::move(plan)), fight_(fight_plan::playPlan(plan_)) {
    sheet_.emplace(plan_, fight_);
    rings_ = fight_plan::ringsOf(plan_, *sheet_);
    if (auto copy = fight_plan::readPlan(shared)) shared_ = std::move(*copy);
    ui_.loadLetters(textsOf(plan_));
    CurrentEncounter::instance().set(plan_.encounterName, plan_.encounter, plan_.difficulty, plan_.map, static_cast<int32_t>(std::lround(plan_.seconds * 1000)));
    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(false);
    bundle_ = loader.loadFromExtractedData(*fight_.data);
    bundle_.combatDb->setClipStart(0);
    loader.loadIntoUI(&ui_, bundle_, *fight_.data, plan_.encounter);
    chooseBodies(ui_, fight_);
    // These never go into the player's own notes for the boss
    if (AutoAnnotationTriggerManager* notes = ui_.getAutoAnnotationTriggerManager()) notes->deserializeTriggersFromJson(fight_.notes);
    if (rings_.empty() && plan_.markers.empty() && !fight_plan::hasAreas(plan_) && fight_plan::crowdChecks(plan_, *sheet_).empty()) return;
    ui_.setSceneOverlay([this](Camera3D& camera, double seconds) {
        const auto seen = onScreen(camera, plan_);
        planner::drawMarkers(awlui::SceneDrawList(), plan_, seconds, seen);
        planner::drawAreas(awlui::SceneDrawList(), plan_, *sheet_, seconds, seen);
        planner::drawCrowds(awlui::SceneDrawList(), plan_, *sheet_, seconds, seen);
        planner::drawRings(awlui::SceneDrawList(), plan_, *sheet_, rings_, seconds, seen, [](const fight_plan::Ring&) { return 1.0f; });
    });
}

PlanReplay::~PlanReplay() {
    ui_.setSceneOverlay({});
    ui_.unloadDatabases();
}

PlanOverPull::PlanOverPull(UIManager& ui, fight_plan::FightPlan plan, fight_plan::PullSketch pull)
    : ui_(ui), plan_(std::move(plan)), pull_(std::move(pull)), sheet_(plan_, fight_plan::playPlan(plan_)), check_(fight_plan::checkPull(plan_, sheet_, pull_)) {
    ui_.setSceneOverlay([this](Camera3D& camera, double seconds) {
        planner::drawMarkers(awlui::SceneDrawList(), plan_, seconds, onScreen(camera, plan_));
        planner::drawWanted(awlui::SceneDrawList(), plan_, sheet_, pull_, check_, seconds, onScreen(camera, plan_));
    });
}

PlanOverPull::~PlanOverPull() {
    ui_.setSceneOverlay({});
}

const ExtractedData* PlanReplay::toShare() {
    if (!sharedFight_ && shared_) sharedFight_ = fight_plan::playPlan(*shared_);
    return sharedFight_ ? sharedFight_->data.get() : nullptr;
}

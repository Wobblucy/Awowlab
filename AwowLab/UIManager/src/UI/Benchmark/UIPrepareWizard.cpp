#include "UI/Benchmark/UIPrepareWizard.h"

#include "Core/Benchmark/BenchmarkSession.h"
#include "Core/Benchmark/SpellClassification.h"
#include "Core/CurrentEncounter.h"
#include "Database/EventTypes.h"
#include "Core/LocalizationManager.h"
#include "Core/MobWeightSettings.h"
#include "Core/PhaseSettings.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Text.h"
#include "AwlUI/Components.h"
#include "AwlUI/Widgets.h"
#include "UI/Panels/Settings/UIMobWeightPanel.h"
#include "UI/Panels/Settings/UIPhaseEditorPanel.h"
#include "UI/SpellIconLoader.h"


#include <algorithm>
#include <memory>
#include <unordered_set>

namespace benchmark_ui {

namespace theme = awlui::theme;

using namespace benchmark;

void fillPrepareContext(PrepareWizardContext& context, uint16_t specId, const std::string& playerName,
                        const std::unordered_map<uint32_t, std::string>& spellNames) {
    context.specId = specId;
    context.playerName = playerName;
    context.spellNames = spellNames;
    context.encounterName = CurrentEncounter::instance().getName();
    context.encounterId = CurrentEncounter::instance().getId();
    context.actorGuid = benchmark::BenchmarkSession::instance().mentorOrigin().actorGuid;
    context.phaseData.encounterId = context.encounterId;
    context.phaseData.spellNames = &context.spellNames;

    // What this pull offers as phase triggers.
    //
    // The editor only shows a section when its list has something in it, so
    // leaving these empty left the step offering fixed-time splits and
    // nothing else - which is not much use for a boundary that has to
    // resolve the same way in two different logs.
    if (const ExtractedData* data = benchmark::BenchmarkSession::instance()
                                        .liveExtractedData()) {
        context.events = data;

        int32_t pullEnd = 0;
        for (const auto& cast : data->spellCastEvents) {
            pullEnd = std::max(pullEnd, cast.end_timestamp_ms);
        }
        context.phaseData.ruleInputs.pullStart_ms = 0;
        context.phaseData.ruleInputs.pullEnd_ms = pullEnd;

        for (const auto& emote : data->emoteEvents) {
            if (emote.text.empty()) continue;
            context.phaseData.emotes.push_back(
                {emote.timestamp_ms, emote.source_name, emote.text});
        }

        // Who counts as the enemy, taken from the unit flags the log already
        // carries rather than guessed from the GUID prefix. Keyed by npc id
        // because an import's cast events carry a different GUID for a mob
        // than its position events do.
        const std::unordered_set<uint32_t> hostileNpcIds = data->hostileNpcIds();

        // Every cast of each hostile ability. A rule keys on the first one,
        // and the rest show the ability's rhythm, which is how the one that
        // marks a transition stands out.
        std::unordered_map<uint32_t, size_t> rowOf;
        for (const auto& cast : data->spellCastEvents) {
            const uint32_t casterNpcId = data->npcIdOf(cast.actor_guid);
            if (casterNpcId == 0) continue;
            if (!hostileNpcIds.count(casterNpcId)) continue;
            if (cast.end_timestamp_ms < 0) continue;
            auto [it, added] = rowOf.try_emplace(cast.spell_id, context.phaseData.casts.size());
            if (added) {
                std::string name;
                if (auto found = context.spellNames.find(cast.spell_id); found != context.spellNames.end()) {
                    name = found->second;
                }
                context.phaseData.casts.push_back({cast.spell_id, cast.end_timestamp_ms, std::move(name), {}});
            }
            auto& row = context.phaseData.casts[it->second];
            row.times.push_back(cast.end_timestamp_ms);
            row.time_ms = std::min(row.time_ms, cast.end_timestamp_ms);
        }
        for (auto& row : context.phaseData.casts) std::sort(row.times.begin(), row.times.end());

        std::sort(context.phaseData.casts.begin(), context.phaseData.casts.end(),
                  [](const auto& a, const auto& b) {
                      return a.time_ms < b.time_ms;
                  });

        // Resolve saved rules against this pull so each one shows the time it
        // lands on. Both lists already hold one row per trigger, so a linear
        // scan finds the first occurrence directly.
        //
        // These capture `context` by reference, and are read during the render
        // loop below while it is still in scope.
        context.phaseData.ruleInputs.firstCastTime =
            [&context](uint32_t spellId) -> std::optional<int32_t> {
                for (const auto& row : context.phaseData.casts) {
                    if (row.spellId == spellId) return row.time_ms;
                }
                return std::nullopt;
            };
        context.phaseData.ruleInputs.firstEmoteTime =
            [&context](std::string_view text) -> std::optional<int32_t> {
                for (const auto& row : context.phaseData.emotes) {
                    if (row.text == text) return row.time_ms;
                }
                return std::nullopt;
            };
    }
}

UIPrepareWizard::UIPrepareWizard()
    : phasePanel_(std::make_unique<UIPhaseEditorPanel>())
    , weightPanel_(std::make_unique<UIMobWeightPanel>()) {}

UIPrepareWizard::~UIPrepareWizard() = default;

void UIPrepareWizard::open(int step) {
    open_ = true;
    justOpened_ = true;
    step_ = static_cast<Step>(std::clamp(step, 0, 2));
}

void UIPrepareWizard::close() {
    open_ = false;
}

void setPrepareIcons(PrepareWizardContext& context, SpellIconLoader* iconLoader) {
    context.iconLoader = iconLoader;
    if (!iconLoader) return;
    std::unordered_set<uint32_t> ids;
    for (const auto& cast : context.phaseData.casts) ids.insert(cast.spellId);
    if (const auto* rules = PhaseSettings::instance().rulesFor(context.encounterId)) {
        for (const auto& rule : *rules) {
            if (rule.spellId != 0) ids.insert(rule.spellId);
        }
    }
    iconLoader->loadMappingsForIds(ids);
    context.phaseData.iconFor = [iconLoader](uint32_t spellId) { return iconLoader->getSpellIcon(spellId); };
}

int PrepareStepTabs(uint16_t specId, uint32_t encounterId, int active, bool checkReachable, float width) {
    const auto* spec = ClassificationStore::instance().find(specId);
    const int waiting = spec ? static_cast<int>(spec->pendingSpellIds.size() + spec->pendingAuraIds.size()) : 0;
    const auto* rules = PhaseSettings::instance().rulesFor(encounterId);
    const std::string spellsCount = waiting > 0 ? LF("prepare.state_waiting", waiting) : std::string();
    const std::string phasesCount = std::to_string(rules ? rules->size() : 0);
    const std::string weightsCount = std::to_string(MobWeightSettings::instance().weights.size());
    const std::string labels[4] = {LF("prepare.step_n", 1, L("common.spells")),
                                   LF("prepare.step_n", 2, L("common.phases")),
                                   LF("prepare.step_n", 3, L("common.mob_weights")),
                                   LF("prepare.step_n", 4, L("prepare.step.check"))};
    const char* texts[4] = {labels[0].c_str(), labels[1].c_str(), labels[2].c_str(), labels[3].c_str()};
    const char* counts[4] = {spellsCount.empty() ? nullptr : spellsCount.c_str(), phasesCount.c_str(),
                             weightsCount.c_str(), nullptr};
    const bool enabled[4] = {true, true, true, checkReachable};
    int tab = active;
    return awlui::CountTabs("##prepare_steps", texts, counts, 4, &tab, enabled, width) ? tab : -1;
}

PrepareResult UIPrepareWizard::render(const PrepareWizardContext& context) {
    if (!open_) return PrepareResult::Running;
    const float s = awlui::Scale();
    PrepareResult result = PrepareResult::Running;

    const std::string who = LF("prepare.subtitle", context.playerName.c_str(), context.encounterName.c_str());
    const awlui::Crumb crumbs[3] = {{L("common.home")}, {L("common.save_a_reference")}, {who.c_str()}};
    // Ctrl+Enter builds once every spell has a role; until then the spells
    // page uses it to confirm them
    const auto* spec = ClassificationStore::instance().find(context.specId);
    const bool ready = spec && spec->fullyConfirmed();
    const awlui::KeyHint keys[] = {{"Ctrl+Enter", L("prepare.finish")}};
    const awlui::TaskFrame frame = awlui::BeginTaskFrame("##PrepareWizard", L("landing.title"), crumbs, 3, 1,
                                                         L("common.back"), keys, ready ? 1 : 0);
    if (frame.crumbClicked == 0 || awlui::KeyPressed(ImGuiKey_Escape)) {
        result = PrepareResult::Cancelled;
        open_ = false;
    }
    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    const float top = frame.min.y + 12.0f * s;
    const float tabsH = awlui::CountTabsHeight();

    // The steps, then Next and Build reference at the right of their line
    awlui::MoveTo(ImVec2(left, top));
    const int clicked = PrepareStepTabs(context.specId, context.encounterId, static_cast<int>(step_), false, right - left);
    if (clicked >= 0 && clicked < 3) step_ = static_cast<Step>(clicked);

    const float controlY = top + (tabsH - theme::ControlHeight * s) * 0.5f;
    float x = right;
    const float buildW = awlui::ButtonWidth(L("prepare.finish"), awlui::ButtonSize::Md, false, false,
                                            awlui::ButtonVariant::Primary);
    x -= buildW;
    awlui::MoveTo(ImVec2(x, controlY));
    awlui::BeginDisabled(!ready);
    const bool build = awlui::Button(L("prepare.finish"), awlui::ButtonVariant::Primary);
    awlui::EndDisabled();
    if (!ready) awlui::ItemTooltip(L("prepare.build_disabled"));
    if ((build || (ready && awlui::ChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter)))) {
        result = PrepareResult::Confirmed;
        open_ = false;
    }
    if (step_ != Step::Weights) {
        const char* next = L(step_ == Step::Spells ? "prepare.next_phases" : "prepare.next_weights");
        const float w = awlui::ButtonWidth(next, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
        x -= 12.0f * s + w;
        awlui::MoveTo(ImVec2(x, controlY));
        if (awlui::Button(next, awlui::ButtonVariant::Ghost)) step_ = static_cast<Step>(static_cast<int>(step_) + 1);
    }

    const float bodyTop = top + tabsH + 16.0f * s;
    if (step_ == Step::Spells) {
        ClassificationReviewContext review;
        review.specId = context.specId;
        review.specName = context.specName;
        review.spellNames = &context.spellNames;
        review.iconLoader = context.iconLoader;
        review_.renderBody(review, left, bodyTop, right, frame.max.y);
    } else if (step_ == Step::Phases) {
        // The explainer shares its line with the body's add-a-split field
        const float lineH = 28.0f * s;
        awlui::TextAt(ImVec2(left, bodyTop + (lineH - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f),
                      awlui::TextRole::Body, L("prepare.explain_phases"), (right - left) * 0.5f, theme::TextMuted);
        const auto& inputs = context.phaseData.ruleInputs;
        awlui::PullAxis axis;
        const bool haveAxis =
            awlui::MakePullAxis(left, right, inputs.pullEnd_ms - inputs.pullStart_ms, 120.0f * s, &axis);
        phasePanel_->renderBody(context.phaseData, ImVec2(left, bodyTop), ImVec2(right, frame.max.y),
                                haveAxis ? &axis : nullptr);
    } else {
        const auto& inputs = context.phaseData.ruleInputs;
        awlui::PullAxis axis;
        const bool haveAxis =
            awlui::MakePullAxis(left, right, inputs.pullEnd_ms - inputs.pullStart_ms, 120.0f * s, &axis);
        weightPanel_->renderFromEvents(context.events, context.actorGuid,
                                       awlui::format::playerName(context.playerName), ImVec2(left, bodyTop),
                                       ImVec2(right, frame.max.y), haveAxis ? &axis : nullptr);
    }
    awlui::EndTaskFrame();
    return result;
}

} // namespace benchmark_ui

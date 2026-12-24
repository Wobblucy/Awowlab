#include "UI/Panels/Combat/UIMeterPanel.h"
#include "Core/ReplayLayout.h"
#include "AwlUI/Layout.h"
#include "Core/LocalizationManager.h"
#include "CombatDatabase.h"
#include "DeathDatabase.h"
#include "ResourceDatabase.h"
#include "AuraDatabase.h"
#include "AvoidanceDatabase.h"
#include "AbsorbDatabase.h"
#include <algorithm>
#include <limits>

UIMeterPanel::UIMeterPanel(int instanceId)
    : instanceId_(instanceId)
{
    // Uses localized string "panel.meter_N" where N is 1, 2, or 3
    switch (instanceId_) {
        case 1: windowTitle_ = "common.meter_1"; break;
        case 2: windowTitle_ = "common.meter_2"; break;
        case 3: windowTitle_ = "common.meter_3"; break;
        default: windowTitle_ = "common.meter_1"; break;
    }
    layoutKey_ = std::string("meter") + windowTitle_.back();
    // Meter 1 is open on a first visit: the Beginner layout's baseline
    visible_ = instanceId_ == 1;

    config_.view_type = defaultView(instanceId_);
    config_.time_mode = MeterTimeMode::Cumulative;
    config_.show_percent = true;
    config_.show_amount_per_second = true;
    config_.bar_height = 20.0f;
    config_.bar_spacing = 2.0f;

    spellGroupSettings_.loadFromSettings();
}

bool UIMeterPanel::render(
    const CombatDatabase* combatDb,
    const DispelDatabase* dispelDb,
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    uint32_t currentTime_ms,
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<std::string, std::string>* combatGuidToName,
    const DeathDatabase* deathDb,
    const ResourceDatabase* /*resourceDb*/,
    const AuraDatabase* auraDb,
    const AvoidanceDatabase* avoidanceDb
) {
    shownRowVisible_ = false;
    if (!visible_) {
        return false;
    }

    // The figures first, so the panel can ask for the height its rows need
    LedgerSources sources;
    sources.combat = combatDb;
    sources.dispel = dispelDb;
    sources.aura = auraDb;
    sources.death = deathDb;
    sources.avoidance = avoidanceDb;
    frameCombatDb_ = combatDb;
    frameIcons_ = iconLoader;
    refreshLedger(sources, colorGen, guidToName, combatGuidToName, currentTime_ms);

    auto& layout = replay::ReplayLayout::instance();
    const awlui::ToolWindowFrame frame =
        layout.beginPanel(layoutKey_.c_str(), L(windowTitle_.c_str()), &visible_, preferredHeight());
    if (frame.shown) drawLedger(frame.min, frame.max, combatDb, guidToName, combatGuidToName, currentTime_ms);
    layout.endPanel();
    return visible_;
}

MeterViewType UIMeterPanel::defaultView(int instanceId) {
    switch (instanceId) {
        case 2: return MeterViewType::HealingDone;
        case 3: return MeterViewType::DamageTaken;
        default: return MeterViewType::DamageDealt;
    }
}

void UIMeterPanel::restoreDefaults() {
    config_.view_type = defaultView(instanceId_);
    config_.time_mode = MeterTimeMode::Cumulative;
    selectPhase(-1);
    linesDirty_ = true;
}

void UIMeterPanel::renderEmbeddedContent(
    const CombatDatabase* combatDb,
    const DispelDatabase* dispelDb,
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    uint32_t currentTime_ms,
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<std::string, std::string>* combatGuidToName,
    const DeathDatabase* deathDb,
    const ResourceDatabase* /*resourceDb*/,
    const AuraDatabase* auraDb,
    const AbsorbDatabase* absorbDb,
    const AvoidanceDatabase* avoidanceDb,
    int32_t filterStartTime_ms,
    int32_t filterEndTime_ms,
    const std::unordered_map<uint32_t, std::string>* spellNameFallback
) {
    shownRowVisible_ = false;
    // The segment the overlay shows
    filterStartTime_ms_ = filterStartTime_ms;
    // The live overlay passes INT32_MAX as the end of an in-progress pull.
    // The views take the filter end as the window end and divide by its
    // length, so that would read per-second values as ~0. Treat it as an
    // open end instead, which makes each view stop at its own database's
    // last timestamp - the same thing a finished replay does with no filter.
    filterEndTime_ms_ = (filterEndTime_ms == std::numeric_limits<int32_t>::max())
        ? 0 : filterEndTime_ms;
    currentSpellNameFallback_ = spellNameFallback;

    // A selected phase narrows the segment window the caller passed
    // in. Re-applied every frame because the assignment above resets
    // the filter to the full segment.
    if (showPhaseControls_ && selectedPhase_ >= 0 &&
        selectedPhase_ < static_cast<int>(phases_.size())) {
        const auto& phase = phases_[selectedPhase_];
        // The views treat 0 as "no filter", so nudge a phase starting
        // at the log origin to 1ms
        filterStartTime_ms_ = (phase.start_ms > 0) ? phase.start_ms : 1;
        filterEndTime_ms_ = phase.end_ms;
    }

    // The same ledger the replay draws, in the space the overlay leaves
    LedgerSources sources;
    sources.combat = combatDb;
    sources.dispel = dispelDb;
    sources.aura = auraDb;
    sources.death = deathDb;
    sources.avoidance = avoidanceDb;
    sources.absorb = absorbDb;
    frameCombatDb_ = combatDb;
    frameIcons_ = iconLoader;
    refreshLedger(sources, colorGen, guidToName, combatGuidToName, currentTime_ms);

    const ImVec2 min = awlui::Cursor();
    const ImVec2 room = awlui::Available();
    awlui::PushId(instanceId_);
    drawLedger(min, ImVec2(min.x + room.x, min.y + room.y), combatDb, guidToName, combatGuidToName, currentTime_ms);
    awlui::PopId();
}

void UIMeterPanel::setPhases(std::vector<MeterPhase> phases) {
    // The overlay re-pushes the resolved phases every frame, so only reset
    // the selection when the set of phase windows actually changed - a new
    // pull, an added rule, or a boundary shifting as its trigger fires.
    // Resetting unconditionally would snap the user's chosen phase back to
    // "all phases" on the very next frame, showing the whole encounter.
    const bool sameSet =
        phases.size() == phases_.size() &&
        std::equal(phases.begin(), phases.end(), phases_.begin(),
                   [](const MeterPhase& a, const MeterPhase& b) {
                       return a.start_ms == b.start_ms && a.end_ms == b.end_ms &&
                              a.label == b.label;
                   });

    phases_ = std::move(phases);

    if (!sameSet) {
        selectedPhase_ = -1;
        filterStartTime_ms_ = 0;
        filterEndTime_ms_ = 0;
    } else if (selectedPhase_ >= static_cast<int>(phases_.size())) {
        selectedPhase_ = -1;
    }
}

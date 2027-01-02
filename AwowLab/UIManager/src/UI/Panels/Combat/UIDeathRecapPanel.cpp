#include "UI/Panels/Combat/UIDeathRecapPanel.h"
#include "UI/Panels/Combat/DeathPick.h"
#include "UI/Panels/Combat/DeathView.h"
#include "Core/ReplayLayout.h"
#include "UI/ISpellIconRenderer.h"
#include "UI/SpellLinkOpener.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Color/ActorColorGenerator.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "Database/SpellCastDatabase.h"
#include <sstream>
#include <iomanip>
#include <algorithm>

namespace T = awlui::theme;

namespace {

// Same fallback pattern the meter panels use for spell names.
const char* recapSpellName(
    uint32_t spellId,
    const std::unordered_map<uint32_t, std::string>* fallback) {
    if (fallback) {
        auto it = fallback->find(spellId);
        if (it != fallback->end() && !it->second.empty()) {
            return it->second.c_str();
        }
    }
    return SPELL_NAME(spellId);
}

// Where the hide-hits slider goes back to
constexpr float kDefaultHideUnder = 7.0f;

}  // namespace

void UIDeathRecapPanel::open(const std::string& actorGuid,
                             const std::string& actorName,
                             std::vector<DeathEvent> deaths,
                             int32_t atMs) {
    actorGuid_ = actorGuid;
    actorName_ = actorName;
    deaths_ = std::move(deaths);
    std::sort(deaths_.begin(), deaths_.end(),
              [](const DeathEvent& a, const DeathEvent& b) {
                  return a.timestamp_ms < b.timestamp_ms;
              });
    // If the actor has no deaths at all we still show the window with a
    // "no deaths recorded" message.
    selectedDeathIndex_ = death_view::deathAt(deaths_, atMs);
    cachedEvents_.clear();
    cachedHealthHistory_.clear();
    cachedMaxHealth_ = 0;
    isOpen_ = true;
    shouldOpenPopup_ = true;
}

void UIDeathRecapPanel::close() {
    isOpen_ = false;
    actorGuid_.clear();
    actorName_.clear();
    deaths_.clear();
    cachedEvents_.clear();
    cachedHealthHistory_.clear();
    cachedMaxHealth_ = 0;
    selectedDeathIndex_ = SIZE_MAX;
}

void UIDeathRecapPanel::render(
    const CombatDatabase* combatDb,
    const ResourceDatabase* resourceDb,
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<std::string, std::string>* combatGuidToName,
    const std::unordered_map<uint32_t, std::string>* spellNameFallback,
    const AuraDatabase* auraDb,
    const std::vector<uint32_t>* trackedDefensiveIds,
    const DefensiveSources* defensiveSources
) {
    (void)colorGen;
    (void)guidToName;
    (void)combatGuidToName;

    if (!isOpen_) return;

    // A window rather than a modal, so the timeline stays usable while a
    // death is reviewed. It comes to the front when it opens; the layout
    // puts it in the middle.
    auto& layout = replay::ReplayLayout::instance();
    if (shouldOpenPopup_) {
        shouldOpenPopup_ = false;
        layout.focusNextPanel();
        // Load the death picked in open() so the right pane
        // has content the moment the window opens.
        loadSelectedDeath(combatDb, resourceDb, auraDb, trackedDefensiveIds, defensiveSources);
    }

    const awlui::ToolWindowFrame frame = layout.beginPanel("deathrecap", L("common.death_analysis"), &isOpen_);
    if (frame.shown) {
        const float s = awlui::Scale();
        const float width = frame.max.x - frame.min.x;
        const float lineH = awlui::LineHeight(awlui::TextRole::Label);

        // Header: who, and how many times they died
        const std::string& who = actorName_.empty() ? actorGuid_ : actorName_;
        const float headerH = 26.0f * s;
        const float textY = frame.min.y + (headerH - lineH) * 0.5f;
        awlui::TextAt(ImVec2(frame.min.x, textY), awlui::TextRole::Label, who.c_str(), width * 0.6f);
        char count[32];
        std::snprintf(count, sizeof(count), L("death_recap.count_fmt"), deaths_.size());
        const float nameW =
            who.empty() ? 0.0f : std::min(awlui::TextWidth(awlui::TextRole::Label, who.c_str()), width * 0.6f) + 10.0f * s;
        awlui::TextAt(ImVec2(frame.min.x + nameW, textY), awlui::TextRole::Body, count, 0.0f,
                      T::TextMuted);

        // Body: the deaths on the left, the chosen one on the right
        const float footerH = T::ControlHeight * s + 8.0f * s;
        const float bodyTop = frame.min.y + headerH + 6.0f * s;
        const float bodyH = std::max(frame.max.y - footerH - bodyTop, 120.0f * s);

        // The index the user was on before the list, so a change reloads
        const size_t prevIndex = selectedDeathIndex_;

        awlui::MoveTo(ImVec2(frame.min.x, bodyTop));
        awlui::BeginArea("##recap_body", ImVec2(width, bodyH));
        awlui::BeginSplitPane("##recap_split", 240.0f * s, true);
        renderDeathList();
        awlui::SplitPaneRight();
        renderSelectedDeathPanel(iconLoader, spellNameFallback);
        awlui::EndSplitPane();
        awlui::EndArea();

        if (selectedDeathIndex_ != prevIndex) {
            loadSelectedDeath(combatDb, resourceDb, auraDb, trackedDefensiveIds, defensiveSources);
        }

        awlui::MoveTo(ImVec2(frame.min.x, frame.max.y - T::ControlHeight * s));
        awlui::StripButton closeButton;
        closeButton.label = L("btn.close");
        if (awlui::ButtonRow("##recap_footer", &closeButton, 1, width) == 0) {
            isOpen_ = false;
        }
        lastMeasuredSize_ = awlui::ToolWindowSize();
    }
    // Begin/End pairing: End runs even when the window is collapsed
    layout.endPanel();

    if (!isOpen_) {
        close();
    }
}

void UIDeathRecapPanel::loadSelectedDeath(const CombatDatabase* combatDb,
                                          const ResourceDatabase* resourceDb,
                                          const AuraDatabase* auraDb,
                                          const std::vector<uint32_t>* trackedDefensiveIds,
                                          const DefensiveSources* defensiveSources) {
    cachedEvents_.clear();
    cachedHealthHistory_.clear();
    cachedDefensives_.clear();
    cachedMaxHealth_ = 0;
    if (selectedDeathIndex_ >= deaths_.size()) return;

    const DeathEvent& death = deaths_[selectedDeathIndex_];
    int32_t startTime = recapWindowStart(death.timestamp_ms);

    // The dead player's own defensives: the ones they cast this pull, and
    // the ones their spec and talents give them, each used in the last 10s,
    // ready, or on cooldown when they died
    const int32_t deathT = death.timestamp_ms;
    if (defensiveSources && defensiveSources->casts) {
        const SpellCastDatabase& casts = *defensiveSources->casts;
        const std::string& guid = death.actor_guid;
        death_defensives::Inputs in;
        const auto& byActor = casts.getAllActorCasts();
        const auto mine = byActor.find(guid);
        if (mine != byActor.end()) in.casts = &mine->second;
        if (defensiveSources->isDefensive) {
            in.isDefensive = [&](uint32_t spellId) { return defensiveSources->isDefensive(guid, spellId); };
        }
        if (defensiveSources->baseline) in.alsoHas = defensiveSources->baseline(guid);
        in.onCooldown = [&](uint32_t spellId, int32_t atMs) { return casts.isSpellOnCooldown(guid, spellId, atMs); };
        in.deathMs = deathT;
        in.windowMs = kDefensiveWindowMs;
        cachedDefensives_ = death_defensives::linesAt(in);
    } else if (auraDb && trackedDefensiveIds && !trackedDefensiveIds->empty()) {
        // No casts to go on: the tracked list, read off the auras, and only
        // the ones this player had at some point
        const int32_t windowStart = deathT - kDefensiveWindowMs;
        const auto instances = auraDb->getAllAurasOnTarget(death.actor_guid);
        for (uint32_t spellId : *trackedDefensiveIds) {
            bool had = false;
            const AuraInstance* latest = nullptr;
            for (const auto* inst : instances) {
                if (inst->spell_id != spellId) continue;
                had = true;
                const bool inWindow = inst->applied_at_ms >= windowStart && inst->applied_at_ms <= deathT;
                if ((inWindow || inst->isActiveAt(deathT)) && (!latest || inst->applied_at_ms > latest->applied_at_ms)) {
                    latest = inst;
                }
            }
            if (!had) continue;
            death_defensives::Line line;
            line.spellId = spellId;
            line.state = latest ? death_defensives::Line::State::Used : death_defensives::Line::State::NotUsed;
            line.usedAtMs = latest ? latest->applied_at_ms : 0;
            cachedDefensives_.push_back(line);
        }
    }
    if (defensiveSources && defensiveSources->loadSpells && !cachedDefensives_.empty()) {
        std::unordered_set<uint32_t> spellIds;
        for (const death_defensives::Line& line : cachedDefensives_) spellIds.insert(line.spellId);
        defensiveSources->loadSpells(spellIds);
    }

    if (combatDb) {
        // 0 = no cap on returned events; the UI filters via the slider.
        cachedEvents_ = combatDb->getEventsForTarget(
            death.actor_guid, startTime, death.timestamp_ms, 0);
    }

    if (resourceDb) {
        auto all = resourceDb->getAllResourcesForActor(death.actor_guid);
        for (const auto& e : all) {
            if (e.timestamp_ms >= startTime && e.timestamp_ms <= death.timestamp_ms) {
                cachedHealthHistory_.push_back(e);
                if (e.max_health > cachedMaxHealth_) {
                    cachedMaxHealth_ = e.max_health;
                }
            }
        }
    }
}

void UIDeathRecapPanel::renderDeathList() {
    const float s = awlui::Scale();
    const float width = awlui::Available().x;
    awlui::SectionCaption(L("common.deaths"), nullptr, T::TextMuted, width);

    if (deaths_.empty()) {
        awlui::Muted(L("death_recap.no_deaths"));
        return;
    }

    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    for (size_t i = 0; i < deaths_.size(); ++i) {
        const auto& d = deaths_[i];
        const std::string label = "#" + std::to_string(i + 1) + "  " + formatTimestamp(d.timestamp_ms - pullStartMs_);
        awlui::LedgerLineSpec line;
        line.text = label.c_str();
        // What killed them, after the time when there is room
        if (d.killing_spell_id != 0 && !d.killing_spell_name.empty()) line.detail = d.killing_spell_name.c_str();
        line.cursor = i == selectedDeathIndex_;
        awlui::PushId(static_cast<int>(i));
        if (awlui::LedgerLine("##death", line, nullptr, 0, width, 26.0f * s).clicked) {
            selectedDeathIndex_ = i;
        }
        awlui::PopId();
    }
    awlui::PopSpacing();
}

void UIDeathRecapPanel::renderSelectedDeathPanel(
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<uint32_t, std::string>* spellNameFallback) {

    if (selectedDeathIndex_ >= deaths_.size()) {
        awlui::Muted(L("death_recap.select_death"));
        return;
    }
    const DeathEvent& death = deaths_[selectedDeathIndex_];
    const float s = awlui::Scale();
    const float width = awlui::Available().x;

    // When they died, and the killing blow
    {
        const ImVec2 at = awlui::Cursor();
        const float rowH = 24.0f * s;
        const float textY = at.y + (rowH - awlui::LineHeight(awlui::TextRole::Label)) * 0.5f;
        char died[64];
        std::snprintf(died, sizeof(died), L("death_recap.died_at_fmt"), formatTimestamp(death.timestamp_ms - pullStartMs_).c_str());
        awlui::TextAt(ImVec2(at.x, textY), awlui::TextRole::Label, died);
        float x = at.x + awlui::TextWidth(awlui::TextRole::Label, died) + 16.0f * s;
        if (death.killing_spell_id != 0) {
            const char* caption = L("death_recap.killing_blow");
            awlui::TextAt(ImVec2(x, textY), awlui::TextRole::Body, caption, 0.0f, T::TextMuted);
            x += awlui::TextWidth(awlui::TextRole::Body, caption) + 8.0f * s;
            if (iconLoader) {
                awlui::SpellIconSpec icon;
                icon.texture = iconLoader->getSpellIcon(death.killing_spell_id);
                icon.size = 18.0f;
                if (icon.texture) {
                    awlui::SpellIconAt("##killing_blow", ImVec2(x, at.y + (rowH - 18.0f * s) * 0.5f), icon);
                    x += 18.0f * s + 6.0f * s;
                }
            }
            const char* name = !death.killing_spell_name.empty()
                ? death.killing_spell_name.c_str()
                : recapSpellName(death.killing_spell_id, spellNameFallback);
            awlui::TextAt(ImVec2(x, textY), awlui::TextRole::Body, name, std::max(at.x + width - x, 1.0f),
                          T::DeltaWorse);
        }
        awlui::Reserve(ImVec2(width, rowH));
    }

    // Defensives: did they press or have one before dying
    renderDefensivesSummary(iconLoader, spellNameFallback);

    // Hide small hits
    awlui::Gap(4.0f * s);
    {
        awlui::FormRowSpec row;
        row.label = L("death_recap.hide_hits_under");
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        awlui::SliderSpec slider;
        slider.lo = 0.0f;
        slider.hi = 20.0f;
        slider.step = 1.0f;
        slider.fmt = L("death_recap.max_hp_fmt");
        slider.width = std::min(frame.valueWidth, 300.0f * s);
        slider.resetTo = &kDefaultHideUnder;
        slider.tooltip = L("death_recap.hide_hits_tooltip");
        awlui::SliderFloat("##hide_hits", &eventFilterThreshold_, slider);
        awlui::EndRowValue();
    }

    // Health over the window
    awlui::Gap(8.0f * s);
    awlui::SectionCaption(L("death_recap.hp_timeline"), nullptr, T::TextMuted, width);
    renderHealthChart(width, 120.0f * s);

    awlui::Gap(8.0f * s);
    renderEventList(iconLoader, spellNameFallback);
}

void UIDeathRecapPanel::renderDefensivesSummary(
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<uint32_t, std::string>* spellNameFallback) {
    // Nothing known about the player's defensives: no section
    if (cachedDefensives_.empty()) return;

    const float s = awlui::Scale();
    const float width = awlui::Available().x;
    awlui::Gap(4.0f * s);
    awlui::SectionCaption(L("defensives.title"), nullptr, T::TextMuted, width);

    // The state on the right, as wide as the longest one needs
    awlui::FigureColumn column[1] = {{nullptr, 96.0f * s}};
    const std::string sample = LF("defensives.used_at_fmt", "88:88");
    const char* samples[1] = {sample.c_str()};
    awlui::FitFigureColumns(column, 1, samples);

    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    for (size_t i = 0; i < cachedDefensives_.size(); ++i) {
        const death_defensives::Line& d = cachedDefensives_[i];
        std::string state;
        ImVec4 colour = T::TextMuted;
        switch (d.state) {
            case death_defensives::Line::State::Used:
                state = LF("defensives.used_at_fmt", awlui::format::formatClock(d.usedAtMs - pullStartMs_).c_str());
                colour = T::Success;
                break;
            case death_defensives::Line::State::Ready:
                state = L("defensives.ready");
                colour = T::Warn;
                break;
            case death_defensives::Line::State::OnCooldown:
                state = L("defensives.on_cooldown");
                break;
            case death_defensives::Line::State::NotUsed:
            default:
                state = L("defensives.none");
                break;
        }
        const char* figures[1] = {state.c_str()};
        const ImVec4 colours[1] = {colour};
        awlui::LedgerLineSpec line;
        line.iconSize = 16.0f;
        if (iconLoader) line.icon = iconLoader->getSpellIcon(d.spellId);
        line.text = recapSpellName(d.spellId, spellNameFallback);
        line.figures = figures;
        line.figureColours = colours;
        awlui::PushId(static_cast<int>(i));
        awlui::LedgerLine("##defensive", line, column, 1, width, 22.0f * s);
        awlui::PopId();
    }
    awlui::PopSpacing();
}

void UIDeathRecapPanel::renderHealthChart(float width, float height) {
    if (selectedDeathIndex_ >= deaths_.size()) {
        awlui::Reserve(ImVec2(width, height));
        return;
    }
    if (cachedHealthHistory_.empty()) {
        awlui::Muted(L("death_recap.no_hp_data"));
        return;
    }
    const DeathEvent& death = deaths_[selectedDeathIndex_];
    death_view::HealthTrack(cachedHealthHistory_, recapWindowStart(death.timestamp_ms), death.timestamp_ms, width,
                            height);
}

void UIDeathRecapPanel::renderEventList(
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<uint32_t, std::string>* spellNameFallback) {

    const float s = awlui::Scale();
    const float width = awlui::Available().x;
    bool filterActive = cachedMaxHealth_ > 0 && eventFilterThreshold_ > 0.0f;
    const TargetCombatEvent* const last = death_view::lastHit(cachedEvents_);
    auto isFilteredOut = [&](const auto& e) {
        return &e != last && death_view::tooSmall(e, cachedMaxHealth_, eventFilterThreshold_);
    };
    char caption[96];
    if (filterActive) {
        const size_t visibleCount = static_cast<size_t>(std::count_if(cachedEvents_.begin(), cachedEvents_.end(),
            [&](const auto& e) { return !isFilteredOut(e); }));
        std::snprintf(caption, sizeof(caption), L("death_recap.events_filtered_fmt"), visibleCount,
                      cachedEvents_.size());
    } else {
        std::snprintf(caption, sizeof(caption), L("death_recap.events_fmt"), cachedEvents_.size());
    }
    awlui::SectionCaption(caption, nullptr, T::TextMuted, width);

    if (cachedEvents_.empty()) {
        awlui::Muted(L("death_recap.no_events"));
        return;
    }

    // Time before the death, the health it took or gave back, and what it left
    // them on
    awlui::FigureColumn columns[3] = {{L("common.time"), 64.0f * s},
                                      {L("common.amount"), 72.0f * s},
                                      {L("death_recap.col_hp"), 40.0f * s}};
    const char* samples[3] = {"-29.99s", "-999.9K", "100%"};
    awlui::FitFigureColumns(columns, 3, samples);
    awlui::LedgerLineSpec probe;
    probe.iconSize = 16.0f;
    probe.icon = iconLoader ? ImTextureID{1} : ImTextureID{};
    awlui::FigureLabels(L("common.ability"), awlui::LedgerTextX(probe), columns, 3, width, 20.0f * s);

    const DeathEvent& death = deaths_[selectedDeathIndex_];
    const ImU32 damageBar = awlui::MeterBarColour(T::DeltaWorse);
    const ImU32 healBar = awlui::MeterBarColour(T::Success);
    const auto& openSpellPage = ui::spellLinkOpener();
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    for (size_t rowIdx = 0; rowIdx < cachedEvents_.size(); ++rowIdx) {
        const auto& e = cachedEvents_[rowIdx];
        if (isFilteredOut(e)) continue;

        // Health at this event (the last reading at or before it)
        const float hpPct = death_view::healthAt(cachedHealthHistory_, e.timestamp_ms);

        const std::string time = formatRelativeTime(e.timestamp_ms - death.timestamp_ms);
        const std::string amount = (e.is_damage ? "-" : "+") + awlui::format::formatAmount(e.effective_amount);
        char hp[16];
        std::snprintf(hp, sizeof(hp), "%.0f%%", hpPct * 100.0f);
        const char* figures[3] = {time.c_str(), amount.c_str(), hp};
        const ImVec4 colours[3] = {T::TextSecondary, e.is_damage ? T::DeltaWorse : T::Success, T::TextSecondary};
        const bool small[3] = {true, false, true};

        const bool melee = e.spell_id == 0 || e.spell_id == 1;
        awlui::LedgerLineSpec line;
        line.iconSize = 16.0f;
        if (iconLoader && !melee) line.icon = iconLoader->getSpellIcon(e.spell_id);
        line.text = melee ? L("common.melee") : recapSpellName(e.spell_id, spellNameFallback);
        line.tag = e.is_crit ? "*" : nullptr;
        line.figures = figures;
        line.figureColours = colours;
        line.smallFigures = small;
        // The health it left them on, as a bar behind the line
        line.barFraction = hpPct;
        line.barColour = e.is_damage ? damageBar : healBar;
        awlui::PushId(static_cast<int>(rowIdx));
        const awlui::LedgerLineResult row = awlui::LedgerLine("##event", line, columns, 3, width, 24.0f * s);
        awlui::PopId();
        if (row.clicked && !melee && awlui::CtrlHeld() && openSpellPage) openSpellPage(e.spell_id);
    }
    awlui::PopSpacing();
}

std::string UIDeathRecapPanel::formatTimestamp(int32_t timestamp_ms) {
    bool negative = timestamp_ms < 0;
    uint32_t absTime = negative ? static_cast<uint32_t>(-timestamp_ms) : static_cast<uint32_t>(timestamp_ms);

    uint32_t minutes = absTime / 60000;
    uint32_t seconds = (absTime % 60000) / 1000;
    uint32_t millis = absTime % 1000;

    std::ostringstream ss;
    if (negative) ss << "-";
    ss << minutes << ":" << std::setw(2) << std::setfill('0') << seconds
       << "." << std::setw(3) << std::setfill('0') << millis;
    return ss.str();
}

std::string UIDeathRecapPanel::formatRelativeTime(int32_t offset_ms) {
    // Offsets are relative to the death itself, so nearly all values
    // are negative. Format as "-3.2s" or similar.
    bool negative = offset_ms < 0;
    uint32_t abs_ms = negative ? static_cast<uint32_t>(-offset_ms)
                                : static_cast<uint32_t>(offset_ms);
    uint32_t sec = abs_ms / 1000;
    uint32_t hundredths = (abs_ms % 1000) / 10;
    std::ostringstream ss;
    if (negative) ss << "-";
    ss << sec << "." << std::setw(2) << std::setfill('0') << hundredths << "s";
    return ss.str();
}

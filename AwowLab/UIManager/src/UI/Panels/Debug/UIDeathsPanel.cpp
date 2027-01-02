#include "UI/Panels/Debug/UIDeathsPanel.h"
#include "UI/Panels/Combat/DeathPick.h"
#include "UI/Panels/Combat/DeathView.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Core/ReplayLayout.h"
#include "UI/UIActorSelector.h"
#include "UI/SpellIconLoader.h"
#include "UI/SpellLinkOpener.h"
#include "../../Database/DeathDatabase.h"
#include "../../Database/CombatDatabase.h"
#include "../../Database/ResourceDatabase.h"
#include "Playback/PlaybackController.h"
#include "AwlUI/Format.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include <algorithm>

namespace T = awlui::theme;

namespace {

// How far before a death the analysis window reaches
constexpr int32_t kAnalysisWindowMs = 30000;
// Where the min event slider goes back to
constexpr float kDefaultMinEvent = 7.0f;

}  // namespace

UIDeathsPanel::UIDeathsPanel() = default;

void UIDeathsPanel::render(
    const DeathDatabase* deathDb,
    std::shared_ptr<PlaybackController> playback,
    UIActorSelector* actorSelector,
    const CombatDatabase* combatDb,
    const ResourceDatabase* resourceDb,
    const std::unordered_map<uint32_t, std::string>* spellNameMap,
    SpellIconLoader* iconLoader
) {
    // Cache dependencies for popup rendering
    combatDb_ = combatDb;
    resourceDb_ = resourceDb;
    spellNameMap_ = spellNameMap;
    iconLoader_ = iconLoader;
    pullStartMs_ = playback ? playback->getMinTime() : 0;

    if (!visible_) return;

    const awlui::ToolWindowFrame frame =
        replay::ReplayLayout::instance().beginPanel("deaths", L("common.deaths"), &visible_);
    if (!frame.shown) {
        replay::ReplayLayout::instance().endPanel();
        renderDeathBreakoutPopup();  // a window of its own
        return;
    }

    // The popup holds a copy of one death. If that death is no longer in the
    // database (another encounter loaded), its cached events are stale too.
    if (selectedDeath_) {
        bool stillPresent = false;
        if (deathDb) {
            for (const auto& death : deathDb->getAllDeaths()) {
                if (death.timestamp_ms == selectedDeath_->timestamp_ms &&
                    death.actor_guid == selectedDeath_->actor_guid) {
                    stillPresent = true;
                    break;
                }
            }
        }
        if (!stillPresent) {
            closeDeathBreakout();
        }
    }

    if (!deathDb || deathDb->getAllDeaths().empty()) {
        awlui::Muted(L("status.no_deaths"));
        replay::ReplayLayout::instance().endPanel();
        return;
    }

    auto playerDeaths = deathDb->getPlayerDeaths();

    if (playerDeaths.empty()) {
        awlui::Muted(L("status.no_player_deaths"));
        replay::ReplayLayout::instance().endPanel();
        return;
    }

    if (openFirstPending_) {
        openFirstPending_ = false;
        openDeathBreakout(playerDeaths.front());
    }

    const float s = awlui::Scale();
    const float width = frame.max.x - frame.min.x;
    awlui::MoveTo(frame.min);
    char count[64];
    std::snprintf(count, sizeof(count), L("format.player_deaths"), playerDeaths.size());
    awlui::SectionCaption(count, nullptr, T::TextMuted, width);

    // Time, player, and what killed them: the log's killing blow, or the
    // biggest hit in the two seconds before
    const float timeX = 8.0f * s;
    const float playerX = timeX + 80.0f * s;
    const float abilityX = playerX + std::max((width - playerX) * 0.5f, 60.0f * s);
    const float rowH = 24.0f * s;
    const float iconSize = 16.0f;
    const awlui::ColumnLabel labels[3] = {{L("common.time"), timeX},
                                          {L("common.player"), playerX},
                                          {L("common.ability"), abilityX}};
    awlui::ColumnLabels(labels, 3, width, 20.0f * s);

    const float areaH = std::max(frame.max.y - awlui::Cursor().y, rowH);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::BeginArea("##deaths_list", ImVec2(width, areaH), ImVec2(0.0f, 0.0f), true);
    const float rowW = awlui::Available().x;
    for (const auto* death : playerDeaths) {
        awlui::PushId(static_cast<int>(death->timestamp_ms));
        awlui::PushId(death->actor_guid.c_str());
        const awlui::RowState row = awlui::BeginRow("##death", rowW, rowH);
        const std::string timeStr = awlui::format::formatTimestamp(death->timestamp_ms - pullStartMs_);
        awlui::CellText(row, timeX, playerX - timeX - 6.0f * s, awlui::TextRole::Number, timeStr.c_str());
        awlui::CellText(row, playerX, abilityX - playerX - 6.0f * s, awlui::TextRole::Body, death->actor_name.c_str());

        uint32_t abilityId = 0;
        const char* ability = nullptr;
        if (!death->killing_spell_name.empty()) {
            ability = death->killing_spell_name.c_str();
        } else if (combatDb && spellNameMap) {
            // Query damage events in the 2 seconds before death
            int32_t startTime = (death->timestamp_ms > 2000) ? death->timestamp_ms - 2000 : 0;
            auto events = combatDb->getEventsForTarget(
                death->actor_guid, startTime, death->timestamp_ms, 50);

            int64_t highestDamage = 0;
            for (const auto& event : events) {
                if (event.is_damage && event.amount > highestDamage) {
                    highestDamage = event.amount;
                    abilityId = event.spell_id;
                }
            }
            if (abilityId == 1) {
                ability = L("common.melee");
            } else if (abilityId > 0) {
                // SpellNameDatabase for a reliable lookup
                ability = SPELL_NAME(abilityId);
            }
        }
        float textX = abilityX;
        if (abilityId > 1 && iconLoader) {
            if (ImTextureID icon = iconLoader->getSpellIcon(abilityId)) {
                awlui::CellIcon(row, abilityX, icon, iconSize * s);
                textX += (iconSize + 6.0f) * s;
            }
        }
        if (ability) {
            awlui::CellText(row, textX, rowW - textX - 4.0f * s, awlui::TextRole::Body, ability);
        } else {
            awlui::CellText(row, textX, rowW - textX - 4.0f * s, awlui::TextRole::Muted, L("deaths.unknown"));
        }

        if (row.clicked) {
            // Snap timeline to 4 seconds before death for slow-mo replay
            if (playback) {
                int32_t rewindTime = (death->timestamp_ms > 4000)
                    ? death->timestamp_ms - 4000
                    : playback->getMinTime();
                playback->setCurrentTime(rewindTime);
                playback->setSpeed(0.5f);  // 50% speed for slow-mo
                playback->play();          // Start playback
            }
            // Focus on the player who died
            if (actorSelector) {
                actorSelector->setSelectedActor(death->actor_guid);
            }
        }
        // Right-click opens the death analysis window
        if (awlui::ContextMenuOnRect(row.min, row.max)) {
            openDeathBreakout(death);
        }
        if (row.hovered) awlui::ShowTooltip(L("deaths.right_click_hint"));
        awlui::EndRow();
        awlui::PopId();
        awlui::PopId();
    }
    awlui::EndArea();
    awlui::PopSpacing();

    replay::ReplayLayout::instance().endPanel();

    // Render the popup window (if open)
    renderDeathBreakoutPopup();
}

void UIDeathsPanel::openDeathBreakout(const DeathEvent* death) {
    if (!death) return;

    selectedDeath_ = *death;
    showBreakoutPopup_ = true;

    // Query events for this death - full 30 seconds before death (no event limit)
    cachedEvents_.clear();
    if (combatDb_) {
        int32_t startTime = (death->timestamp_ms > kAnalysisWindowMs) ? death->timestamp_ms - kAnalysisWindowMs : 0;
        cachedEvents_ = combatDb_->getEventsForTarget(
            death->actor_guid,
            startTime,
            death->timestamp_ms,
            0  // No limit - let the filter decide what to show
        );
    }

    // Query health history for this death
    cachedHealthHistory_.clear();
    cachedMaxHealth_ = 0;
    if (resourceDb_) {
        auto allResources = resourceDb_->getAllResourcesForActor(death->actor_guid);
        int32_t startTime = (death->timestamp_ms > kAnalysisWindowMs) ? death->timestamp_ms - kAnalysisWindowMs : 0;

        // Filter to just the time window before death
        for (const auto& event : allResources) {
            if (event.timestamp_ms >= startTime && event.timestamp_ms <= death->timestamp_ms) {
                cachedHealthHistory_.push_back(event);
                if (event.max_health > cachedMaxHealth_) {
                    cachedMaxHealth_ = event.max_health;
                }
            }
        }
    }
}

void UIDeathsPanel::renderDeathBreakoutPopup() {
    if (!showBreakoutPopup_ || !selectedDeath_) return;

    // The player's name in the title; one place for every player's
    const float s = awlui::Scale();
    const std::string title = selectedDeath_->actor_name + " - " + L("common.death_analysis");
    ImVec2 min;
    ImVec2 max;
    if (awlui::BeginToolWindow(title.c_str(), &showBreakoutPopup_, ImVec2(520.0f * s, 520.0f * s), false, &min, &max,
                               "deathanalysis")) {
        const float width = max.x - min.x;
        awlui::MoveTo(min);

        // Who died and when, and what killed them
        {
            const ImVec2 at = awlui::Cursor();
            const float rowH = 22.0f * s;
            const float textY = at.y + (rowH - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f;
            const char* playerLabel = L("common.player");
            awlui::TextAt(ImVec2(at.x, textY), awlui::TextRole::Body, playerLabel, 0.0f, T::TextMuted);
            float x = at.x + awlui::TextWidth(awlui::TextRole::Body, playerLabel) + 8.0f * s;
            awlui::TextAt(ImVec2(x, textY), awlui::TextRole::Label, selectedDeath_->actor_name.c_str(),
                          width * 0.6f);
            x += std::min(awlui::TextWidth(awlui::TextRole::Label, selectedDeath_->actor_name.c_str()), width * 0.6f) +
                 10.0f * s;
            const std::string when = awlui::format::formatTimestamp(selectedDeath_->timestamp_ms - pullStartMs_);
            awlui::TextAt(ImVec2(x, at.y + (rowH - awlui::LineHeight(awlui::TextRole::NumberSmall)) * 0.5f),
                          awlui::TextRole::NumberSmall, when.c_str(), 0.0f, T::TextMuted);
            awlui::Reserve(ImVec2(width, rowH));
            if (!selectedDeath_->killing_spell_name.empty()) {
                const ImVec2 line = awlui::Cursor();
                const float lineY = line.y + (rowH - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f;
                const char* abilityLabel = L("deaths.killing_ability");
                awlui::TextAt(ImVec2(line.x, lineY), awlui::TextRole::Body, abilityLabel, 0.0f, T::TextMuted);
                const float nameX = line.x + awlui::TextWidth(awlui::TextRole::Body, abilityLabel) + 8.0f * s;
                awlui::TextAt(ImVec2(nameX, lineY), awlui::TextRole::Body, selectedDeath_->killing_spell_name.c_str(),
                              std::max(line.x + width - nameX, 1.0f), T::DeltaWorse);
                awlui::Reserve(ImVec2(width, rowH));
            }
        }

        // Event filter slider
        awlui::Gap(4.0f * s);
        {
            awlui::FormRowSpec row;
            row.label = L("deaths.filter_threshold");
            const awlui::FormRowFrame frame = awlui::FormRow(row, width);
            awlui::BeginRowValue(frame);
            awlui::SliderSpec slider;
            slider.lo = 0.0f;
            slider.hi = 20.0f;
            slider.step = 1.0f;
            slider.fmt = "%.0f%%";
            slider.width = std::min(frame.valueWidth, 260.0f * s);
            slider.resetTo = &kDefaultMinEvent;
            slider.tooltip = L("deaths.filter_tooltip");
            awlui::SliderFloat("##min_event", &eventFilterThreshold_, slider);
            awlui::EndRowValue();
        }

        // Health chart (top section)
        awlui::Gap(8.0f * s);
        awlui::SectionCaption(L("deaths.health_chart"), nullptr, T::TextMuted, width);
        renderHealthChart(width, 110.0f * s);

        // Event list (bottom section)
        awlui::Gap(8.0f * s);
        renderEventList();
    }
    awlui::EndToolWindow();

    if (!showBreakoutPopup_) {
        closeDeathBreakout();
    }
}

void UIDeathsPanel::closeDeathBreakout() {
    showBreakoutPopup_ = false;
    selectedDeath_.reset();
    cachedEvents_.clear();
    cachedHealthHistory_.clear();
}

void UIDeathsPanel::renderHealthChart(float width, float height) {
    if (cachedHealthHistory_.empty()) {
        awlui::Muted(L("deaths.no_health_data"));
        return;
    }
    const int32_t deathTime = selectedDeath_->timestamp_ms;
    const int32_t startTime = (deathTime > kAnalysisWindowMs) ? deathTime - kAnalysisWindowMs : 0;
    death_view::HealthTrack(cachedHealthHistory_, startTime, deathTime, width, height);
}

void UIDeathsPanel::renderEventList() {
    const float s = awlui::Scale();
    const float width = awlui::Available().x;

    // Count visible events when filtering is active
    bool filterActive = cachedMaxHealth_ > 0 && eventFilterThreshold_ > 0.0f;
    const TargetCombatEvent* const last = death_view::lastHit(cachedEvents_);
    auto isFilteredOut = [&](const TargetCombatEvent& event) {
        return &event != last && death_view::tooSmall(event, cachedMaxHealth_, eventFilterThreshold_);
    };
    char caption[96];
    if (filterActive) {
        const size_t visibleCount = static_cast<size_t>(std::count_if(
            cachedEvents_.begin(), cachedEvents_.end(), [&](const auto& e) { return !isFilteredOut(e); }));
        std::snprintf(caption, sizeof(caption), L("deaths.last_events_filtered_fmt"), visibleCount,
                      cachedEvents_.size());
    } else {
        std::snprintf(caption, sizeof(caption), L("deaths.last_events_fmt"), cachedEvents_.size());
    }
    awlui::SectionCaption(caption, nullptr, T::TextMuted, width);

    if (cachedEvents_.empty()) {
        awlui::Muted(L("deaths.no_events"));
        return;
    }

    awlui::FigureColumn columns[2] = {{L("common.time"), 76.0f * s}, {L("common.amount"), 72.0f * s}};
    const char* samples[2] = {"00:00.000", "-999.9K"};
    awlui::FitFigureColumns(columns, 2, samples);
    awlui::LedgerLineSpec probe;
    probe.iconSize = 16.0f;
    probe.icon = iconLoader_ ? ImTextureID{1} : ImTextureID{};
    awlui::FigureLabels(L("common.ability"), awlui::LedgerTextX(probe), columns, 2, width, 20.0f * s);

    // The rest of the window scrolls
    const float areaH = std::max(awlui::Available().y, 24.0f * s);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::BeginArea("##death_events", ImVec2(width, areaH), ImVec2(0.0f, 0.0f), true);
    const float rowW = awlui::Available().x;
    const ImU32 damageBar = awlui::MeterBarColour(T::DeltaWorse);
    const ImU32 healBar = awlui::MeterBarColour(T::Success);
    const auto& openSpellPage = ui::spellLinkOpener();
    for (size_t i = 0; i < cachedEvents_.size(); ++i) {
        const auto& event = cachedEvents_[i];
        // Filter out events below threshold percentage of max health
        if (isFilteredOut(event)) continue;

        // Health at this event, from the closest reading at or before it
        const float healthPct = death_view::healthAt(cachedHealthHistory_, event.timestamp_ms);

        const std::string timeStr = awlui::format::formatTimestamp(event.timestamp_ms - pullStartMs_);
        const std::string amountStr = (event.is_damage ? "-" : "+") + awlui::format::formatAmount(event.effective_amount);
        const char* figures[2] = {timeStr.c_str(), amountStr.c_str()};
        const ImVec4 colours[2] = {T::TextSecondary, event.is_damage ? T::DeltaWorse : T::Success};
        const bool smallFigures[2] = {true, false};

        const bool melee = event.spell_id == 0 || event.spell_id == 1;
        awlui::LedgerLineSpec line;
        line.iconSize = 16.0f;
        if (iconLoader_ && event.spell_id > 0) line.icon = iconLoader_->getSpellIcon(event.spell_id);
        // SpellNameDatabase for a reliable lookup
        line.text = melee ? L("common.melee") : SPELL_NAME(event.spell_id);
        line.tag = event.is_crit ? "*" : nullptr;
        line.figures = figures;
        line.figureColours = colours;
        line.smallFigures = smallFigures;
        // The health it left them on, as a bar behind the line
        line.barFraction = healthPct;
        line.barColour = event.is_damage ? damageBar : healBar;
        awlui::PushId(static_cast<int>(i));
        const awlui::LedgerLineResult row = awlui::LedgerLine("##event", line, columns, 2, rowW, 24.0f * s);
        awlui::PopId();
        if (row.clicked && !melee && awlui::CtrlHeld() && openSpellPage) openSpellPage(event.spell_id);
    }
    awlui::EndArea();
    awlui::PopSpacing();
}

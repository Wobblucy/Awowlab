#include "UI/Panels/Combat/UIAvoidanceBreakdownPanel.h"
#include "UI/Panels/Combat/MissTypeLabel.h"
#include "UI/ISpellIconRenderer.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include <algorithm>

namespace T = awlui::theme;

namespace {

// Same fallback pattern the meter panels use for spell names.
const char* avoidedSpellName(uint32_t spellId,
                             const std::string& providedName,
                             const std::unordered_map<uint32_t, std::string>* fallback) {
    if (!providedName.empty()) return providedName.c_str();
    if (fallback) {
        auto it = fallback->find(spellId);
        if (it != fallback->end() && !it->second.empty()) {
            return it->second.c_str();
        }
    }
    return providedName.c_str();  // empty
}

// One side's figure columns: what was avoided, and how many attacks
void avoidanceColumns(awlui::FigureColumn columns[2]) {
    const float s = awlui::Scale();
    columns[0] = {L("common.avoided"), 64.0f * s};
    columns[1] = {L("avoidance.col_count"), 48.0f * s};
    const char* samples[2] = {"999.9M", "9999"};
    awlui::FitFigureColumns(columns, 2, samples);
}

}  // namespace

void UIAvoidanceBreakdownPanel::open(const std::string& targetGuid,
                                     const std::string& targetName,
                                     const AvoidanceBreakdown& breakdown,
                                     uint32_t windowDuration_ms) {
    targetGuid_ = targetGuid;
    targetName_ = targetName;
    breakdown_ = breakdown;
    windowDuration_ms_ = windowDuration_ms;
    isOpen_ = true;
    shouldOpenPopup_ = true;
}

void UIAvoidanceBreakdownPanel::close() {
    isOpen_ = false;
    targetGuid_.clear();
    targetName_.clear();
    breakdown_ = {};
    windowDuration_ms_ = 0;
}

void UIAvoidanceBreakdownPanel::render(
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    awow::ISpellIconRenderer* iconLoader,
    const std::unordered_map<std::string, std::string>* combatGuidToName,
    const std::unordered_map<uint32_t, std::string>* spellNameFallback
) {
    if (!isOpen_) return;

    const float s = awlui::Scale();
    const bool focus = shouldOpenPopup_;
    shouldOpenPopup_ = false;

    ImVec2 min;
    ImVec2 max;
    if (awlui::BeginToolWindow(L("avoidance.title"), &isOpen_, ImVec2(900.0f * s, 650.0f * s), focus, &min, &max,
                               "avoidance")) {
        const float width = max.x - min.x;
        awlui::MoveTo(min);

        // Header: who, then what they avoided over the window
        const std::string& who = targetName_.empty() ? targetGuid_ : targetName_;
        awlui::TextIn(awlui::TextRole::Label, T::TextPrimary, who.c_str());
        awlui::Gap(4.0f * s);
        const std::string amount = awlui::format::formatAmount(breakdown_.total_amount);
        const std::string attacks = std::to_string(breakdown_.total_count);
        const std::string window = awlui::format::formatDuration(static_cast<int32_t>(windowDuration_ms_));
        const awlui::StatCell cells[3] = {{L("avoidance.damage_avoided"), amount.c_str()},
                                          {L("avoidance.attacks_avoided"), attacks.c_str()},
                                          {L("common.window"), window.c_str()}};
        awlui::StatCells(cells, windowDuration_ms_ > 0 ? 3 : 2, width);
        awlui::Gap(8.0f * s);

        // By enemy on the left, by spell on the right, each a ledger of bars
        const float footerH = T::ControlHeight * s + 8.0f * s;
        const float bodyH = std::max(max.y - footerH - awlui::Cursor().y, 120.0f * s);
        awlui::BeginArea("##avoidance_body", ImVec2(width, bodyH));
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        awlui::BeginSplitPane("##avoidance_split", (width - 16.0f * s) * 0.5f, true);

        awlui::FigureColumn columns[2];
        avoidanceColumns(columns);
        const float lineH = 22.0f * s;

        // Left pane: enemies who attacked.
        {
            const float paneW = awlui::Available().x;
            awlui::SectionCaption(L("avoidance.by_enemy"), nullptr, T::TextMuted, paneW);
            if (breakdown_.by_source.empty()) {
                awlui::Muted(L("avoidance.no_attackers"));
            } else {
                awlui::FigureLabels(nullptr, 0.0f, columns, 2, paneW, 20.0f * s);
                const int64_t maxAmount = std::max<int64_t>(1, breakdown_.by_source.front().amount);
                const uint32_t maxCount = std::max<uint32_t>(1, breakdown_.by_source.front().count);
                const bool useAmount = breakdown_.by_source.front().amount > 0;
                const ImU32 bar = awlui::MeterBarColour(T::DeltaWorse);
                int index = 0;
                for (const auto& source : breakdown_.by_source) {
                    // Resolve display name via provided name first, then
                    // the guidToName fallback maps like the meter does.
                    std::string name = source.source_name;
                    if (name.empty()) {
                        auto it = guidToName.find(std::string_view(source.source_guid));
                        if (it != guidToName.end()) name = std::string(it->second);
                        else if (combatGuidToName) {
                            auto it2 = combatGuidToName->find(source.source_guid);
                            if (it2 != combatGuidToName->end()) name = it2->second;
                        }
                    }
                    if (name.empty()) name = source.source_guid.substr(0, 16);

                    const std::string sourceAmount =
                        source.amount > 0 ? awlui::format::formatAmount(source.amount) : std::string();
                    const std::string sourceCount = std::to_string(source.count);
                    const char* figures[2] = {sourceAmount.c_str(), sourceCount.c_str()};
                    awlui::LedgerLineSpec line;
                    line.text = name.c_str();
                    line.figures = figures;
                    line.barFraction = useAmount
                        ? static_cast<float>(source.amount) / static_cast<float>(maxAmount)
                        : static_cast<float>(source.count) / static_cast<float>(maxCount);
                    line.barColour = bar;
                    awlui::PushId(index++);
                    awlui::LedgerLine("##source", line, columns, 2, paneW, lineH);
                    awlui::PopId();
                }
            }
        }

        awlui::SplitPaneRight();

        // Right pane: spells that were avoided.
        {
            const float paneW = awlui::Available().x;
            awlui::SectionCaption(L("avoidance.by_spell"), nullptr, T::TextMuted, paneW);
            if (breakdown_.by_spell.empty()) {
                awlui::Muted(L("avoidance.no_spells"));
            } else {
                awlui::LedgerLineSpec probe;
                probe.iconSize = 16.0f;
                probe.icon = iconLoader ? ImTextureID{1} : ImTextureID{};
                awlui::FigureLabels(nullptr, awlui::LedgerTextX(probe), columns, 2, paneW, 20.0f * s);
                const int64_t maxAmount = std::max<int64_t>(1, breakdown_.by_spell.front().amount);
                const uint32_t maxCount = std::max<uint32_t>(1, breakdown_.by_spell.front().count);
                const bool useAmount = breakdown_.by_spell.front().amount > 0;
                const ImU32 bar = awlui::MeterBarColour(T::Info);
                int index = 0;
                for (const auto& spell : breakdown_.by_spell) {
                    const char* name = avoidedSpellName(spell.spell_id, spell.spell_name, spellNameFallback);
                    std::string nameStr;
                    if (!name || *name == '\0') {
                        if (spell.spell_id == 0 || spell.spell_id == 1) nameStr = L("common.melee");
                        else nameStr = std::to_string(spell.spell_id);
                        name = nameStr.c_str();
                    }

                    const std::string spellAmount =
                        spell.amount > 0 ? awlui::format::formatAmount(spell.amount) : std::string();
                    const std::string spellCount = std::to_string(spell.count);
                    const char* figures[2] = {spellAmount.c_str(), spellCount.c_str()};
                    awlui::LedgerLineSpec line;
                    line.iconSize = 16.0f;
                    if (iconLoader && spell.spell_id > 1) line.icon = iconLoader->getSpellIcon(spell.spell_id);
                    line.text = name;
                    line.figures = figures;
                    line.barFraction = useAmount
                        ? static_cast<float>(spell.amount) / static_cast<float>(maxAmount)
                        : static_cast<float>(spell.count) / static_cast<float>(maxCount);
                    line.barColour = bar;
                    line.ownTooltip = !spell.per_type.empty();
                    awlui::PushId(index++);
                    const awlui::LedgerLineResult row = awlui::LedgerLine("##spell", line, columns, 2, paneW, lineH);
                    awlui::PopId();

                    // Hover shows the split by how it was avoided
                    if (row.hovered && !spell.per_type.empty() && awlui::BeginRichTooltipNow()) {
                        awlui::Label(name);
                        const awlui::MiniTableColumn split[2] = {{L("avoidance.col_count"), 180.0f * s},
                                                                 {L("common.avoided"), 250.0f * s}};
                        awlui::MiniTableHeader(split, 2, 20.0f * s);
                        for (const auto& type : spell.per_type) {
                            const std::string typeCount = std::to_string(type.count);
                            const std::string typeAmount =
                                type.amount > 0 ? awlui::format::formatAmount(type.amount) : std::string();
                            const char* values[2] = {typeCount.c_str(), typeAmount.c_str()};
                            awlui::MiniTableRow(missTypeLabel(type.type), values, split, 2, true, 20.0f * s);
                        }
                        awlui::EndRichTooltip();
                    }
                }
            }
        }

        awlui::EndSplitPane();
        awlui::PopSpacing();
        awlui::EndArea();

        awlui::MoveTo(ImVec2(min.x, max.y - T::ControlHeight * s));
        awlui::StripButton closeButton;
        closeButton.label = L("btn.close");
        if (awlui::ButtonRow("##avoidance_footer", &closeButton, 1, width) == 0) {
            close();
        }
        // Capture the actual laid-out size for OverlayApplication's
        // auto-grow.
        lastMeasuredSize_ = awlui::ToolWindowSize();
    }
    awlui::EndToolWindow();

    // The user clicked the window's [x] - keep close() in sync.
    if (!isOpen_) {
        close();
    }
}

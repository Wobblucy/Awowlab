#include "UI/Panels/Cooldowns/UIRaidCooldownPanel.h"
#include "UI/Panels/Cooldowns/CooldownIcons.h"
#include "Core/ReplayLayout.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "UI/PullRoster.h"
#include "UI/SpellContextMenu.h"
#include "UI/SpellPlacesModel.h"
#include "UI/Benchmark/SpellRoleNames.h"
#include "Database/SpellCastDatabase.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"

#include <algorithm>
#include <cmath>

namespace raid_cd_panel {

namespace T = awlui::theme;
using awlui::TextRole;
using spell_places::RaidCdGroup;

// Seek to a little before a cooldown's last use, as the band does for boss casts
constexpr int32_t kWatchBeforeMs = 3000;
constexpr float kIcon = 22.0f;
constexpr float kIconGap = 4.0f;
constexpr float kRaidRowHeight = 28.0f;

const char* const kGroupTitleKeys[] = {"panel.raid_cd1", "panel.raid_cd2", "panel.raid_cd3"};
const char* const kTabKeys[] = {"raidcd.tab_major", "raidcd.tab_minor", "common.utility"};
const char* const kNobodyKeys[] = {"raidcd.nobody_major", "raidcd.nobody_minor", "raidcd.nobody_utility"};
const char* const kRoleCaptionKeys[] = {"common.tanks", "common.healers", "common.damage"};

RaidCdGroup groupAt(int index) {
    return index == 0 ? RaidCdGroup::Major : index == 1 ? RaidCdGroup::Minor : RaidCdGroup::Utility;
}

// A player's spells under one tab, in the panels' order
std::vector<uint32_t> spellsUnder(const pull_roster::Player& player, RaidCdGroup group) {
    std::vector<uint32_t> spells;
    for (uint32_t spellId :
         spell_places::PlacesCache::instance().castSpellsIn(player.guid, player.specId, spell_places::Place::RaidCds)) {
        if (spell_places::raidCdGroupOf(player.specId, spellId) == group) spells.push_back(spellId);
    }
    return spells;
}

}  // namespace raid_cd_panel

using namespace raid_cd_panel;

UIRaidCooldownPanel::UIRaidCooldownPanel(int fixedGroup) : fixedGroup_(fixedGroup) {
    if (fixedGroup_ > 0) tab_ = fixedGroup_ - 1;
}

void UIRaidCooldownPanel::render(const Inputs& in) {
    if (!visible_) return;
    auto& layout = replay::ReplayLayout::instance();
    const std::string key = fixedGroup_ == 0 ? std::string("raidcds") : "raidcd" + std::to_string(fixedGroup_);
    const char* title = fixedGroup_ == 0 ? L("common.raid_cooldowns") : L(kGroupTitleKeys[fixedGroup_ - 1]);
    const awlui::ToolWindowFrame frame = layout.beginPanel(key.c_str(), title, &visible_);
    if (!frame.shown) {
        layout.endPanel();
        return;
    }
    const float s = awlui::Scale();
    const float width = frame.max.x - frame.min.x;
    const float narrow = awlui::DisplaySize().x / s < 1200.0f;
    const float nameW = (narrow ? 84.0f : 100.0f) * s;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::MoveTo(frame.min);

    const pull_roster::Roster& roster = pull_roster::rosterFor(in.casts, in.colours, in.names);
    spell_places::PlacesCache::instance().setPull(in.casts);

    // Each player's spells in each group, and how many players have any
    std::vector<std::vector<uint32_t>> perPlayer[3];
    int counts[3] = {0, 0, 0};
    for (int g = 0; g < 3; ++g) {
        if (fixedGroup_ > 0 && g != fixedGroup_ - 1) continue;
        perPlayer[g].reserve(roster.players.size());
        for (const pull_roster::Player& player : roster.players) {
            perPlayer[g].push_back(spellsUnder(player, groupAt(g)));
            if (!perPlayer[g].back().empty()) ++counts[g];
        }
    }

    // The tabs, and the ⋯ menu at the right of their row
    const float rowTop = awlui::Cursor().y;
    const float moreW = awlui::theme::ControlHeight * s;
    if (fixedGroup_ == 0) {
        const char* labels[3] = {L(kTabKeys[0]), L(kTabKeys[1]), L(kTabKeys[2])};
        const std::string countText[3] = {std::to_string(counts[0]), std::to_string(counts[1]),
                                          std::to_string(counts[2])};
        const char* countPtrs[3] = {countText[0].c_str(), countText[1].c_str(), countText[2].c_str()};
        awlui::CountTabs("##raidcd_tabs", labels, countPtrs, 3, &tab_, nullptr, width);
        if (awlui::WindowFocused() && awlui::KeysFree()) {
            if (awlui::KeyPressed(ImGuiKey_LeftArrow)) tab_ = (tab_ + 2) % 3;
            if (awlui::KeyPressed(ImGuiKey_RightArrow)) tab_ = (tab_ + 1) % 3;
        }
    }
    const float tabsBottom = fixedGroup_ == 0 ? awlui::Cursor().y : rowTop;
    awlui::MoveTo(ImVec2(frame.max.x - moreW, rowTop + (fixedGroup_ == 0 ? (tabsBottom - rowTop - moreW) * 0.5f : 0.0f)));
    const char* menuId = "##raidcd_more_menu";
    if (awlui::IconButton("##raidcd_more", awlui::icons::More, nullptr, awlui::MenuOpen(menuId))) {
        awlui::OpenMenu(menuId);
    }
    if (awlui::BeginMenuPopup(menuId, awlui::MenuAlign::Right)) {
        if (awlui::MenuItem(L("raidcd.pick"))) pickSpells_ = std::string();
        if (in.free) {
            awlui::MenuSeparator();
            if (fixedGroup_ == 0 && awlui::MenuItem(L("raidcd.split"))) split_ = true;
            if (fixedGroup_ > 0 && awlui::MenuItem(L("raidcd.join"))) join_ = true;
        }
        awlui::EndMenuPopup();
    }
    const float bodyTop = fixedGroup_ == 0 ? tabsBottom + 8.0f * s : rowTop + moreW + 4.0f * s;
    const int group = fixedGroup_ > 0 ? fixedGroup_ - 1 : tab_;

    const float footerH = roster.unknownSpecs > 0 ? 22.0f * s : 0.0f;
    awlui::MoveTo(ImVec2(frame.min.x, bodyTop));
    const float bodyH = std::max(frame.max.y - bodyTop - footerH, 1.0f);
    awlui::BeginArea("##raidcd_body", ImVec2(width, bodyH));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));

    if (counts[group] == 0) {
        const ImVec2 min = awlui::Cursor();
        const std::string nobody = L(kNobodyKeys[group]);
        if (awlui::EmptyNote("##raidcd_empty", nobody.c_str(), nullptr, L("raidcd.pick"), min,
                             ImVec2(min.x + width, min.y + std::min(bodyH, 120.0f * s)))) {
            pickSpells_ = std::string();
        }
    }

    const float iconSize = kIcon * s;
    const float gap = kIconGap * s;
    const float iconsLeft = nameW + 8.0f * s;
    const int perLine = std::max(1, static_cast<int>((width - iconsLeft - 8.0f * s + gap) / (iconSize + gap)));
    std::vector<awlui::SpellIconSpec> specs;
    int captionRole = -1;
    struct Hover {
        size_t player = 0;
        uint32_t spellId = 0;
        awlui::SpellIconSpec icon;
        ImVec2 min;
        ImVec2 max;
    };
    std::optional<Hover> hovered;
    for (size_t p = 0; p < roster.players.size() && counts[group] > 0; ++p) {
        const pull_roster::Player& player = roster.players[p];
        const std::vector<uint32_t>& spells = perPlayer[group][p];
        if (spells.empty()) continue;
        const int role = static_cast<int>(player.role);
        if (role != captionRole) {
            captionRole = role;
            int inRole = 0;
            for (size_t q = 0; q < roster.players.size(); ++q) {
                if (static_cast<int>(roster.players[q].role) == role && !perPlayer[group][q].empty()) ++inRole;
            }
            awlui::Reserve(ImVec2(width, 4.0f * s));
            awlui::SectionCaption(L(kRoleCaptionKeys[role]), std::to_string(inRole).c_str(), T::TextMuted, width);
        }
        const int lines = (static_cast<int>(spells.size()) + perLine - 1) / perLine;
        const float rowH = std::max(kRaidRowHeight * s, static_cast<float>(lines) * (iconSize + gap) + 2.0f * s);
        const int32_t died = pull_roster::deadSince(in.deaths, in.casts, player.guid, in.nowMs);
        const bool dead = died >= 0;
        awlui::PushId(player.guid.c_str());
        const awlui::RowState row = awlui::BeginRow("##player", width, rowH);
        ImVec4 nameColour = player.colour;
        if (dead) nameColour.w = 0.45f;
        const float nameY = row.min.y + (kRaidRowHeight * s - awlui::LineHeight(TextRole::Body)) * 0.5f;
        awlui::TextAt(ImVec2(row.min.x + 4.0f * s, nameY), TextRole::Body, player.name.c_str(), nameW - 4.0f * s,
                      nameColour);
        const bool overName = row.hovered && awlui::MouseIn(row.min, ImVec2(row.min.x + nameW, row.min.y + kRaidRowHeight * s));
        if (overName && awlui::TextWidth(TextRole::Body, player.name.c_str()) > nameW - 4.0f * s) {
            awlui::ShowTooltip(player.name.c_str());
        }
        if (row.clicked && overName) select_ = player.guid;

        cooldown_icons::build(player.guid, spells, in.casts, in.auras, in.icons, in.nowMs, kIcon, dead, specs);
        for (size_t i = 0; i < specs.size(); ++i) {
            const int line = static_cast<int>(i) / perLine;
            const int col = static_cast<int>(i) % perLine;
            const ImVec2 at(row.min.x + iconsLeft + static_cast<float>(col) * (iconSize + gap),
                            row.min.y + (kRaidRowHeight * s - iconSize) * 0.5f + static_cast<float>(line) * (iconSize + gap));
            awlui::PushId(static_cast<int>(spells[i]));
            const awlui::SpellIconResult icon = awlui::SpellIconAt("##cd", at, specs[i]);
            awlui::PopId();
            if (icon.hovered) hovered = Hover{p, spells[i], specs[i], icon.min, icon.max};
            const cooldown_icons::Use use =
                icon.clicked || icon.hovered ? cooldown_icons::usesOf(player.guid, spells[i], in.casts, in.nowMs)
                                             : cooldown_icons::Use{};
            if (icon.clicked && use.lastMs >= 0) seek_ = std::max(in.pullStartMs, use.lastMs - kWatchBeforeMs);
            const char* spellName = SPELL_NAME(spells[i]);
            SpellContextMenu::checkAndShowRect(spells[i], spellName && spellName[0] ? spellName : "?",
                                               use.lastMs, false, icon.min, icon.max, {}, player.guid);
        }
        if (dead) {
            const float after = iconsLeft + static_cast<float>(std::min<int>(static_cast<int>(specs.size()), perLine)) *
                                                (iconSize + gap) + 4.0f * s;
            awlui::TextAt(ImVec2(row.min.x + after, row.min.y + (kRaidRowHeight * s - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                          TextRole::Caption, L("raidcd.dead"), 0.0f, T::TextMuted);
        }
        awlui::EndRow();
        awlui::PopId();
    }
    awlui::PopSpacing();
    awlui::EndArea();

    // Players whose spec the log doesn't give are left out, and said so
    if (roster.unknownSpecs > 0) {
        const std::string note = LF("raidcd.spec_unknown_fmt", roster.unknownSpecs);
        awlui::TextAt(ImVec2(frame.min.x + 4.0f * s, frame.max.y - footerH + 4.0f * s), TextRole::Caption, note.c_str(),
                      width - 8.0f * s, T::TextMuted);
    }

    // The hovered icon's tooltip, beside the panel
    if (hovered && !SpellContextMenu::isPopupOpen()) {
        const pull_roster::Player& player = roster.players[hovered->player];
        const char* spellName = SPELL_NAME(hovered->spellId);
        const cooldown_icons::Use use = cooldown_icons::usesOf(player.guid, hovered->spellId, in.casts, in.nowMs);
        if (awlui::BeginRichTooltipLeftOf(ImVec2(frame.min.x - 16.0f * s, hovered->min.y - 8.0f * s), 320.0f * s)) {
            const float nameW2 = awlui::TextWidth(TextRole::Label, spellName && spellName[0] ? spellName : "?");
            const ImVec2 at = awlui::Cursor();
            awlui::TextAt(at, TextRole::Label, spellName && spellName[0] ? spellName : "?");
            awlui::TextAt(ImVec2(at.x + nameW2 + 8.0f * s, at.y), TextRole::Body, player.name.c_str(), 0.0f, player.colour);
            awlui::Reserve(ImVec2(1.0f, awlui::LineHeight(TextRole::Label)));
            awlui::Text(TextRole::Body, "%s", cooldown_icons::stateLine(hovered->icon, use, in.pullStartMs).c_str());
            awlui::Divider(4.0f * s);
            const char* roleName = L(benchmark_ui::castRoleKey(spell_places::castRoleOf(player.specId, hovered->spellId)));
            const bool yours = spell_places::SpellPlaces::instance().isYours(
                player.specId, hovered->spellId, spell_places::castDefault(player.specId, hovered->spellId),
                spell_places::kCastPlaces);
            awlui::Text(TextRole::Muted, "%s",
                        LF(yours ? "raidcd.tip_yours_fmt" : "raidcd.tip_from_roles_fmt", roleName).c_str());
            awlui::Text(TextRole::Muted, "%s", L(use.count > 0 ? "raidcd.tip_click" : "raidcd.tip_not_used"));
            awlui::EndRichTooltip();
        }
    }
    awlui::PopSpacing();
    layout.endPanel();
}

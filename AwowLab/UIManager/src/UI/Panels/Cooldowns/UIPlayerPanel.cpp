#include "UI/Panels/Cooldowns/UIPlayerPanel.h"
#include "UI/Panels/Cooldowns/CooldownIcons.h"
#include "Core/ReplayLayout.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "UI/PullRoster.h"
#include "UI/SpellContextMenu.h"
#include "UI/SpellIconLoader.h"
#include "UI/SpellPlacesModel.h"
#include "Color/ActorColorGenerator.h"
#include "Database/SpellCastDatabase.h"
#include "Parser/SpecializationColors.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace player_panel {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr float kCooldownIcon = 30.0f;
constexpr float kCooldownGap = 5.0f;
constexpr float kGcdRow = 26.0f;
constexpr float kOffGcdRow = 20.0f;
constexpr float kAxisRow = 14.0f;
// A click on a recent cast plays from a second before it
constexpr int32_t kPlayerWatchBeforeCastMs = 1000;
const int kWindowChoices[] = {5, 8, 15};

// "2:38.9"
std::string clockTenths(int32_t ms) {
    const int32_t a = std::abs(ms);
    char text[24];
    std::snprintf(text, sizeof(text), "%s%d:%02d.%d", ms < 0 ? "-" : "", a / 60000, (a / 1000) % 60, (a / 100) % 10);
    return text;
}

}  // namespace player_panel

using namespace player_panel;

float UIPlayerPanel::renderNobody(const Inputs& in, float width) {
    const float s = awlui::Scale();
    const float top = awlui::Cursor().y;
    awlui::Subheading(L("player.nobody"));
    awlui::PushWrapWidth(width);
    awlui::TextWrapped(TextRole::Muted, "%s", L("player.nobody_hint"));
    awlui::PopWrapWidth();
    awlui::Reserve(ImVec2(width, 8.0f * s));
    const pull_roster::Roster& roster = pull_roster::rosterFor(in.casts, in.colours, in.names);
    std::vector<const char*> names;
    std::vector<ImVec4> colours;
    for (const pull_roster::Player& player : roster.players) {
        names.push_back(player.name.c_str());
        colours.push_back(player.colour);
    }
    const int picked = awlui::NameChips("##players", names.data(), colours.data(), static_cast<int>(names.size()), width);
    if (picked >= 0) select_ = roster.players[static_cast<size_t>(picked)].guid;
    return awlui::Cursor().y - top;
}

void UIPlayerPanel::render(const Inputs& in) {
    if (!visible_) return;
    const float s = awlui::Scale();
    auto& layout = replay::ReplayLayout::instance();
    // The content's height, but a long list of names scrolls rather than
    // squeezing the raid frames above it
    float wanted = lastHeight_ > 0.0f ? lastHeight_ / s + awlui::ToolWindowTitleHeight() / s + 16.0f : 0.0f;
    if (!in.guid || in.guid->empty()) wanted = std::min(wanted, 280.0f);
    const awlui::ToolWindowFrame frame = layout.beginPanel("player", L("panel.player"), &visible_, wanted);
    if (!frame.shown) {
        layout.endPanel();
        return;
    }
    const float width = frame.max.x - frame.min.x;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::MoveTo(frame.min);
    awlui::BeginArea("##player_body", ImVec2(width, frame.max.y - frame.min.y));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float top = awlui::Cursor().y;

    if (!in.guid || in.guid->empty()) {
        renderNobody(in, width);
    } else {
        const std::string& guid = *in.guid;
        const uint16_t specId = in.colours ? in.colours->getSpecId(guid) : 0;
        const bool isPlayer = specId != 0;
        std::string name;
        if (in.names) {
            if (const auto it = in.names->find(guid); it != in.names->end()) name = std::string(it->second);
        }
        if (name.empty() && in.colours) name = std::string(in.colours->getActorName(guid));
        name = awlui::format::playerName(name.empty() ? guid : name);
        ImVec4 colour = T::TextPrimary;
        if (isPlayer) {
            const parser::ClassColor c = parser::getColorFromSpecId(specId);
            colour = T::ClassTextColour(ImVec4(c.rf(), c.gf(), c.bf(), 1.0f));
        }

        // The head: name, spec, and the ⋯ menu
        const float headH = 28.0f * s;
        const ImVec2 head = awlui::Cursor();
        const float moreW = T::ControlHeight * s;
        const float nameW = std::min(awlui::TextWidth(TextRole::Subheading, name.c_str()), width - moreW - 8.0f * s);
        awlui::TextAt(ImVec2(head.x, head.y + (headH - awlui::LineHeight(TextRole::Subheading)) * 0.5f),
                      TextRole::Subheading, name.c_str(), nameW, colour);
        const int32_t died = pull_roster::deadSince(in.deaths, in.casts, guid, in.nowMs);
        std::string detail = isPlayer ? pull_roster::specLabel(specId) : std::string(L("player.not_player"));
        if (died >= 0) {
            detail = LF("player.dead_at_fmt", awlui::format::formatDuration(died - in.pullStartMs).c_str());
        }
        const float detailX = head.x + nameW + 8.0f * s;
        awlui::TextAt(ImVec2(detailX, head.y + (headH - awlui::LineHeight(TextRole::Body)) * 0.5f), TextRole::Body,
                      detail.c_str(), std::max(head.x + width - moreW - 8.0f * s - detailX, 1.0f), T::TextMuted);
        awlui::MoveTo(ImVec2(head.x + width - moreW, head.y));
        const char* menuId = "##player_more_menu";
        if (awlui::IconButton("##player_more", awlui::icons::More, nullptr, awlui::MenuOpen(menuId))) {
            awlui::OpenMenu(menuId);
        }
        if (awlui::BeginMenuPopup(menuId, awlui::MenuAlign::Right)) {
            if (isPlayer && awlui::MenuItem(L("raidcd.pick"))) pickSpells_ = guid;
            if (awlui::MenuItem(L("ctx.follow"))) follow_ = true;
            const std::string current = LF("player.recent_window_fmt", windowSeconds_);
            if (awlui::BeginSubMenu(L("player.show_last"), true, current.c_str())) {
                for (int seconds : kWindowChoices) {
                    const std::string label = LF("player.recent_window_fmt", seconds);
                    if (awlui::MenuRadio(label.c_str(), windowSeconds_ == seconds)) windowSeconds_ = seconds;
                }
                awlui::EndSubMenu();
            }
            awlui::EndMenuPopup();
        }
        awlui::MoveTo(ImVec2(head.x, head.y + headH + 4.0f * s));

        // Cooldowns: the spells whose Cooldowns place is on
        spell_places::PlacesCache::instance().setPull(in.casts);
        std::vector<uint32_t> cooldowns;
        if (isPlayer) {
            cooldowns = spell_places::PlacesCache::instance().castSpellsIn(guid, specId, spell_places::Place::Cooldowns);
        }
        awlui::SectionCaption(L("common.cooldowns"), std::to_string(cooldowns.size()).c_str(), T::TextMuted, width);
        awlui::Reserve(ImVec2(width, 4.0f * s));
        if (!isPlayer) {
            awlui::Text(TextRole::Caption, "%s", L("player.roles_players_only"));
        }
        std::vector<awlui::SpellIconSpec> icons;
        cooldown_icons::build(guid, cooldowns, in.casts, in.auras, in.icons, in.nowMs, kCooldownIcon, died >= 0, icons);
        float gridH = 0.0f;
        const ImVec2 gridAt = awlui::Cursor();
        const int hoveredIcon = awlui::SpellIconGrid("##cooldowns", icons.data(), static_cast<int>(icons.size()), width,
                                                     kCooldownGap * s, &gridH);
        // Where each icon of the grid sits, for the menu and the click
        {
            float x = gridAt.x;
            float y = gridAt.y;
            const float size = kCooldownIcon * s;
            for (size_t i = 0; i < icons.size(); ++i) {
                if (x > gridAt.x && x + size > gridAt.x + width + 0.5f) {
                    x = gridAt.x;
                    y += size + kCooldownGap * s;
                }
                const ImVec2 a(x, y);
                const ImVec2 b(x + size, y + size);
                const char* spellName = SPELL_NAME(cooldowns[i]);
                const bool over = static_cast<int>(i) == hoveredIcon;
                const cooldown_icons::Use use = over ? cooldown_icons::usesOf(guid, cooldowns[i], in.casts, in.nowMs)
                                                     : cooldown_icons::Use{};
                SpellContextMenu::checkAndShowRect(cooldowns[i], spellName && spellName[0] ? spellName : "?",
                                                   use.lastMs, false, a, b, {}, guid);
                if (over && awlui::MouseClicked() && use.lastMs >= 0) {
                    seek_ = std::max(in.pullStartMs, use.lastMs - 3000);
                }
                if (over && !SpellContextMenu::isPopupOpen()) {
                    const std::string tip = std::string(spellName && spellName[0] ? spellName : "?") + "\n" +
                                            cooldown_icons::stateLine(icons[i], use, in.pullStartMs);
                    awlui::ShowTooltip(tip.c_str());
                }
                x += size + kCooldownGap * s;
            }
        }
        awlui::Reserve(ImVec2(width, 10.0f * s));

        // Recent casts on a lane that ends at the playhead
        const std::string window = LF("player.recent_window_fmt", windowSeconds_);
        awlui::SectionCaption(L("player.recent"), window.c_str(), T::TextMuted, width);
        awlui::Reserve(ImVec2(width, 4.0f * s));
        const ImVec2 laneAt = awlui::Cursor();
        const int32_t windowMs = windowSeconds_ * 1000;
        awlui::PullAxis axis;
        axis.x0 = laneAt.x + 12.0f * s;
        axis.x1 = laneAt.x + width - 4.0f * s;
        axis.lengthMs = windowMs;
        axis.startMs = in.nowMs - in.pullStartMs - windowMs;
        const float gcdTop = laneAt.y;
        const float offTop = gcdTop + kGcdRow * s + 4.0f * s;
        const float laneBottom = offTop + kOffGcdRow * s;
        awlui::FillRect(ImVec2(laneAt.x, gcdTop), ImVec2(laneAt.x + width, gcdTop + kGcdRow * s), T::Surface2, 3.0f * s);
        ImVec4 offFill = T::Surface2;
        offFill.w *= 0.6f;
        awlui::FillRect(ImVec2(laneAt.x, offTop), ImVec2(laneAt.x + width, laneBottom), offFill, 3.0f * s);
        for (int32_t t = axis.startMs - axis.startMs % 2000; t <= axis.startMs + windowMs; t += 2000) {
            if (t <= axis.startMs) continue;
            awlui::LineV(ImVec2(axis.xAt(t), gcdTop), laneBottom - gcdTop, T::Divider);
        }

        std::vector<awlui::LaneIcon> gcdIcons;
        std::vector<awlui::LaneIcon> offIcons;
        std::vector<const SpellCastEvent*> gcdCasts;
        std::vector<const SpellCastEvent*> offCasts;
        if (in.casts) {
            const auto& all = in.casts->getAllActorCasts();
            if (const auto it = all.find(guid); it != all.end()) {
                for (const SpellCastEvent& cast : it->second) {
                    const int32_t at = (cast.start_timestamp_ms > 0 ? cast.start_timestamp_ms : cast.end_timestamp_ms);
                    if (at > in.nowMs || at < in.nowMs - windowMs) continue;
                    if (cast.spell_id <= 1 || (died >= 0 && at > died)) continue;
                    if (isPlayer && !spell_places::castShows(specId, cast.spell_id, spell_places::Place::Recent)) {
                        continue;
                    }
                    awlui::LaneIcon icon;
                    icon.ms = at - in.pullStartMs;
                    icon.icon = in.icons ? in.icons->getSpellIcon(cast.spell_id) : ImTextureID{};
                    if (cast.gcd_ms > 0) {
                        gcdIcons.push_back(icon);
                        gcdCasts.push_back(&cast);
                    } else {
                        offIcons.push_back(icon);
                        offCasts.push_back(&cast);
                    }
                }
            }
        }
        // None of these is still to come, so none is dimmed
        const int32_t undimmed = axis.startMs - 1;
        ImVec2 hitMin;
        ImVec2 hitMax;
        const SpellCastEvent* hoveredCast = nullptr;
        const int overGcd = awlui::IconLane(axis, gcdTop + 2.0f * s, kGcdRow * s - 4.0f * s, 1, 22.0f * s,
                                            gcdIcons.data(), static_cast<int>(gcdIcons.size()), undimmed, &hitMin,
                                            &hitMax);
        if (overGcd >= 0) hoveredCast = gcdCasts[static_cast<size_t>(overGcd)];
        ImVec2 offMin;
        ImVec2 offMax;
        const int overOff = awlui::IconLane(axis, offTop + 2.0f * s, kOffGcdRow * s - 4.0f * s, 1, 16.0f * s,
                                            offIcons.data(), static_cast<int>(offIcons.size()), undimmed, &offMin,
                                            &offMax);
        if (overOff >= 0) {
            hoveredCast = offCasts[static_cast<size_t>(overOff)];
            hitMin = offMin;
            hitMax = offMax;
        }
        // The playhead is the lane's right edge
        awlui::LineV(ImVec2(axis.x1, gcdTop - 2.0f * s), laneBottom - gcdTop + 4.0f * s, T::TextPrimary);
        if (gcdIcons.empty() && offIcons.empty()) {
            const char* none = L("player.no_casts_yet");
            awlui::TextAt(ImVec2(laneAt.x + (width - awlui::TextWidth(TextRole::Caption, none)) * 0.5f,
                                 gcdTop + (kGcdRow * s - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                          TextRole::Caption, none, 0.0f, T::TextMuted);
        }
        if (hoveredCast) {
            const int32_t at = hoveredCast->start_timestamp_ms > 0 ? hoveredCast->start_timestamp_ms
                                                                   : hoveredCast->end_timestamp_ms;
            const char* spellName = SPELL_NAME(hoveredCast->spell_id);
            SpellContextMenu::checkAndShowRect(hoveredCast->spell_id, spellName && spellName[0] ? spellName : "?", at,
                                               false, hitMin, hitMax, {}, guid);
            if (!SpellContextMenu::isPopupOpen()) {
                const std::string tip = LF("player.cast_tip_fmt", spellName && spellName[0] ? spellName : "?",
                                           static_cast<double>(in.nowMs - at) / 1000.0,
                                           clockTenths(at - in.pullStartMs).c_str());
                awlui::ShowTooltip(tip.c_str());
            }
            if (awlui::MouseClicked()) seek_ = std::max(in.pullStartMs, at - kPlayerWatchBeforeCastMs);
        }
        // "-8 s", "-4 s" and "now" under the lane
        {
            const float labelY = laneBottom + 2.0f * s;
            const std::string oldest = LF("player.ago_fmt", windowSeconds_);
            const std::string mid = LF("player.ago_fmt", windowSeconds_ / 2);
            const char* nowText = L("player.now");
            awlui::TextAt(ImVec2(axis.x0, labelY), TextRole::Caption, oldest.c_str(), 0.0f, T::TextDisabled);
            const float midX = axis.xAt(axis.startMs + windowMs / 2) - awlui::TextWidth(TextRole::Caption, mid.c_str()) * 0.5f;
            awlui::TextAt(ImVec2(midX, labelY), TextRole::Caption, mid.c_str(), 0.0f, T::TextDisabled);
            awlui::TextAt(ImVec2(axis.x1 - awlui::TextWidth(TextRole::Caption, nowText), labelY), TextRole::Caption,
                          nowText, 0.0f, T::TextDisabled);
        }
        awlui::MoveTo(ImVec2(laneAt.x, laneBottom + 2.0f * s + kAxisRow * s + 4.0f * s));
        awlui::Reserve(ImVec2(width, 1.0f));
    }
    lastHeight_ = awlui::Cursor().y - top;
    awlui::PopSpacing();
    awlui::EndArea();
    awlui::PopSpacing();
    layout.endPanel();
}

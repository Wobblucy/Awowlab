#include "UI/Panels/Navigation/PlaybackBand.h"
#include "UI/Panels/Navigation/BossTimerStrip.h"
#include "UI/BossTimerSettings.h"
#include "UI/CameraSettings.h"
#include "UI/SpellContextMenu.h"
#include "UI/SpellIconLoader.h"
#include "Playback/PlaybackController.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "../../Database/DeathDatabase.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

// An enemy's spells as the Boss casts shown list has them: one line a name
std::vector<BossCastFilter::NamedSpell> bossCastLines(const EnemyCasts& enemy) {
    std::vector<std::pair<uint32_t, int>> spells;
    spells.reserve(enemy.spells.size());
    for (const EnemyCasts::Spell& spell : enemy.spells) spells.emplace_back(spell.spellId, spell.casts);
    return BossCastFilter::byName(spells, [](uint32_t spellId) {
        const char* name = SPELL_NAME(spellId);
        return std::string(name ? name : "");
    });
}

constexpr int32_t kSkipMs = 5000;
constexpr int32_t kWatchBeforeCastMs = 3000;
constexpr int32_t kWatchBeforeDeathMs = 5000;
// A snapshot's range starts 15 s round the playhead and is never under a second
constexpr int32_t kSnapshotStartSpanMs = 15000;
constexpr int32_t kSnapshotShortestMs = 1000;
constexpr int kBossLaneMaxRows = 4;
// A boss cast's tooltip lists its times up to this many, then gives the span
constexpr int kListedCastTimes = 12;
// The space kept between two boss cast icons on a row, clear of the count on
// an icon's corner
constexpr float kIconGap = 4.0f;
const float kSpeeds[] = {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 10.0f};
const char* const kSpeedNames[] = {"0.1\xC3\x97", "0.25\xC3\x97", "0.5\xC3\x97", "1\xC3\x97", "2\xC3\x97", "4\xC3\x97",
                                   "10\xC3\x97"};
constexpr int kSpeedCount = 7;
// Under this the Next line's casts are drawn bright
constexpr int32_t kSoonMs = 3000;
const uint32_t kGroupChoicesMs[] = {1000, 3000, 5000, 10000};
const int kNextWithinChoices[] = {15, 30, 60};
constexpr const char* kBandMenuId = "##band_more_menu";
constexpr const char* kBossCastsShownId = "##boss_casts_shown";

int nearestSpeed(float speed) {
    int best = 3;
    for (int i = 0; i < kSpeedCount; ++i) {
        if (std::fabs(kSpeeds[i] - speed) < std::fabs(kSpeeds[best] - speed)) best = i;
    }
    return best;
}

// "0:29.4", or "-0:12.0" before the pull
std::string timeWithTenths(int32_t ms) {
    const bool negative = ms < 0;
    const int32_t a = std::abs(ms);
    char text[24];
    std::snprintf(text, sizeof(text), "%s%d:%02d.%d", negative ? "-" : "", a / 60000, (a / 1000) % 60, (a / 100) % 10);
    return text;
}

}  // namespace

float PlaybackBand::height() const {
    const float s = awlui::Scale();
    const bool compact = awlui::DisplaySize().y / s < 800.0f;
    const float extraRows = 22.0f * static_cast<float>(std::max(0, bossRows_ - 1));
    // The first line, the lane, the rail and the time labels (see render):
    // the compact band still needs room for its labels under four rows
    const float laid = 6.0f + 28.0f + 10.0f + 22.0f + 4.0f + 14.0f + 8.0f + 18.0f;
    return std::max(compact ? 100.0f : 112.0f, laid) * s + extraRows * s;
}

void PlaybackBand::beginPickRange(int32_t nowMs, int32_t pullStartMs, int32_t pullEndMs) {
    const int32_t length = std::max(pullEndMs - pullStartMs, 0);
    const int32_t span = std::min(kSnapshotStartSpanMs, length);
    const int32_t now = std::clamp(nowMs - pullStartMs, 0, length);
    pickFromMs_ = std::clamp(now - span / 2, 0, std::max(length - span, 0));
    pickToMs_ = std::min(pickFromMs_ + span, length);
    if (pickToMs_ - pickFromMs_ < kSnapshotShortestMs) pickToMs_ = std::min(pickFromMs_ + kSnapshotShortestMs, length);
    picking_ = true;
}

void PlaybackBand::renderPickLine(const Inputs& in, float left, float right, float midY, int32_t start,
                                  int32_t length) {
    (void)in;
    (void)left;
    const float s = awlui::Scale();
    const float width = awlui::DisplaySize().x / s;
    const float controlY = midY - T::ControlHeight * s * 0.5f;

    // Right to left: Save snapshot… (the one primary), Cancel, a divider, the range
    float x = right;
    const char* saveLabel = L("snapshot.save");
    const float saveW = awlui::ButtonWidth(saveLabel, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary,
                                           "Enter");
    x -= saveW;
    awlui::MoveTo(ImVec2(x, controlY));
    const bool save = awlui::Button(saveLabel, awlui::ButtonVariant::Primary, awlui::ButtonSize::Md, ImVec2(0, 0),
                                    nullptr, false, "Enter");
    x -= 8.0f * s;
    const char* cancelLabel = L("common.cancel");
    const float cancelW = awlui::ButtonWidth(cancelLabel, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost,
                                             "Esc");
    x -= cancelW;
    awlui::MoveTo(ImVec2(x, controlY));
    const bool cancel = awlui::Button(cancelLabel, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0),
                                      nullptr, false, "Esc");
    x -= 12.0f * s;
    awlui::LineV(ImVec2(x, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
    x -= 12.0f * s;

    char lengthText[24];
    std::snprintf(lengthText, sizeof(lengthText), "%.1f s", static_cast<double>(pickToMs_ - pickFromMs_) / 1000.0);
    x -= awlui::TextWidth(TextRole::NumberSmall, lengthText);
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, lengthText,
                  0.0f, T::TextMuted);
    x -= 8.0f * s;
    const std::string range = timeWithTenths(pickFromMs_) + " \xE2\x80\x93 " + timeWithTenths(pickToMs_);
    x -= awlui::TextWidth(TextRole::Number, range.c_str());
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Number) * 0.5f), TextRole::Number, range.c_str(), 0.0f,
                  T::TextPrimary);
    if (width >= 1200.0f) {
        const char* caption = L("common.snapshot");
        x -= 12.0f * s + awlui::TextWidth(TextRole::Caption, caption);
        awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, caption, 0.0f,
                      T::TextSecondary);
    }

    // The hint, 48 px after the clock, when there is room for it
    if (width >= 1400.0f) {
        const float hintX = left + (28.0f + 4.0f + 40.0f + 4.0f + 28.0f + 16.0f) * s + 48.0f * s +
                            awlui::TextWidth(TextRole::Number, "0:00.0 / 0:00");
        const float room = x - 24.0f * s - hintX;
        if (room > 80.0f * s) {
            awlui::TextAt(ImVec2(hintX, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
                          L("snapshot.hint"), room, T::TextMuted);
        }
    }

    // Keys while picking: [ and ] put the edges at the playhead, Enter saves,
    // Esc puts the band back
    const int32_t now = std::clamp(in.playback->getCurrentTime() - start, 0, length);
    if (awlui::KeyPressed(ImGuiKey_LeftBracket)) {
        pickFromMs_ = std::clamp(now, 0, std::max(pickToMs_ - kSnapshotShortestMs, 0));
    }
    if (awlui::KeyPressed(ImGuiKey_RightBracket)) {
        pickToMs_ = std::clamp(now, std::min(pickFromMs_ + kSnapshotShortestMs, length), length);
    }
    if (save || awlui::EnterPressed()) saveRequest_ = SaveRequest{start + pickFromMs_, start + pickToMs_};
    if (cancel || awlui::KeyPressed(ImGuiKey_Escape)) picking_ = false;
}

void PlaybackBand::renderNext(const Inputs& in, float left, float right, float midY, int32_t start, int32_t now) {
    if (!in.bossCasts || !in.bossSettings || !in.bossSettings->enabled) return;
    const float s = awlui::Scale();
    if (right - left < 120.0f * s) return;
    awlui::LineV(ImVec2(left, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
    left += 12.0f * s;
    const BossTimerSettings& settings = *in.bossSettings;
    const int32_t within = static_cast<int32_t>(settings.nextWithinSeconds * 1000.0f);

    // The next cast of each shown spell inside the window, in time order
    const auto& casts = in.bossCasts->casts();
    struct Item {
        const BossTimerStrip::Cast* cast;
        std::string countdown;
    };
    std::vector<Item> items;
    bool anyShown = false;
    const auto first = std::upper_bound(casts.begin(), casts.end(), now,
                                        [](int32_t t, const BossTimerStrip::Cast& c) { return t < c.ms; });
    for (auto it = first; it != casts.end() && it->ms <= now + within; ++it) {
        if (!settings.casts.isShown(it->npcId, it->spellId, it->isBoss)) continue;
        // One item per spell, and per name: some bosses cast one spell under two ids
        const char* itName = SPELL_NAME(it->spellId);
        const bool repeat = std::any_of(items.begin(), items.end(), [&](const Item& item) {
            if (item.cast->spellId == it->spellId) return true;
            const char* other = SPELL_NAME(item.cast->spellId);
            return itName && other && itName[0] && std::string_view(itName) == std::string_view(other);
        });
        if (repeat) continue;
        const int32_t in_ = it->ms - now;
        char text[24];
        if (in_ < 10000) std::snprintf(text, sizeof(text), L("band.next_tenths_fmt"), in_ / 1000.0);
        else std::snprintf(text, sizeof(text), L("band.next_secs_fmt"), in_ / 1000.0);
        items.push_back({&*it, text});
    }
    if (items.empty()) {
        for (const BossTimerStrip::Cast& cast : casts) {
            if (settings.casts.isShown(cast.npcId, cast.spellId, cast.isBoss)) {
                anyShown = true;
                break;
            }
        }
    }
    std::vector<awlui::NextCast> next;
    std::vector<std::string> names;
    names.reserve(items.size());
    for (const Item& item : items) {
        const char* name = SPELL_NAME(item.cast->spellId);
        names.emplace_back(name && name[0] ? name : "?");
    }
    for (size_t i = 0; i < items.size(); ++i) {
        awlui::NextCast cast;
        cast.icon = in.icons ? in.icons->getSpellIcon(items[i].cast->spellId) : ImTextureID{};
        cast.name = names[i].c_str();
        cast.countdown = items[i].countdown.c_str();
        cast.inMs = items[i].cast->ms - now;
        next.push_back(cast);
    }
    const float narrow = awlui::DisplaySize().x / s < 1200.0f;
    if (items.empty() && !anyShown && !casts.empty()) {
        // Nothing picked at all: say so, with the way to pick
        const char* label = L("common.next");
        awlui::TextAt(ImVec2(left, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, label, 0.0f,
                      T::TextMuted);
        float x = left + awlui::TextWidth(TextRole::Caption, label) + 12.0f * s;
        const char* none = L("band.next_none_picked");
        awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, none, 0.0f,
                      T::TextMuted);
        x += awlui::TextWidth(TextRole::Body, none) + 8.0f * s;
        const char* pick = L("band.pick");
        if (x + awlui::ButtonWidth(pick, awlui::ButtonSize::Sm, false, false, awlui::ButtonVariant::Link) < right) {
            // A link is as tall as its text
            awlui::MoveTo(ImVec2(x, midY - awlui::LineHeight(TextRole::Body) * 0.5f));
            if (awlui::Button(pick, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) openShownNext_ = true;
        }
        return;
    }
    const std::string empty = LF("band.next_none_fmt", static_cast<int>(settings.nextWithinSeconds));
    const awlui::NextCastsResult result =
        awlui::NextCasts("##next_casts", L("common.next"), next.data(), static_cast<int>(next.size()),
                         ImVec2(left, midY - 14.0f * s), ImVec2(right, midY + 14.0f * s), narrow ? 110.0f : 150.0f,
                         kSoonMs, empty.c_str());
    if (result.hovered >= 0) {
        const BossTimerStrip::Cast& cast = *items[static_cast<size_t>(result.hovered)].cast;
        const int32_t watchFrom = std::max(start, cast.ms - kWatchBeforeCastMs);
        const std::string title = names[static_cast<size_t>(result.hovered)] +
                                  (cast.sourceName && !cast.sourceName->empty() ? " \xC2\xB7 " + *cast.sourceName : "");
        const std::string tip = title + "\n" +
                                LF("band.next_tip_in_fmt", (cast.ms - now) / 1000.0, timeWithTenths(cast.ms - start).c_str()) +
                                "\n" + LF("playback.watch_from", awlui::format::formatDuration(watchFrom - start).c_str());
        awlui::ShowTooltip(tip.c_str());
        if (result.clicked && in.playback) in.playback->setCurrentTime(watchFrom);
    }
}

void PlaybackBand::renderMenu(const Inputs& in) {
    if (!awlui::BeginMenuPopupAbove(kBandMenuId, moreMin_, moreMax_, awlui::MenuAlign::Right)) {
        if (openShownNext_) {
            openShownNext_ = false;
            awlui::OpenMenu(kBossCastsShownId);
        }
        return;
    }
    BossTimerSettings* settings = in.bossSettings;
    if (settings) {
        awlui::MenuCaption(L("band.on_timeline"));
        const auto toggle = [this](const char* label, bool* value) {
            awlui::MenuItemSpec item;
            item.label = label;
            item.checked = *value;
            item.keepOpen = true;
            if (awlui::MenuItem(item)) {
                *value = !*value;
                settingsChanged_ = true;
            }
        };
        toggle(L("band.boss_casts"), &settings->enabled);
        toggle(L("common.deaths"), &settings->showDeaths);
        toggle(L("common.phases"), &settings->showPhases);
        awlui::MenuSeparator();
        int shown = 0;
        int all = 0;
        if (in.bossCasts) {
            for (const EnemyCasts& enemy : in.bossCasts->enemies()) {
                for (const BossCastFilter::NamedSpell& line : bossCastLines(enemy)) {
                    ++all;
                    shown += settings->casts.shownCount(enemy.npcId, line.spellIds, enemy.isBoss) > 0 ? 1 : 0;
                }
            }
        }
        awlui::MenuItemSpec pick;
        pick.label = L("band.boss_casts_shown");
        const std::string figure = LF("bosscasts.of_fmt", shown, all);
        pick.figure = figure.c_str();
        if (awlui::MenuItem(pick)) openShownNext_ = true;
        const std::string groupNow = LF("band.seconds_fmt", static_cast<int>(settings->groupingWindowMs / 1000));
        if (awlui::BeginSubMenu(L("band.group_within"), true, groupNow.c_str())) {
            for (uint32_t ms : kGroupChoicesMs) {
                const std::string label = LF("band.seconds_fmt", static_cast<int>(ms / 1000));
                if (awlui::MenuRadio(label.c_str(), settings->groupingWindowMs == ms)) {
                    settings->groupingWindowMs = ms;
                    if (in.bossCasts) in.bossCasts->markDirty();
                    settingsChanged_ = true;
                }
            }
            awlui::EndSubMenu();
        }
        const std::string withinNow = LF("band.seconds_fmt", static_cast<int>(settings->nextWithinSeconds));
        if (awlui::BeginSubMenu(L("band.next_within"), true, withinNow.c_str())) {
            for (int seconds : kNextWithinChoices) {
                const std::string label = LF("band.seconds_fmt", seconds);
                if (awlui::MenuRadio(label.c_str(), static_cast<int>(settings->nextWithinSeconds) == seconds)) {
                    settings->nextWithinSeconds = static_cast<float>(seconds);
                    settingsChanged_ = true;
                }
            }
            awlui::EndSubMenu();
        }
    }
    awlui::EndMenuPopup();
}

void PlaybackBand::renderBossCastsShown(const Inputs& in, ImVec2 anchorMin, ImVec2 anchorMax, float maxHeight) {
    if (!in.bossSettings || !in.bossCasts) return;
    const float s = awlui::Scale();
    const float width = 440.0f * s;
    const float pad = 12.0f * s;
    if (!awlui::BeginPanelPopup(kBossCastsShownId, anchorMin, anchorMax, width, pad, maxHeight)) {
        askDefaults_ = false;
        return;
    }
    BossTimerSettings& settings = *in.bossSettings;
    BossCastFilter& filter = settings.casts;
    const float inner = width - 2.0f * pad;
    const auto changed = [&]() {
        in.bossCasts->markDirty();
        settingsChanged_ = true;
    };

    // The head: the title and Use the defaults
    const ImVec2 head = awlui::Cursor();
    awlui::TextAt(head, TextRole::Subheading, L("common.boss_casts_shown"));
    const char* defaults = L("common.use_the_defaults");
    const float defaultsW = awlui::ButtonWidth(defaults, awlui::ButtonSize::Sm, false, false, awlui::ButtonVariant::Link);
    awlui::MoveTo(ImVec2(head.x + inner - defaultsW, head.y));
    awlui::BeginDisabled(filter.changedCount() == 0);
    if (awlui::Button(defaults, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) askDefaults_ = true;
    awlui::EndDisabled();
    awlui::MoveTo(ImVec2(head.x, head.y + 26.0f * s));
    if (askDefaults_ && filter.changedCount() > 0) {
        const std::string question = LF("bosscasts.reset_confirm_fmt", static_cast<int>(filter.changedCount()));
        const awlui::ConfirmResult answer = awlui::InlineConfirm("##casts_defaults", question.c_str(), defaults,
                                                                 L("spells.keep"), inner, 0.0f);
        if (answer == awlui::ConfirmResult::Confirmed) {
            filter.useDefaults();
            changed();
            askDefaults_ = false;
        } else if (answer == awlui::ConfirmResult::Cancelled) {
            askDefaults_ = false;
        }
    } else {
        askDefaults_ = false;
        awlui::PushWrapWidth(inner);
        awlui::TextWrapped(TextRole::Muted, "%s", L("bosscasts.note"));
        awlui::PopWrapWidth();
    }
    awlui::Reserve(ImVec2(inner, 6.0f * s));
    awlui::SearchField("##casts_search", shownSearch_, sizeof(shownSearch_), L("bosscasts.search"), inner);
    if (awlui::JustOpened()) awlui::FocusLastItem();
    awlui::Reserve(ImVec2(inner, 6.0f * s));
    const std::string needle = awlui::format::lower(awlui::format::trimmed(shownSearch_));

    // Bosses, then trash; each enemy a line with its spells under it
    const auto& enemies = in.bossCasts->enemies();
    // Each enemy's spells, one line a name
    std::vector<std::vector<BossCastFilter::NamedSpell>> lines;
    lines.reserve(enemies.size());
    for (const EnemyCasts& enemy : enemies) lines.push_back(bossCastLines(enemy));
    const float listMax = std::max(160.0f * s, maxHeight - (awlui::Cursor().y - head.y) - 2.0f * pad);
    float listH = 0.0f;
    for (size_t e = 0; e < enemies.size(); ++e) {
        listH += 28.0f * s;
        const auto open = enemyOpen_.find(enemies[e].npcId);
        if (open != enemyOpen_.end() ? open->second : enemies[e].isBoss) listH += 28.0f * s * lines[e].size();
    }
    listH += 2.0f * 28.0f * s;
    awlui::BeginArea("##casts_list", ImVec2(inner, std::min(listH, listMax)));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const awlui::FigureColumn figure[] = {{nullptr, 72.0f * s}};
    for (int boss = 1; boss >= 0; --boss) {
        int groupShown = 0;
        int groupAll = 0;
        for (size_t e = 0; e < enemies.size(); ++e) {
            const EnemyCasts& enemy = enemies[e];
            if (enemy.isBoss != (boss == 1)) continue;
            for (const BossCastFilter::NamedSpell& spell : lines[e]) {
                ++groupAll;
                groupShown += filter.shownCount(enemy.npcId, spell.spellIds, enemy.isBoss) > 0 ? 1 : 0;
            }
        }
        if (groupAll == 0) continue;
        const std::string state = LF("bosscasts.shown_fmt", groupShown, groupAll);
        awlui::SectionCaption(L(boss ? "common.bosses" : "bosscasts.trash"), state.c_str(), T::TextMuted, inner);
        for (size_t e = 0; e < enemies.size(); ++e) {
            const EnemyCasts& enemy = enemies[e];
            if (enemy.isBoss != (boss == 1)) continue;
            // With a search, only enemies with a match, open
            bool matchName = needle.empty() || awlui::format::lower(enemy.name).find(needle) != std::string::npos;
            std::vector<const BossCastFilter::NamedSpell*> spells;
            bool anyMine = false;
            // Lines with any id on, and lines with every id on
            int on = 0;
            int full = 0;
            for (const BossCastFilter::NamedSpell& spell : lines[e]) {
                const int shown = filter.shownCount(enemy.npcId, spell.spellIds, enemy.isBoss);
                on += shown > 0 ? 1 : 0;
                full += shown == static_cast<int>(spell.spellIds.size()) ? 1 : 0;
                anyMine = anyMine || filter.anyChosen(enemy.npcId, spell.spellIds);
                if (matchName || awlui::format::lower(spell.name).find(needle) != std::string::npos) {
                    spells.push_back(&spell);
                }
            }
            if (spells.empty()) continue;
            auto [openIt, added] = enemyOpen_.try_emplace(enemy.npcId, enemy.isBoss || anyMine);
            const bool open = openIt->second || !needle.empty();
            awlui::PushId(static_cast<int>(enemy.npcId));
            const bool all = full == static_cast<int>(lines[e].size());
            const bool checked = on > 0;
            awlui::LedgerLineSpec line;
            line.text = enemy.name.c_str();
            line.disclosure = true;
            line.open = open;
            line.checked = &checked;
            line.checkMixed = on > 0 && !all;
            const std::string count = LF("bosscasts.of_fmt", on, static_cast<int>(lines[e].size()));
            const char* figures[] = {count.c_str()};
            const bool smallFigure[] = {true};
            line.figures = figures;
            line.smallFigures = smallFigure;
            const awlui::LedgerLineResult result = awlui::LedgerLine("##enemy", line, figure, 1, inner, 28.0f * s);
            if (result.checkToggled) {
                for (const BossCastFilter::NamedSpell& spell : lines[e]) {
                    filter.setShown(enemy.npcId, spell.spellIds, enemy.isBoss, !all);
                }
                changed();
            } else if (result.clicked || result.disclosureClicked) {
                openIt->second = !openIt->second;
            }
            if (open) {
                for (const BossCastFilter::NamedSpell* spell : spells) {
                    // Checked when every id behind the line shows, mixed when some do
                    const int shownIds = filter.shownCount(enemy.npcId, spell->spellIds, enemy.isBoss);
                    const bool allShown = shownIds == static_cast<int>(spell->spellIds.size());
                    const bool shown = shownIds > 0;
                    const bool mine = filter.anyChosen(enemy.npcId, spell->spellIds);
                    const uint32_t firstId = spell->spellIds.front();
                    const std::string casts = LF("bosscasts.casts_fmt", spell->casts);
                    const char* spellFigures[] = {casts.c_str()};
                    awlui::LedgerLineSpec spellLine;
                    spellLine.indent = 20.0f * s;
                    spellLine.checked = &shown;
                    spellLine.checkMixed = shown && !allShown;
                    spellLine.icon = in.icons ? in.icons->getSpellIcon(firstId) : ImTextureID{};
                    spellLine.text = spell->name.empty() ? "?" : spell->name.c_str();
                    spellLine.figures = spellFigures;
                    spellLine.smallFigures = smallFigure;
                    if (mine) {
                        spellLine.source = L("spells.source_yours");
                        spellLine.sourceIsUser = true;
                        spellLine.revertLabel = L("common.use_the_default");
                    }
                    awlui::PushId(static_cast<int>(firstId));
                    const awlui::LedgerLineResult spellResult =
                        awlui::LedgerLine("##spell", spellLine, figure, 1, inner, 28.0f * s);
                    if (spellResult.checkToggled || spellResult.clicked) {
                        // A mixed line turns every id on
                        filter.setShown(enemy.npcId, spell->spellIds, enemy.isBoss, !allShown);
                        changed();
                    } else if (spellResult.revertClicked) {
                        filter.useDefault(enemy.npcId, spell->spellIds);
                        changed();
                    }
                    awlui::PopId();
                }
            }
            awlui::PopId();
        }
    }
    awlui::PopSpacing();
    awlui::EndArea();
    awlui::EndPanelPopup();
}

void PlaybackBand::render(const Inputs& in) {
    if (!in.playback) return;
    PlaybackController& playback = *in.playback;
    const float s = awlui::Scale();
    const int32_t start = playback.getMinTime();
    const int32_t length = std::max(0, playback.getMaxTime() - start);
    const int32_t now = playback.getCurrentTime();
    if (length <= 0) picking_ = false;

    const awlui::BandFrame band = awlui::BeginBottomBand("##PlaybackBand", height());
    const float left = band.min.x;
    const float right = band.max.x;
    const float lineTop = band.min.y + 6.0f * s;
    const float lineH = 28.0f * s;
    const float midY = lineTop + lineH * 0.5f;

    // --- First line: transport, time, then Follow, Top-down and speed at the right
    awlui::MoveTo(ImVec2(left, lineTop));
    const bool playing = playback.isPlaying();
    if (awlui::TransportButton("##back", awlui::Transport::Back, false, now > start, L("playback.back_tip"))) {
        playback.setCurrentTime(std::max(start, now - kSkipMs));
    }
    awlui::SameLineGap(4.0f * s);
    const bool atEnd = length > 0 && now >= start + length;
    // While a range is picked, Save snapshot… is the band's one primary
    if (awlui::TransportButton("##play", playing ? awlui::Transport::Pause : awlui::Transport::Play,
                               !playing && !picking_, length > 0,
                               L(playing ? "playback.pause_tip" : atEnd ? "playback.replay_tip" : "playback.play_tip"))) {
        if (!playing && atEnd) playback.setCurrentTime(start);
        playback.togglePlayPause();
    }
    awlui::SameLineGap(4.0f * s);
    if (awlui::TransportButton("##forward", awlui::Transport::Forward, false, !atEnd, L("playback.forward_tip"))) {
        playback.setCurrentTime(std::min(start + length, now + kSkipMs));
    }
    const float timeX = left + (28.0f + 4.0f + 40.0f + 4.0f + 28.0f + 16.0f) * s;
    const std::string current = timeWithTenths(now - start);
    const std::string total = " / " + awlui::format::formatDuration(length);
    const float numberY = midY - awlui::LineHeight(TextRole::Number) * 0.5f;
    awlui::TextAt(ImVec2(timeX, numberY), TextRole::Number, current.c_str(), 0.0f, T::TextPrimary);
    awlui::TextAt(ImVec2(timeX + awlui::TextWidth(TextRole::Number, current.c_str()), numberY), TextRole::Number,
                  total.c_str(), 0.0f, T::TextMuted);

    if (picking_) {
        renderPickLine(in, left, right, midY, start, length);
    } else {
        // Right to left: the menu, a divider, speed, a divider, Top-down, Follow
        float x = right;
        const float moreW = T::ControlHeight * s;
        x -= moreW;
        awlui::MoveTo(ImVec2(x, midY - T::ControlHeight * s * 0.5f));
        moreMin_ = ImVec2(x, midY - T::ControlHeight * s * 0.5f);
        moreMax_ = ImVec2(x + moreW, midY + T::ControlHeight * s * 0.5f);
        if (awlui::IconButton("##band_more", awlui::icons::More, nullptr,
                              awlui::MenuOpen(kBandMenuId) || awlui::MenuOpen(kBossCastsShownId))) {
            awlui::OpenMenu(kBandMenuId);
        }
        x -= 12.0f * s;
        awlui::LineV(ImVec2(x, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
        x -= 12.0f * s;
        int speed = nearestSpeed(playback.getSpeed());
        const float speedW = awlui::ButtonWidth(kSpeedNames[speed], awlui::ButtonSize::Md, false, true,
                                                awlui::ButtonVariant::Ghost);
        x -= speedW;
        awlui::MoveTo(ImVec2(x, midY - T::ControlHeight * s * 0.5f));
        if (awlui::TextMenu("##speed", kSpeedNames[speed], nullptr, &speed, kSpeedNames, kSpeedCount)) {
            playback.setSpeed(kSpeeds[speed]);
        }
        const char* speedLabel = L("common.speed");
        x -= 8.0f * s + awlui::TextWidth(TextRole::Caption, speedLabel);
        awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, speedLabel,
                      0.0f, T::TextMuted);
        x -= 12.0f * s;
        awlui::LineV(ImVec2(x, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
        x -= 12.0f * s;
        if (in.camera) {
            const char* topDown = L("playback.topdown");
            x -= awlui::ChipToggleWidth(topDown, "T");
            awlui::MoveTo(ImVec2(x, midY - 13.0f * s));
            awlui::ChipToggle(topDown, "T", &in.camera->orthographicMode, L("playback.topdown_tip"));
            x -= 8.0f * s;
            const char* follow = L("playback.follow");
            x -= awlui::ChipToggleWidth(follow, "R");
            awlui::MoveTo(ImVec2(x, midY - 13.0f * s));
            awlui::ChipToggle(follow, "R", &in.camera->enableFollow, L("playback.follow_tip"));
        }
        // The next boss casts, in the room between the time and Follow
        const float timeRight = timeX + awlui::TextWidth(TextRole::Number, (current + total).c_str());
        renderNext(in, timeRight + 12.0f * s, x - 24.0f * s, midY, start, now);
        renderMenu(in);
        const ImVec2 area = awlui::ToolWindowArea(nullptr);
        const float maxHeight = band.min.y - 8.0f * s - (area.y + 16.0f * s);
        renderBossCastsShown(in, ImVec2(moreMin_.x, band.min.y), ImVec2(moreMax_.x, band.min.y), maxHeight);
    }

    // --- The pull: boss casts, deaths and phases on one axis
    awlui::PullAxis axis;
    axis.x0 = left;
    axis.x1 = right;
    axis.lengthMs = std::max(1, length);
    const float laneTop = lineTop + lineH + 10.0f * s;
    const float rowH = 22.0f * s;
    const float iconSize = 20.0f * s;

    // Each boss cast, then the casts of one spell close enough to share an
    // icon joined into a run: one icon at the run's first cast, a tick for
    // every cast at the lane's foot and the count on its corner.
    struct BossRun {
        uint32_t spellId = 0;
        const std::string* sourceName = nullptr;
        std::vector<int32_t> logTimes;   // every cast, log times
    };
    std::vector<BossRun> runs;
    std::vector<awlui::LaneIcon> icons;
    std::vector<std::vector<int32_t>> ticks;
    const bool bossLane = in.bossCasts && in.bossSettings && in.bossSettings->enabled;
    if (bossLane) {
        struct Cast {
            int32_t ms = 0;
            const BossTimerEventGroup* group = nullptr;
        };
        std::vector<Cast> casts;
        for (const BossTimerEventGroup& group : in.bossCasts->groups()) {
            if (group.groupedTimestamps.empty()) casts.push_back({group.timestamp_ms, &group});
            for (int32_t t : group.groupedTimestamps) casts.push_back({t, &group});
        }
        std::stable_sort(casts.begin(), casts.end(), [](const Cast& a, const Cast& b) { return a.ms < b.ms; });
        std::vector<int32_t> times;
        std::vector<uint64_t> kinds;
        times.reserve(casts.size());
        kinds.reserve(casts.size());
        for (const Cast& cast : casts) {
            times.push_back(cast.ms - start);
            kinds.push_back(uint64_t{cast.group->spell_id} << 8 | static_cast<uint64_t>(cast.group->type));
        }
        // Casts of a spell closer than an icon's width share one icon. When
        // the icons still don't all find room in the lane's rows, the reach
        // doubles and is kept at the step that leaves the fewest without
        // room: a boss fight keeps an icon per cast, a long key folds each
        // spell's casts into a few. Icons still without room are drawn as
        // their ticks, so every cast keeps its tick at its own time.
        const float laneWidth = axis.x1 - axis.x0;
        std::vector<awlui::LaneRun> laneRuns;
        int fewestLeft = -1;
        std::vector<awlui::LaneIcon> trial;
        for (float reach = iconSize + kIconGap * s;; reach *= 2.0f) {
            std::vector<awlui::LaneRun> tried =
                awlui::LaneRuns(axis, times.data(), kinds.data(), static_cast<int>(times.size()), reach);
            trial.assign(tried.size(), awlui::LaneIcon{});
            for (size_t i = 0; i < tried.size(); ++i) trial[i].ms = tried[i].firstMs;
            awlui::LaneRows(axis, trial.data(), static_cast<int>(trial.size()), iconSize, -kIconGap * s,
                            kBossLaneMaxRows);
            const int withoutRoom = awlui::LaneOverflow(trial.data(), static_cast<int>(trial.size()));
            if (fewestLeft < 0 || withoutRoom < fewestLeft) {
                fewestLeft = withoutRoom;
                laneRuns = std::move(tried);
            }
            if (withoutRoom == 0 || reach >= laneWidth) break;
        }
        runs.reserve(laneRuns.size());
        ticks.resize(laneRuns.size());
        for (size_t i = 0; i < laneRuns.size(); ++i) {
            const Cast& first = casts[static_cast<size_t>(laneRuns[i].members.front())];
            BossRun run;
            run.spellId = first.group->spell_id;
            run.sourceName = &first.group->source_name;
            for (int member : laneRuns[i].members) {
                run.logTimes.push_back(casts[static_cast<size_t>(member)].ms);
                ticks[i].push_back(times[static_cast<size_t>(member)]);
            }
            runs.push_back(std::move(run));
        }
        for (size_t i = 0; i < runs.size(); ++i) {
            awlui::LaneIcon icon;
            icon.ms = laneRuns[i].firstMs;
            icon.icon = in.icons ? in.icons->getSpellIcon(runs[i].spellId) : ImTextureID{};
            icon.ticksMs = ticks[i].data();
            icon.tickCount = static_cast<int>(ticks[i].size());
            if (in.previewSpellId != 0) {
                icon.ringed = runs[i].spellId == in.previewSpellId;
                icon.faded = !icon.ringed;
            }
            icons.push_back(icon);
        }
        // A long raid pull has hundreds of casts: the lane stops at four rows
        // so the band never takes the scene
        bossRows_ = awlui::LaneRows(axis, icons.data(), static_cast<int>(icons.size()), iconSize, -kIconGap * s,
                                    kBossLaneMaxRows);
    } else {
        bossRows_ = 1;
    }
    const float bossH = bossLane ? rowH * static_cast<float>(bossRows_) + 4.0f * s : 0.0f;
    const float railY = laneTop + bossH + 14.0f * s;
    const float labelsY = railY + 8.0f * s;

    // Shift+drag on the timeline picks a snapshot's range straight away
    if (!picking_ && length > 0 && awlui::ShiftHeld() && awlui::MouseClicked() &&
        awlui::MouseIn(ImVec2(axis.x0, laneTop), ImVec2(axis.x1, railY + 12.0f * s))) {
        beginPickRange(start + axis.msAt(awlui::MousePos().x), start, start + length);
    }

    if (in.phaseStarts && !in.phaseStarts->empty() && (!in.bossSettings || in.bossSettings->showPhases)) {
        std::vector<int32_t> starts;
        for (int32_t t : *in.phaseStarts) starts.push_back(t - start);
        awlui::PhaseBands(axis, laneTop, railY + 4.0f * s, starts.data(), static_cast<int>(starts.size()));
    }
    // The range being picked: lighter under the casts inside it
    if (picking_) awlui::TrackFill(axis, pickFromMs_, pickToMs_, laneTop, railY + 4.0f * s, T::Surface2);
    int hoveredCast = -1;
    ImVec2 hoveredMin;
    ImVec2 hoveredMax;
    if (bossLane && !icons.empty()) {
        hoveredCast = awlui::IconLane(axis, laneTop, rowH, bossRows_, iconSize, icons.data(),
                                      static_cast<int>(icons.size()), now - start, &hoveredMin, &hoveredMax);
    } else if (bossLane && length > 0) {
        awlui::TextAt(ImVec2(left, laneTop + (rowH - awlui::LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption,
                      L("playback.no_boss_casts"), 0.0f, T::TextMuted);
    }
    // A boss cast's menu: the one under the mouse opens it, and the one it
    // is about is drawn held. It opens upward, over the scene.
    const auto iconRect = [&](size_t i, ImVec2* a, ImVec2* b) {
        const float cx = axis.xAt(icons[i].ms);
        if (icons[i].row < 0) {
            // Drawn as its ticks: the first one
            const float foot = laneTop + rowH * static_cast<float>(bossRows_);
            *a = ImVec2(cx - 2.0f * s, foot - 8.0f * s);
            *b = ImVec2(cx + 3.0f * s, foot);
            return;
        }
        const float y = laneTop + rowH * static_cast<float>(icons[i].row) + (rowH - iconSize) * 0.5f;
        *a = ImVec2(cx - iconSize * 0.5f, y);
        *b = ImVec2(cx + iconSize * 0.5f, y + iconSize);
    };
    nextCastPoint_.reset();
    for (size_t i = 0; i < icons.size(); ++i) {
        if (icons[i].ms < now - start) continue;
        ImVec2 a;
        ImVec2 b;
        iconRect(i, &a, &b);
        nextCastPoint_ = ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        break;
    }
    if (SpellContextMenu::isPopupOpen()) {
        for (size_t i = 0; i < runs.size(); ++i) {
            if (!SpellContextMenu::isHeld(runs[i].spellId, runs[i].logTimes.front())) continue;
            ImVec2 a;
            ImVec2 b;
            iconRect(i, &a, &b);
            awlui::HeldOutline(a, b);
        }
    }
    if (!picking_ && hoveredCast >= 0) {
        const BossRun& run = runs[static_cast<size_t>(hoveredCast)];
        const ImVec2 a = hoveredMin;
        const ImVec2 b = hoveredMax;
        if (awlui::ContextMenuOnRect(a, b)) {
            const char* name = SPELL_NAME(run.spellId);
            SpellContextMenu::checkAndShowRect(run.spellId, name && name[0] ? name : "?", run.logTimes.front(), true, a,
                                               b, run.logTimes, {}, true);
        }
    }
    std::vector<int32_t> deathTimes;
    std::vector<const DeathEvent*> deaths;
    if (in.deaths && (!in.bossSettings || in.bossSettings->showDeaths)) {
        for (const DeathEvent* death : in.deaths->getPlayerDeaths()) {
            if (death->timestamp_ms < start || death->timestamp_ms > start + length) continue;
            deaths.push_back(death);
            deathTimes.push_back(death->timestamp_ms - start);
        }
    }
    const int hoveredDeath = awlui::MarkLane(axis, railY - 12.0f * s, railY, deathTimes.data(),
                                             static_cast<int>(deathTimes.size()), T::DeltaWorse);

    // Tooltips for what is under the mouse
    if (hoveredCast >= 0 && !SpellContextMenu::isPopupOpen()) {
        const BossRun& run = runs[static_cast<size_t>(hoveredCast)];
        // Every time while the list stays short; a long run gives its span,
        // and its ticks under the icon show each cast
        const awlui::LaneIcon& hovered = icons[static_cast<size_t>(hoveredCast)];
        std::string casts;
        if (hovered.tickCount > kListedCastTimes) {
            casts = LF("playback.casts_between", hovered.tickCount,
                       awlui::format::formatDuration(hovered.ticksMs[0]).c_str(),
                       awlui::format::formatDuration(hovered.ticksMs[hovered.tickCount - 1]).c_str());
        } else {
            std::string times;
            for (int t = 0; t < hovered.tickCount; ++t) {
                if (t) times += ", ";
                times += awlui::format::formatDuration(hovered.ticksMs[t]);
            }
            casts = LF("playback.casts_at", hovered.tickCount, times.c_str());
        }
        const char* name = SPELL_NAME(run.spellId);
        const std::string title = std::string(name && name[0] ? name : "?") +
                                  (run.sourceName->empty() ? "" : " \xC2\xB7 " + *run.sourceName);
        const std::string tip = title + "\n" + casts + "\n" + LF("playback.watch_from",
                                          awlui::format::formatDuration(std::max(0, icons[hoveredCast].ms -
                                                                                    kWatchBeforeCastMs)).c_str());
        awlui::ShowTooltip(tip.c_str());
    } else if (hoveredDeath >= 0) {
        const DeathEvent& death = *deaths[hoveredDeath];
        const std::string tip =
            LF("playback.died_at", death.actor_name.c_str(), awlui::format::formatDuration(deathTimes[hoveredDeath]).c_str()) +
            "\n" + LF("playback.watch_from",
                      awlui::format::formatDuration(std::max(0, deathTimes[hoveredDeath] - kWatchBeforeDeathMs)).c_str());
        awlui::ShowTooltip(tip.c_str());
    }

    if (picking_) {
        // The range on the lanes: edges to drag, a new range drawn anywhere
        // else, a click to seek; the knob still scrubs
        awlui::TrackDimOutside(axis, pickFromMs_, pickToMs_, laneTop, railY + 4.0f * s);
        std::vector<int32_t> snaps;
        for (const auto& runTicks : ticks) snaps.insert(snaps.end(), runTicks.begin(), runTicks.end());
        for (int32_t t : deathTimes) snaps.push_back(t);
        const awlui::RangeEditResult edit =
            awlui::RangeEdit("##snapshot_range", axis, laneTop, railY, &pickFromMs_, &pickToMs_, kSnapshotShortestMs,
                             snaps.data(), static_cast<int>(snaps.size()), now - start, band.min.y - 8.0f * s);
        if (edit.clicked) playback.setCurrentTime(start + edit.clickMs);
        if (edit.scrubbing) {
            if (!scrubbing_) {
                wasPlayingBeforeDrag_ = playback.isPlaying();
                playback.pause();
            }
            playback.setCurrentTime(start + edit.scrubMs);
        } else if (scrubbing_ && wasPlayingBeforeDrag_) {
            playback.play();
        }
        scrubbing_ = edit.scrubbing;
        // The rail and the playhead, drawn over the range; the range took the input
        awlui::ScrubTrack("##scrub", axis, laneTop, railY, now - start, band.min.y - 8.0f * s, false);
    } else {
        // The rail and playhead: press to seek, drag to scrub
        const awlui::ScrubResult scrub = awlui::ScrubTrack("##scrub", axis, laneTop, railY, now - start,
                                                           band.min.y - 8.0f * s, hoveredCast >= 0 || hoveredDeath >= 0);
        if (scrub.started) {
            wasPlayingBeforeDrag_ = playback.isPlaying();
            playback.pause();
        }
        if (scrub.seek) playback.setCurrentTime(start + scrub.ms);
        if (scrub.ended && wasPlayingBeforeDrag_) playback.play();
        scrubbing_ = scrub.dragging;
        if (scrub.clicked) {
            const int32_t target = hoveredCast >= 0 ? icons[hoveredCast].ms - kWatchBeforeCastMs
                                                    : deathTimes[hoveredDeath] - kWatchBeforeDeathMs;
            playback.setCurrentTime(start + std::max(0, target));
        }
    }
    awlui::TimeAxis(axis, labelsY, band.max.y - labelsY - 2.0f * s, -1);
    awlui::EndBottomBand();
}

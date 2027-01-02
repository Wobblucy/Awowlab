#include "Progress/ProgressScreen.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Names.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/CombatLogsFolder.h"
#include "Core/FightIndex.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "Core/Utils/ExecutablePath.h"
#include "UI/GroupRoster.h"
#include "UI/SpellIconLoader.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <numeric>
#include <optional>
#include <unordered_set>

namespace progress {

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr std::chrono::seconds kLookAgain{60};
constexpr std::chrono::milliseconds kWorthSaying{600};   // a shorter search isn't mentioned
constexpr float kBarHeight = 44.0f;
constexpr float kNightHeight = 58.0f;
constexpr int kMostNights = 6;                 // the newest ones
constexpr float kDetailsWidth = 340.0f;
constexpr float kRowHeight = 28.0f;
constexpr float kHeaderHeight = 74.0f;
constexpr float kNameWidth = 170.0f;
constexpr float kPullsWidth = 60.0f;
constexpr float kEarlyWidth = 92.0f;
constexpr float kColumnWidth = 100.0f;         // at least, for a mechanic
constexpr float kWidestColumn = 150.0f;
constexpr float kFindingHeight = 26.0f;
constexpr size_t kMostFindings = 4;            // of a kind; the table marks the others too
constexpr const char* kDot = " \xC2\xB7 ";
constexpr const char* kNothing = "\xE2\x80\x93";

ImVec4 nameColour(uint16_t spec) { return T::ClassTextColour(awlui::ToColour(specColour(spec))); }

// The report's times are the log's own clock kept as if it were UTC
std::string clockText(const char* key, const char* fallback, int64_t ms) {
    const std::time_t seconds = static_cast<std::time_t>(ms / 1000);
    std::tm when{};
    gmtime_s(&when, &seconds);
    const char* format = L(key);
    // A key without a text comes back as itself
    if (std::string_view(format) == key) format = fallback;
    char text[64];
    return std::strftime(text, sizeof(text), format, &when) > 0 ? text : std::string();
}
std::string dateText(int64_t ms) { return clockText("home.date_short", "%m/%d", ms); }
// A night is named by the evening it belongs to, also when its first pull of
// this boss came after midnight
std::string nightText(int64_t ms) { return dateText(ms - 5LL * 3600 * 1000); }
std::string timeText(int64_t ms) { return clockText("home.time_format", "%I:%M %p", ms); }

std::string stageText(const EncounterNorm::Stage& stage) {
    return LF(stage.intermission ? "progress.intermission" : "progress.phase", stage.number);
}

std::string percentText(float share) {
    const float percent = share * 100.0f;
    if (percent > 0.0f && percent < 1.0f) return "<1%";
    return std::to_string(static_cast<int>(std::lround(percent))) + "%";
}

std::string rateText(float perMinute) { return awlui::format::formatOneDecimal(perMinute); }

std::string furthest(const PullLine& pull, bool phases) {
    if (pull.kill) return LF("progress.killed", awlui::format::formatDuration(pull.durationMs).c_str());
    const std::string health = awlui::format::formatOneDecimal(pull.healthPercent) + "%";
    return phases ? stageText(pull.stage) + kDot + health : health;
}

std::string mechanicName(const Mechanic& mechanic) {
    return mechanic.name.empty() ? std::string(L("progress.falling")) : mechanic.name;
}

bool isNothing(const Mechanic& mechanic, const Cell& cell) {
    return mechanic.kind == MechanicKind::TooLong ? cell.perMinute <= 0.0f : cell.pulls == 0;
}

// Down for better, up for worse, nothing for anything else
void trendArrow(ImVec2 centre, float size, Trend trend) {
    if (trend != Trend::Better && trend != Trend::Worse) return;
    const float down = trend == Trend::Better ? 1.0f : -1.0f, half = size * 0.5f, head = size * 0.36f;
    const ImVec4 colour = trend == Trend::Better ? T::DeltaBetter : T::DeltaWorse;
    const float thick = 1.5f * awlui::Scale();
    const ImVec2 tip(centre.x, centre.y + half * down);
    awlui::Line(ImVec2(centre.x, centre.y - half * down), tip, colour, thick);
    awlui::Line(ImVec2(tip.x - head, tip.y - head * down), tip, colour, thick);
    awlui::Line(ImVec2(tip.x + head, tip.y - head * down), tip, colour, thick);
}

struct TrendWords {
    const char* key = nullptr;
    ImVec4 colour = T::TextSecondary;
};
TrendWords trendWords(const Course& course, bool standsOut) {
    if (course.trend == Trend::Learning) return {"progress.trend_learning", T::TextSecondary};
    if (standsOut) {
        return {course.trend == Trend::Better  ? "progress.trend_better_still"
                : course.trend == Trend::Worse ? "progress.trend_worse_still"
                                               : "progress.trend_still",
                T::DeltaWorse};
    }
    if (course.trend == Trend::Better) return {"progress.trend_better", T::DeltaBetter};
    if (course.trend == Trend::Worse) return {"progress.trend_worse", T::DeltaWorse};
    return {"progress.trend_none", T::TextMuted};
}

// A phase as a note counts it: 2, or 2.5 for the intermission after it
std::string notePhase(float phase) {
    char text[16];
    std::snprintf(text, sizeof(text), "%g", static_cast<double>(phase));
    return text;
}

// "Anti-Magic Zone 0:26", with the phase when that isn't the first
std::string assignmentName(const Assignment& a) {
    std::string out = std::string(SPELL_NAME(a.spellId)) + kDot + awlui::format::formatDuration(a.atMs);
    if (a.phase > 1.0f) out += kDot + LF("progress.note_phase", notePhase(a.phase).c_str());
    return out;
}

constexpr int kManyLeftOut = 5;       // pulls left out at the start, before the page mentions it

// Empty for one without a name: a number would say nothing
std::string bossSpellName(uint32_t id) {
    return id != 0 && SpellNameDatabase::instance().hasSpellName(id) ? SPELL_NAME(id) : std::string();
}

std::string pressText(const Miss& miss) {
    if (miss.press == Press::None) return L("progress.press_none");
    return LF(miss.press == Press::Early ? "progress.press_early" : "progress.press_late",
              rateText(static_cast<float>(std::abs(miss.offMs)) / 1000.0f).c_str());
}

// What can be said about a cooldown; nothing for one learned from the pulls
TrendWords assignmentWords(const Assignment& a, bool fromNote) {
    if (a.neverCast) return {"progress.never_cast", T::TextSecondary};
    if (a.tooOften) return {"progress.cast_often", T::TextMuted};
    if (a.notYet) return {"progress.not_yet", T::TextSecondary};
    if (a.due == 0) return {"progress.nobody_there", T::TextMuted};
    if (!fromNote) return {};
    return trendWords(a.course, a.standsOut);
}


// The pulls from the first to the last, a bar for every few, with a line for
// what is normal. `figures` gives a step's own height and the line's.
// Returns the height it took.
template <typename Figures, typename Text>
float courseChart(ImVec2 min, float width, const Course& course, const char* normal, Figures figures, Text text) {
    const float s = awlui::Scale();
    float top = 0.0f;
    for (const Course::Step& step : course.steps) {
        const auto [own, line] = figures(step);
        top = (std::max)({top, own, line});
    }
    if (course.steps.size() < 2 || top <= 0.0f) return 0.0f;

    const float line = awlui::LineHeight(TextRole::Caption);
    awlui::TextAt(min, TextRole::Caption, LF("progress.chart_title", course.stepPulls).c_str(), width * 0.65f, T::TextMuted);
    const float normalWidth = awlui::TextWidth(TextRole::Caption, normal);
    awlui::TextAt(ImVec2(min.x + width - normalWidth, min.y), TextRole::Caption, normal, 0.0f, T::TextMuted);
    const float sample = min.x + width - normalWidth - 20.0f * s;
    awlui::Line(ImVec2(sample, min.y + line * 0.5f), ImVec2(sample + 14.0f * s, min.y + line * 0.5f), T::TextPrimary, 2.0f * s);

    const float height = 56.0f * s, base = min.y + line + 10.0f * s + height;
    const float slot = (std::min)(44.0f * s, width / static_cast<float>(course.steps.size()));
    int from = 1;
    for (size_t i = 0; i < course.steps.size(); ++i) {
        const Course::Step& step = course.steps[i];
        const auto [own, usual] = figures(step);
        const float x = min.x + slot * static_cast<float>(i), right = x + slot - 3.0f * s;
        const int to = from + step.own.pulls - 1;
        awlui::PushId(static_cast<int>(i));
        awlui::MoveTo(ImVec2(x, base - height));
        awlui::HitArea("##step", ImVec2(slot, height));
        const bool hovered = awlui::LastItemHovered();
        if (hovered) {
            awlui::ItemTooltip(LF("progress.chart_tip", from, to, text(own).c_str(), normal, text(usual).c_str()).c_str());
        }
        awlui::PopId();
        if (own > 0.0f) {
            awlui::FillRect(ImVec2(x, base - (std::max)(2.0f * s, own / top * height)), ImVec2(right, base), hovered ? T::AccentHover : T::Accent, 2.0f * s);
        }
        const float y = base - (std::max)(1.0f * s, usual / top * height);
        awlui::Line(ImVec2(x, y), ImVec2(right, y), T::TextPrimary, 2.0f * s);
        from = to + 1;
    }
    const float end = min.x + slot * static_cast<float>(course.steps.size()) - 3.0f * s;
    awlui::LineH(ImVec2(min.x, base), end - min.x);
    awlui::TextAt(ImVec2(min.x, base + 4.0f * s), TextRole::Caption, "1", 0.0f, T::TextMuted);
    const std::string last = std::to_string(from - 1);
    awlui::TextAt(ImVec2(end - awlui::TextWidth(TextRole::Caption, last.c_str()), base + 4.0f * s), TextRole::Caption, last.c_str(), 0.0f, T::TextMuted);
    return base + 4.0f * s + line - min.y;
}

// How sure a claim is, in round numbers
std::string luckText(double luck) {
    int in = 10000;
    if (luck > 1e-4) {
        const int odds = static_cast<int>(1.0 / luck);
        int round = 1;
        while (round * 10 <= odds) round *= 10;
        in = odds / round * round;
    }
    return LF("progress.say_luck", in);
}

// Two lines at most, broken at a space so a long name keeps its column narrow
void columnTitle(ImVec2 min, float width, const std::string& text, ImVec4 colour) {
    const float line = awlui::LineHeight(TextRole::Caption);
    std::string first = text, second;
    if (awlui::TextWidth(TextRole::Caption, text.c_str()) > width) {
        size_t cut = std::string::npos;
        for (size_t space = text.find(' '); space != std::string::npos; space = text.find(' ', space + 1)) {
            if (awlui::TextWidth(TextRole::Caption, text.substr(0, space).c_str()) > width) break;
            cut = space;
        }
        if (cut != std::string::npos) {
            first = text.substr(0, cut);
            second = text.substr(cut + 1);
        }
    }
    const auto put = [&](const std::string& s, float y) {
        const float w = (std::min)(width, awlui::TextWidth(TextRole::Caption, s.c_str()));
        awlui::TextAt(ImVec2(min.x + width - w, y), TextRole::Caption, s.c_str(), width, colour);
    };
    if (second.empty()) {
        put(first, min.y + line);
    } else {
        put(first, min.y);
        put(second, min.y + line);
    }
}

}  // namespace

ProgressScreen::ProgressScreen() {
    const std::filesystem::path exe = awow::getExecutableDirectoryPath();
    reader_ = std::make_unique<ProgressReader>(exe / "progress_cache", exe / "data" / "encounter_norms.json");
}

void ProgressScreen::refresh() {
    if (!reader_) return;
    places_.clear();
    if (const std::filesystem::path logs = awow::combatLogsFolder(); !logs.empty()) places_.push_back(logs);
    // Logs opened from elsewhere, a friend's for one
    FightIndex index;
    index.load();
    for (const IndexedSource& source : index.sources()) {
        if (source.kind == IndexedSource::Kind::Log) places_.push_back(std::filesystem::path(source.id));
    }
    reader_->look(places_);
}

void ProgressScreen::chooseBoss(uint32_t encounterId, uint32_t difficulty) {
    encounterId_ = encounterId;
    difficulty_ = difficulty;
    card_.reset();
    choice_ = {};
    sort_ = kOwnOrder;
    noteSays_.clear();
    if (reader_) reader_->open(encounterId, difficulty);
}

void ProgressScreen::takeCard(std::shared_ptr<const Card> card) {
    // A card with more pulls keeps what was being looked at
    std::string player;
    std::string mechanic, sorted;
    if (card_ && sort_ >= 0 && sort_ < kByPulls) sorted = card_->report.mechanics[static_cast<size_t>(sort_)].name;
    if (card_ && choice_.player >= 0) {
        player = card_->report.players[static_cast<size_t>(choice_.player)].guid;
        if (choice_.mechanic >= 0) mechanic = card_->report.mechanics[static_cast<size_t>(choice_.mechanic)].name;
    }
    const Choice was = choice_;
    std::optional<Assignment> assigned;
    if (card_ && was.assignment >= 0) assigned = card_->plan.list[static_cast<size_t>(was.assignment)];
    choice_ = {};
    card_ = std::move(card);
    const ProgressReport& report = card_->report;
    if (sort_ >= 0 && sort_ < kByPulls) {
        const auto same = std::ranges::find(report.mechanics, sorted, &Mechanic::name);
        sort_ = same == report.mechanics.end() ? kOwnOrder : static_cast<int>(same - report.mechanics.begin());
    }
    for (const Mechanic& m : report.mechanics) wantLetters(m.name);
    for (int i = 0; i < static_cast<int>(report.players.size()); ++i) {
        const PlayerRow& row = report.players[static_cast<size_t>(i)];
        wantLetters(row.name);
        for (const KillerCount& killer : row.killers) wantLetters(killer.name);
        if (row.guid == player) choice_.player = i;
    }
    if (choice_.player >= 0) {
        choice_.mechanic = was.mechanic == kEarly ? kEarly : -1;
        for (int m = 0; was.mechanic >= 0 && m < static_cast<int>(report.mechanics.size()); ++m) {
            if (report.mechanics[static_cast<size_t>(m)].name == mechanic) choice_.mechanic = m;
        }
        const std::vector<Assignment>& plan = card_->plan.list;
        for (int i = 0; assigned && i < static_cast<int>(plan.size()); ++i) {
            const Assignment& a = plan[static_cast<size_t>(i)];
            if (a.player == choice_.player && a.spellId == assigned->spellId && a.phase == assigned->phase && a.atMs == assigned->atMs) {
                choice_ = {choice_.player, -1, i};
            }
        }
        if (choice_.mechanic == -1 && choice_.assignment < 0) choice_ = {};
    }
    std::unordered_set<uint32_t> spells;
    for (const Assignment& a : card_->plan.list) {
        spells.insert(a.spellId);
        if (a.bossSpellId != 0) spells.insert(a.bossSpellId);
    }
    SpellNameDatabase::instance().loadSpellIds(spells);
    if (icons_) icons_->loadMappingsForIds(spells);
    if (std::ranges::find(report.players, me_, &PlayerRow::guid) == report.players.end()) {
        me_ = report.self >= 0 ? report.players[static_cast<size_t>(report.self)].guid
                               : (report.players.empty() ? std::string() : report.players.front().guid);
    }
    sortPlayers();
}

void ProgressScreen::sortPlayers() {
    const ProgressReport& report = card_->report;
    order_.resize(report.players.size());
    std::iota(order_.begin(), order_.end(), 0);
    if (sort_ == kOwnOrder) return;
    std::ranges::stable_sort(order_, std::ranges::greater{}, [&](int i) {
        const PlayerRow& row = report.players[static_cast<size_t>(i)];
        if (sort_ == kByPulls) return static_cast<float>(row.pulls);
        if (sort_ == kByEarly) return static_cast<float>(row.earlyDeaths);
        const Cell& c = row.cells[static_cast<size_t>(sort_)];
        return report.mechanics[static_cast<size_t>(sort_)].kind == MechanicKind::TooLong ? c.perMinute : static_cast<float>(c.pulls);
    });
}

std::string ProgressScreen::valueText(const Mechanic& mechanic, const Cell& cell) const {
    if (isNothing(mechanic, cell)) return kNothing;
    return mechanic.kind == MechanicKind::TooLong ? rateText(cell.perMinute) : std::to_string(cell.pulls);
}

ProgressScreen::Outcome ProgressScreen::render() {
    const float s = awlui::Scale();
    picked_ = false;
    ProgressReader::State state;
    if (reader_) {
        state = reader_->state();
        const auto now = std::chrono::steady_clock::now();
        if (state.looking && !wasLooking_) lookingSince_ = now;
        if (!state.looking && wasLooking_) looked_ = now;
        wasLooking_ = state.looking;
        if (!state.looking && looked_ != std::chrono::steady_clock::time_point{} && now - looked_ > kLookAgain) {
            looked_ = now;
            reader_->look(places_);
        }
        if (bosses_ != state.bosses) {
            bosses_ = state.bosses;
            for (const Boss& b : *bosses_) wantLetters(b.name);
        }
        if (state.card && state.card != card_ && state.card->encounterId == encounterId_ &&
            state.card->difficulty == difficulty_) {
            takeCard(state.card);
        }
        // The boss last pulled, until another is chosen
        if (encounterId_ == 0 && !bosses_->empty()) chooseBoss(bosses_->front().encounterId, bosses_->front().difficulty);
    }

    const auto boss = std::ranges::find_if(*bosses_, [&](const Boss& b) {
        return b.encounterId == encounterId_ && b.difficulty == difficulty_;
    });
    awlui::Crumb crumbs[3];
    int crumbCount = 0;
    crumbs[crumbCount++] = {L("common.home")};
    crumbs[crumbCount++] = {L("progress.title")};
    if (boss != bosses_->end()) crumbs[crumbCount++] = {boss->name.c_str()};
    const awlui::TaskFrame frame = awlui::BeginTaskFrame("##Progress", L("landing.title"), crumbs, crumbCount, 1,
                                                         L("common.back"), nullptr, 0);
    const bool leave = frame.crumbClicked == 0 || awlui::KeyPressed(ImGuiKey_Escape);

    if (bosses_->empty()) {
        if (state.looking) {
            awlui::LoadingPanel(L("progress.title"), L("progress.looking"), state.looked);
        } else {
            awlui::EmptyState("##nopulls", "?", L("progress.none_title"), L("progress.none_hint"));
        }
        awlui::EndTaskFrame();
        return leave ? Outcome::Leave : Outcome::Stay;
    }

    const float left = frame.min.x + frame.margin, right = frame.max.x - frame.margin;
    float top = frame.min.y + 16.0f * s;
    const float bottom = frame.max.y - 12.0f * s;
    top += renderBar(ImVec2(left, top), right - left, state);
    if (!card_) {
        const float done = state.toRead > 0 ? static_cast<float>(state.read) / static_cast<float>(state.toRead) : 0.0f;
        awlui::LoadingPanel(L("progress.title"), LF("progress.reading", state.read, state.toRead).c_str(), done);
    } else if (card_->report.pulls.empty()) {
        awlui::EmptyNote("##short", L("progress.short_title"), L("progress.short_hint"), nullptr, ImVec2(left, top),
                         ImVec2(right, bottom));
    } else {
        top += renderNights(ImVec2(left, top), right - left);
        const float split = right - kDetailsWidth * s;
        const float middle = split - 24.0f * s;
        if (view_ == 0) {
            const float found = renderFindings(ImVec2(left, top), middle - left);
            renderEveryone(ImVec2(left, top + found), ImVec2(middle, bottom));
        } else if (view_ == 1) {
            renderMe(ImVec2(left, top), ImVec2(middle, bottom));
        } else {
            renderAssignments(ImVec2(left, top), ImVec2(middle, bottom));
        }
        renderDetails(ImVec2(split, top), ImVec2(right, bottom));
    }
    awlui::EndTaskFrame();
    if (picked_) return Outcome::Replay;
    return leave ? Outcome::Leave : Outcome::Stay;
}

float ProgressScreen::renderBar(ImVec2 min, float width, const ProgressReader::State& state) {
    const float s = awlui::Scale();
    std::vector<std::string> labels;
    std::vector<awlui::ComboItem> items;
    int chosen = 0;
    labels.reserve(bosses_->size());
    for (const Boss& b : *bosses_) {
        if (b.encounterId == encounterId_ && b.difficulty == difficulty_) chosen = static_cast<int>(labels.size());
        labels.push_back(b.name + kDot +
                         L(awlui::names::difficultyKey(static_cast<int>(b.difficulty), awlui::names::DifficultyIds::Game)) +
                         kDot + (b.pulls == 1 ? std::string(L("home.pull_one")) : LF("home.pulls", b.pulls)));
    }
    for (const std::string& label : labels) items.push_back({label.c_str()});
    awlui::MoveTo(min);
    if (awlui::Combo("##progress_boss", &chosen, items.data(), static_cast<int>(items.size()))) {
        const Boss& b = (*bosses_)[static_cast<size_t>(chosen)];
        chooseBoss(b.encounterId, b.difficulty);
    }
    float x = awlui::LastItemMax().x + 24.0f * s;

    const char* const views[] = {L("progress.everyone"), L("progress.me"), L("progress.assignments")};
    awlui::MoveTo(ImVec2(x, min.y));
    if (awlui::CountTabs("##progress_view", views, nullptr, 3, &view_)) choice_ = {};
    x += awlui::CountTabsWidth(views, nullptr, 3) + 24.0f * s;

    if (view_ == 1 && card_ && !card_->report.players.empty()) {
        // By name, to find someone in
        const std::vector<PlayerRow>& players = card_->report.players;
        std::vector<int> byName(players.size());
        std::iota(byName.begin(), byName.end(), 0);
        std::ranges::sort(byName, {}, [&](int i) { return players[static_cast<size_t>(i)].name; });
        std::vector<ImVec4> colours(players.size());
        std::vector<awlui::ComboItem> names(players.size());
        int current = 0;
        for (size_t i = 0; i < byName.size(); ++i) {
            const PlayerRow& row = players[static_cast<size_t>(byName[i])];
            colours[i] = nameColour(row.specId);
            names[i].label = row.name.c_str();
            names[i].colour = &colours[i];
            if (row.guid == me_) current = static_cast<int>(i);
        }
        awlui::MoveTo(ImVec2(x, min.y));
        if (awlui::Combo("##progress_player", &current, names.data(), static_cast<int>(names.size()))) {
            me_ = players[static_cast<size_t>(byName[static_cast<size_t>(current)])].guid;
            choice_ = {};
        }
        x = awlui::LastItemMax().x + 24.0f * s;
    }

    std::string note;
    if (state.looking && std::chrono::steady_clock::now() - lookingSince_ > kWorthSaying) {
        note = LF("progress.looking_more", static_cast<int>(state.looked * 100.0f));
    } else if (card_ && card_->report.tooShort > 0) {
        note = LF("progress.short_left_out", card_->report.tooShort);
    }
    if (card_ && card_->unreadable > 0 && !state.looking) {
        if (!note.empty()) note += kDot;
        note += LF("progress.unreadable", card_->unreadable);
    }
    const float right = min.x + width;
    const float room = right - x;
    const float textWidth = (std::min)(room, awlui::TextWidth(TextRole::Muted, note.c_str()));
    if (!note.empty() && room > 60.0f * s) {
        awlui::TextAt(ImVec2(right - textWidth, min.y + (28.0f * s - awlui::LineHeight(TextRole::Muted)) * 0.5f),
                      TextRole::Muted, note.c_str(), room);
    }
    return kBarHeight * s;
}

float ProgressScreen::renderNights(ImVec2 min, float width) {
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    const size_t shown = (std::min)(report.nights.size(), static_cast<size_t>(kMostNights));
    const size_t first = report.nights.size() - shown;
    const float gap = 12.0f * s, height = kNightHeight * s;
    const float each = (std::min)(240.0f * s, (width - gap * static_cast<float>(shown - 1)) / static_cast<float>(shown));
    const bool phases = std::ranges::any_of(report.pulls, [](const PullLine& p) { return p.phase > 1; });
    for (size_t i = 0; i < shown; ++i) {
        const NightLine& night = report.nights[first + i];
        const ImVec2 at(min.x + (each + gap) * static_cast<float>(i), min.y);
        awlui::FillRect(at, ImVec2(at.x + each, at.y + height), T::Surface1, T::RadiusControl * s);
        const PullLine& best = report.pulls[static_cast<size_t>(night.best)];
        const std::string caption =
            nightText(night.startedAtMs) + kDot + (night.pulls == 1 ? std::string(L("home.pull_one")) : LF("home.pulls", night.pulls));
        awlui::TextAt(ImVec2(at.x + 12.0f * s, at.y + 9.0f * s), TextRole::Caption, caption.c_str(), each - 24.0f * s);
        const std::string result = best.kill ? furthest(best, phases) : LF("progress.best", furthest(best, phases).c_str());
        awlui::TextAt(ImVec2(at.x + 12.0f * s, at.y + 28.0f * s), TextRole::Body, result.c_str(), each - 24.0f * s,
                      best.kill ? T::Success : T::TextPrimary);
    }
    return height + 16.0f * s;
}

// What the pulls say for certain, who needs help with what, and who got better
float ProgressScreen::renderFindings(ImVec2 min, float width) {
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    struct List {
        const char* title;
        const char* none;
        std::vector<const Finding*> rows;
    };
    List lists[2] = {{"progress.find_help", "progress.find_help_none", {}},
                     {"progress.find_better", "progress.find_better_none", {}}};
    for (const Finding& f : report.findings) lists[f.kind == FindingKind::PlayerNeedsHelp ? 0 : 1].rows.push_back(&f);
    size_t most = 1;
    for (const List& list : lists) most = (std::max)(most, (std::min)(kMostFindings, list.rows.size()));
    const float gap = 12.0f * s, each = (width - gap) * 0.5f, pad = 12.0f * s;
    const float titleHeight = 36.0f * s, height = titleHeight + kFindingHeight * s * static_cast<float>(most) + 8.0f * s;
    for (size_t l = 0; l < 2; ++l) {
        const List& list = lists[l];
        const ImVec2 at(min.x + (each + gap) * static_cast<float>(l), min.y);
        awlui::FillRect(at, ImVec2(at.x + each, at.y + height), T::Surface1, T::RadiusControl * s);
        std::string title = L(list.title);
        if (list.rows.size() > kMostFindings) title += kDot + std::to_string(list.rows.size());
        awlui::TextAt(ImVec2(at.x + pad, at.y + 10.0f * s), TextRole::Subheading, title.c_str(), each - pad * 2.0f);
        float y = at.y + titleHeight;
        if (list.rows.empty()) {
            awlui::TextAt(ImVec2(at.x + pad, y + 3.0f * s), TextRole::Muted, L(list.none), each - pad * 2.0f);
        }
        for (size_t i = 0; i < list.rows.size() && i < kMostFindings; ++i, y += kFindingHeight * s) {
            const Finding& f = *list.rows[i];
            const Assignment* assigned = f.assignment >= 0 ? &card_->plan.list[static_cast<size_t>(f.assignment)] : nullptr;
            const bool early = !assigned && f.mechanic == Finding::kEarlyDeaths;
            const Mechanic* mechanic = assigned || early ? nullptr : &report.mechanics[static_cast<size_t>(f.mechanic)];
            const PlayerRow& row = report.players[static_cast<size_t>(f.player)];
            const Course& course = assigned ? assigned->course : early ? row.early : row.cells[static_cast<size_t>(f.mechanic)].course;
            const bool rate = mechanic && mechanic->kind == MechanicKind::TooLong;
            const auto text = [rate](float value) { return rate ? rateText(value) : percentText(value); };
            const std::string figure = f.kind == FindingKind::PlayerNeedsHelp
                                           ? LF("progress.find_others", text(course.now.rate()).c_str(), text(course.others).c_str())
                                           : LF("progress.find_was", text(course.now.rate()).c_str(), text(course.before().rate()).c_str());
            const Choice choice{f.player, assigned ? -1 : (early ? kEarly : f.mechanic), f.assignment};
            awlui::PushId(static_cast<int>(l * 100 + i));
            awlui::MoveTo(ImVec2(at.x + 4.0f * s, y));
            const float h = kFindingHeight * s;
            if (awlui::HitArea("##finding", ImVec2(each - 8.0f * s, h))) choice_ = choice;
            if (choice_ == choice || awlui::LastItemHovered()) {
                awlui::FillRect(ImVec2(at.x + 4.0f * s, y), ImVec2(at.x + each - 4.0f * s, y + h), T::Surface3, 4.0f * s);
            }
            awlui::PopId();
            const float textY = y + (h - awlui::LineHeight(TextRole::Body)) * 0.5f;
            const float figureWidth = awlui::TextWidth(TextRole::Muted, figure.c_str());
            const float end = at.x + each - pad - figureWidth;
            awlui::TextAt(ImVec2(end, y + (h - awlui::LineHeight(TextRole::Muted)) * 0.5f), TextRole::Muted, figure.c_str(), 0.0f, T::TextSecondary);
            float x = at.x + pad;
            awlui::TextAt(ImVec2(x, textY), TextRole::Body, row.name.c_str(), (end - x) * 0.5f, nameColour(row.specId));
            x += (std::min)((end - x) * 0.5f, awlui::TextWidth(TextRole::Body, row.name.c_str())) + 8.0f * s;
            const std::string what = assigned ? assignmentName(*assigned) : early ? std::string(L("progress.early_deaths")) : mechanicName(*mechanic);
            awlui::TextAt(ImVec2(x, textY), TextRole::Body, what.c_str(), end - x - 8.0f * s, T::TextSecondary);
        }
    }
    return height + 16.0f * s;
}

bool ProgressScreen::cell(const char* id, ImVec2 min, ImVec2 size, const std::string& text, bool standsOut, bool quiet,
                          bool chosen, const Course& course) {
    const float s = awlui::Scale();
    awlui::MoveTo(min);
    const bool clicked = awlui::HitArea(id, size);
    const bool hovered = awlui::LastItemHovered();
    const ImVec2 a(min.x + 2.0f * s, min.y + 3.0f * s), b(min.x + size.x - 2.0f * s, min.y + size.y - 3.0f * s);
    if (hovered && !standsOut) awlui::FillRect(a, b, T::Surface3, 4.0f * s);
    if (standsOut) awlui::FillRect(a, b, ImVec4(T::Danger.x, T::Danger.y, T::Danger.z, hovered ? 0.30f : 0.16f), 4.0f * s);
    if (chosen) awlui::StrokeRect(a, b, T::Accent, 4.0f * s, 1.5f * s);
    const ImVec4 colour = quiet ? T::TextDisabled : (standsOut ? T::TextPrimary : T::TextSecondary);
    const float w = awlui::TextWidth(TextRole::Number, text.c_str());
    awlui::TextAt(ImVec2(min.x + size.x - w - 12.0f * s, min.y + (size.y - awlui::LineHeight(TextRole::Number)) * 0.5f),
                  TextRole::Number, text.c_str(), 0.0f, colour);
    trendArrow(ImVec2(min.x + size.x - w - 24.0f * s, min.y + size.y * 0.5f), 10.0f * s, course.trend);
    return clicked;
}

void ProgressScreen::renderEveryone(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    const float width = max.x - min.x;
    const float fixed = (kNameWidth + kPullsWidth + kEarlyWidth) * s;
    const size_t fit = static_cast<size_t>((std::max)(1.0f, std::floor((width - fixed) / (kColumnWidth * s))));
    // Both kinds keep their most telling columns when not all fit
    std::vector<size_t> columns;
    for (size_t m = 0; m < report.mechanics.size(); ++m) columns.push_back(m);
    while (columns.size() > fit) {
        const auto lastOf = [&](MechanicKind kind) {
            return std::ranges::find_if(columns.rbegin(), columns.rend(),
                                        [&](size_t m) { return report.mechanics[m].kind == kind; });
        };
        const auto kinds = std::ranges::count_if(columns, [&](size_t m) { return report.mechanics[m].kind == MechanicKind::Mistake; });
        const auto drop = lastOf(kinds * 2 > static_cast<std::ptrdiff_t>(columns.size()) ? MechanicKind::Mistake : MechanicKind::TooLong);
        columns.erase(drop == columns.rend() ? std::prev(columns.end()) : std::prev(drop.base()));
    }
    const float each = columns.empty() ? 0.0f
                                       : (std::min)(kWidestColumn * s, (width - fixed) / static_cast<float>(columns.size()));

    // --- Labels: what kind, the name, and what kills have ---
    const float labelY = min.y + 20.0f * s;
    const float line = awlui::LineHeight(TextRole::Caption);
    int sortBy = sort_;
    const auto heading = [&](const char* id, float x, float w, const std::string& text, int column) {
        awlui::MoveTo(ImVec2(x, labelY));
        if (awlui::HitArea(id, ImVec2(w, kHeaderHeight * s - 20.0f * s))) sortBy = sort_ == column ? kOwnOrder : column;
        const bool lit = awlui::LastItemHovered() || sort_ == column;
        columnTitle(ImVec2(x, labelY), w - 12.0f * s, text, lit ? T::TextPrimary : T::TextSecondary);
    };
    awlui::TextAt(ImVec2(min.x + 10.0f * s, labelY + line), TextRole::Caption, L("common.player"), 0.0f, T::TextSecondary);
    const float pullsX = min.x + kNameWidth * s, earlyX = pullsX + kPullsWidth * s, firstX = earlyX + kEarlyWidth * s;
    heading("##h_pulls", pullsX, kPullsWidth * s, L("common.pulls"), kByPulls);
    heading("##h_early", earlyX, kEarlyWidth * s, L("progress.early_deaths"), kByEarly);
    if (awlui::LastItemHovered()) awlui::ItemTooltip(L("progress.early_tip"));
    std::optional<MechanicKind> kind;
    for (size_t c = 0; c < columns.size(); ++c) {
        const Mechanic& mechanic = report.mechanics[columns[c]];
        const float x = firstX + each * static_cast<float>(c);
        if (mechanic.kind != kind) {
            kind = mechanic.kind;
            const auto same = std::ranges::count_if(columns, [&](size_t m) { return report.mechanics[m].kind == kind; });
            const float span = each * static_cast<float>(same) - 12.0f * s;
            const char* text = L(kind == MechanicKind::Mistake ? "progress.group_mistakes" : "progress.group_long");
            const float w = (std::min)(span, awlui::TextWidth(TextRole::Caption, text));
            awlui::TextAt(ImVec2(x + 12.0f * s + span - w - 12.0f * s, min.y), TextRole::Caption, text, span, T::TextMuted);
        }
        awlui::PushId(static_cast<int>(columns[c]));
        heading("##h_mechanic", x, each, mechanicName(mechanic), static_cast<int>(columns[c]));
        awlui::PopId();
        if (report.measured) {
            const std::string usual = !mechanic.likeKills() ? std::string(L("progress.jobs_apart")) : LF("progress.in_kills", mechanic.kind == MechanicKind::Mistake
                                                                  ? percentText(mechanic.usual).c_str()
                                                                  : rateText(mechanic.usual).c_str());
            const float w = awlui::TextWidth(TextRole::Caption, usual.c_str());
            awlui::TextAt(ImVec2(x + each - 12.0f * s - w, labelY + line * 2.0f), TextRole::Caption, usual.c_str(), 0.0f, T::TextMuted);
        }
    }
    if (sortBy != sort_) {
        sort_ = sortBy;
        sortPlayers();
    }

    // --- The raid ---
    const float top = min.y + kHeaderHeight * s;
    awlui::LineH(ImVec2(min.x, top), width);
    awlui::MoveTo(ImVec2(min.x, top + 1.0f));
    awlui::BeginArea("##raid", ImVec2(width, max.y - top - 1.0f), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float height = kRowHeight * s;
    for (const int i : order_) {
        const PlayerRow& row = report.players[static_cast<size_t>(i)];
        const ImVec2 at = ImGui::GetCursorScreenPos();
        awlui::PushId(i);
        const float y = at.y + (height - awlui::LineHeight(TextRole::Body)) * 0.5f;
        if (awlui::HitArea("##who", ImVec2(kNameWidth * s, height))) {
            view_ = 1;
            me_ = row.guid;
            choice_ = {};
        }
        if (awlui::LastItemHovered()) {
            awlui::FillRect(at, ImVec2(at.x + kNameWidth * s, at.y + height), T::Surface2, 4.0f * s);
        }
        awlui::TextAt(ImVec2(at.x + 10.0f * s, y), TextRole::Body, row.name.c_str(), kNameWidth * s - 20.0f * s, nameColour(row.specId));
        const std::string pulls = std::to_string(row.pulls);
        awlui::TextAt(ImVec2(pullsX + (kPullsWidth - 12.0f) * s - awlui::TextWidth(TextRole::Number, pulls.c_str()),
                             at.y + (height - awlui::LineHeight(TextRole::Number)) * 0.5f),
                      TextRole::Number, pulls.c_str(), 0.0f, T::TextMuted);
        if (cell("##early", ImVec2(earlyX, at.y), ImVec2(kEarlyWidth * s, height),
                 row.earlyDeaths > 0 ? std::to_string(row.earlyDeaths) : kNothing, row.earlyStandsOut, row.earlyDeaths == 0,
                 choice_.player == i && choice_.mechanic == kEarly, row.early)) {
            choice_ = {i, kEarly};
        }
        const auto latestTip = [](const Course& course, bool rate) {
            if (course.all.pulls <= course.latest.pulls || course.all.amount <= 0.0f || !awlui::LastItemHovered()) return;
            const std::string now = rate ? rateText(course.latest.rate()) : std::to_string(static_cast<int>(std::lround(course.latest.amount)));
            awlui::ItemTooltip(LF("progress.latest_tip", course.latest.pulls, now.c_str()).c_str());
        };
        latestTip(row.early, false);
        for (size_t c = 0; c < columns.size(); ++c) {
            const int m = static_cast<int>(columns[c]);
            const Mechanic& mechanic = report.mechanics[columns[c]];
            const Cell& value = row.cells[columns[c]];
            awlui::PushId(m);
            if (cell("##cell", ImVec2(firstX + each * static_cast<float>(c), at.y), ImVec2(each, height), valueText(mechanic, value),
                     value.standsOut, value.theirJob || isNothing(mechanic, value), choice_.player == i && choice_.mechanic == m, value.course)) {
                choice_ = {i, m};
            }
            if (!value.theirJob) latestTip(value.course, mechanic.kind == MechanicKind::TooLong);
            awlui::PopId();
        }
        awlui::MoveTo(ImVec2(at.x, at.y + height));
        awlui::LineH(ImVec2(at.x, at.y + height - 1.0f), width, T::Divider);
        awlui::PopId();
    }
    awlui::Reserve(ImVec2(1.0f, 1.0f));
    awlui::PopSpacing();
    awlui::EndArea();
}

void ProgressScreen::renderMe(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    const auto found = std::ranges::find(report.players, me_, &PlayerRow::guid);
    if (found == report.players.end()) return;
    const int me = static_cast<int>(found - report.players.begin());
    const PlayerRow& row = *found;
    const float width = max.x - min.x;
    const size_t shown = (std::min)(report.nights.size(), static_cast<size_t>(kMostNights));
    const size_t firstNight = report.nights.size() - shown;

    awlui::TextAt(min, TextRole::Heading, row.name.c_str(), width * 0.5f, nameColour(row.specId));
    const std::string about = LF("progress.me_about", row.pulls, static_cast<int>(report.pulls.size()));
    awlui::TextAt(ImVec2(min.x + awlui::TextWidth(TextRole::Heading, row.name.c_str()) + 12.0f * s,
                         min.y + awlui::LineHeight(TextRole::Heading) - awlui::LineHeight(TextRole::Muted) - 1.0f * s),
                  TextRole::Muted, about.c_str(), width * 0.5f);

    // Columns from the right: each night, then kills, the others, and theirs:
    // where they are now, with older pulls fading, and over all pulls
    const float each = 68.0f * s, wide = 92.0f * s;
    const float nightsX = min.x + width - each * static_cast<float>(shown);
    const float killsX = nightsX - wide, raidX = killsX - wide, latestX = raidX - wide, ownX = latestX - wide;
    const float saysX = min.x + (ownX - min.x) * 0.42f;
    const float labelY = min.y + 40.0f * s;
    const auto label = [&](float x, float w, const std::string& text) {
        const float tw = awlui::TextWidth(TextRole::Caption, text.c_str());
        awlui::TextAt(ImVec2(x + w - 12.0f * s - (std::min)(tw, w - 12.0f * s), labelY), TextRole::Caption, text.c_str(), w - 12.0f * s, T::TextSecondary);
    };
    label(ownX, wide, L("progress.col_them"));
    label(latestX, wide, L("progress.col_latest"));
    label(raidX, wide, L("progress.col_raid"));
    if (report.measured) label(killsX, wide, L("progress.col_kills"));
    for (size_t n = 0; n < shown; ++n) label(nightsX + each * static_cast<float>(n), each, nightText(report.nights[firstNight + n].startedAtMs));

    const float top = labelY + 24.0f * s;
    awlui::LineH(ImVec2(min.x, top), width);
    awlui::MoveTo(ImVec2(min.x, top + 1.0f));
    awlui::BeginArea("##me", ImVec2(width, max.y - top - 1.0f), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float height = 36.0f * s;

    const auto line = [&](const Choice& about, const std::string& name, const Course& course, bool rate, const std::string& kills,
                          const std::vector<std::string>& nights, bool standsOut, bool quiet, TrendWords says) {
        const auto text = [rate](float value) { return rate ? rateText(value) : percentText(value); };
        const ImVec2 at = ImGui::GetCursorScreenPos();
        awlui::PushId(about.assignment >= 0 ? 10000 + about.assignment : about.mechanic);
        const bool chosen = choice_ == about;
        if (awlui::HitArea("##line", ImVec2(width, height))) choice_ = about;
        if (chosen || awlui::LastItemHovered()) awlui::FillRect(at, ImVec2(at.x + width, at.y + height), T::Surface2, 4.0f * s);
        if (chosen) awlui::FillRect(at, ImVec2(at.x + 2.0f * s, at.y + height), T::Accent);
        awlui::TextAt(ImVec2(at.x + 10.0f * s, at.y + (height - awlui::LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, name.c_str(),
                      saysX - min.x - 20.0f * s, quiet ? T::TextMuted : T::TextPrimary);
        if (!quiet && says.key) {
            awlui::TextAt(ImVec2(saysX, at.y + (height - awlui::LineHeight(TextRole::Muted)) * 0.5f), TextRole::Muted, L(says.key),
                          ownX - saysX, says.colour);
        }
        const auto figure = [&](float x, float w, const std::string& text, ImVec4 colour) {
            const float tw = awlui::TextWidth(TextRole::Number, text.c_str());
            awlui::TextAt(ImVec2(x + w - 12.0f * s - tw, at.y + (height - awlui::LineHeight(TextRole::Number)) * 0.5f), TextRole::Number,
                          text.c_str(), 0.0f, colour);
        };
        if (standsOut) {
            awlui::FillRect(ImVec2(latestX + 14.0f * s, at.y + 5.0f * s), ImVec2(latestX + wide - 2.0f * s, at.y + height - 5.0f * s),
                            ImVec4(T::Danger.x, T::Danger.y, T::Danger.z, 0.16f), 4.0f * s);
        }
        const std::string own = course.all.pulls > 0 ? text(course.all.rate()) : kNothing;
        const std::string latest = course.all.pulls > 0 ? text(course.now.rate()) : kNothing;
        figure(ownX, wide, own, T::TextSecondary);
        figure(latestX, wide, latest, quiet ? T::TextMuted : T::TextPrimary);
        trendArrow(ImVec2(latestX + wide - 24.0f * s - awlui::TextWidth(TextRole::Number, latest.c_str()), at.y + height * 0.5f), 10.0f * s,
                   course.trend);
        figure(raidX, wide, quiet || course.all.pulls == 0 ? std::string(kNothing) : text(course.others), T::TextSecondary);
        if (report.measured) figure(killsX, wide, kills, T::TextSecondary);
        for (size_t n = 0; n < nights.size(); ++n) {
            figure(nightsX + each * static_cast<float>(n), each, nights[n], nights[n] == kNothing ? T::TextDisabled : T::TextSecondary);
        }
        awlui::MoveTo(ImVec2(at.x, at.y + height));
        awlui::LineH(ImVec2(at.x, at.y + height - 1.0f), width, T::Divider);
        awlui::PopId();
    };
    const auto group = [&](const char* key) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        awlui::TextAt(ImVec2(at.x + 10.0f * s, at.y + 14.0f * s), TextRole::Caption, L(key), width, T::TextMuted);
        awlui::MoveTo(ImVec2(at.x, at.y + 36.0f * s));
    };

    const auto ofPulls = [](int part, int whole) {
        return percentText(static_cast<float>(part) / static_cast<float>((std::max)(1, whole)));
    };

    group("progress.group_share");
    {
        std::vector<std::string> nights;
        for (size_t n = firstNight; n < report.nights.size(); ++n) {
            nights.push_back(row.pullsByNight[n] > 0 ? ofPulls(row.earlyByNight[n], row.pullsByNight[n]) : kNothing);
        }
        line({me, kEarly}, L("progress.early_deaths"), row.early, false, kNothing, nights, row.earlyStandsOut, false,
             row.early.all.pulls > 0 ? trendWords(row.early, row.earlyStandsOut) : TrendWords{});
    }
    MechanicKind kind = MechanicKind::Mistake;
    for (size_t m = 0; m < report.mechanics.size(); ++m) {
        const Mechanic& mechanic = report.mechanics[m];
        const Cell& cell = row.cells[m];
        if (mechanic.kind != kind) {
            kind = mechanic.kind;
            group("progress.group_long");
        }
        const bool rate = mechanic.kind == MechanicKind::TooLong;
        std::vector<std::string> nights;
        for (size_t n = firstNight; n < report.nights.size(); ++n) {
            const float value = cell.byNight[n];
            nights.push_back(value < 0.0f ? std::string(kNothing) : (rate ? rateText(value) : percentText(value)));
        }
        line({me, static_cast<int>(m)}, mechanicName(mechanic), cell.course, rate,
             !mechanic.likeKills() ? std::string(kNothing) : rate ? rateText(mechanic.usual) : percentText(mechanic.usual), nights, cell.standsOut, cell.theirJob,
             cell.course.all.pulls > 0 ? trendWords(cell.course, cell.standsOut) : TrendWords{});
    }
    // What the note gives them. Habits aren't duties, so those stay out.
    bool first = true;
    for (size_t i = 0; card_->fromNote && i < card_->plan.list.size(); ++i) {
        const Assignment& a = card_->plan.list[i];
        if (a.player != me) continue;
        if (std::exchange(first, false)) group("progress.group_plan");
        std::vector<std::string> nights;
        for (size_t n = firstNight; n < report.nights.size(); ++n) nights.push_back(a.byNight[n] < 0.0f ? std::string(kNothing) : percentText(a.byNight[n]));
        line({me, -1, static_cast<int>(i)}, assignmentName(a), a.course, false, kNothing, nights, a.standsOut, false, assignmentWords(a, true));
    }
    awlui::Reserve(ImVec2(1.0f, 1.0f));
    awlui::PopSpacing();
    awlui::EndArea();
}

// The clipboard's note, for every boss in it
void ProgressScreen::pasteNote() {
    const char* text = ImGui::GetClipboardText();
    const std::vector<RaidNote> notes = readNotes(text ? text : "");
    if (notes.empty()) {
        noteSays_ = L("progress.note_none");
        return;
    }
    noteSays_.clear();
    const RaidNote* here = nullptr;
    for (const RaidNote& note : notes) {
        const uint32_t difficulty = note.difficulty != 0 ? note.difficulty : difficulty_;
        if (reader_) reader_->setNote(note.encounterId, difficulty, note.text);
        if (note.encounterId == encounterId_ && difficulty == difficulty_) here = &note;
    }
    if (here) return;   // the page shows it
    const RaidNote& other = notes.front();
    const auto known = std::ranges::find(*bosses_, other.encounterId, &Boss::encounterId);
    std::string name = known != bosses_->end() ? known->name : other.name;
    if (name.empty()) name = std::to_string(other.encounterId);
    if (other.difficulty != 0) {
        name += kDot + std::string(L(awlui::names::difficultyKey(static_cast<int>(other.difficulty), awlui::names::DifficultyIds::Game)));
    }
    noteSays_ = LF("progress.note_other", name.c_str());
}

// What the list goes by, with the buttons for a note. Returns its height.
float ProgressScreen::renderPlanBar(ImVec2 min, float width) {
    const float s = awlui::Scale();
    const Assignments& plan = card_->plan;
    const bool noted = card_->fromNote;
    float x = min.x + width;
    const auto button = [&](const char* label, awlui::ButtonVariant variant) {
        x -= awlui::ButtonWidth(label);
        awlui::MoveTo(ImVec2(x, min.y));
        const bool clicked = awlui::Button(label, variant);
        x -= 8.0f * s;
        return clicked;
    };
    if (button(L(noted ? "progress.note_replace" : "progress.note_paste"), noted ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Primary)) {
        pasteNote();
    }
    if (noted && button(L("progress.note_remove"), awlui::ButtonVariant::Ghost)) {
        noteSays_ = plan.notes > 1 ? L("progress.note_back") : "";
        if (reader_) reader_->setNote(encounterId_, difficulty_, "");
    }
    if (!noted && !card_->habits.empty() && button(L("progress.note_copy"), awlui::ButtonVariant::Secondary)) {
        ImGui::SetClipboardText(card_->habits.c_str());
        noteSays_ = L("progress.note_copied");
    }
    const float room = x - min.x - 8.0f * s;
    awlui::TextAt(min, TextRole::Subheading, L(noted ? "progress.plan_title" : "progress.habits_title"), room);
    float y = min.y + awlui::LineHeight(TextRole::Subheading) + 4.0f * s;
    const auto say = [&](const std::string& text, ImVec4 colour = T::TextSecondary) {
        awlui::MoveTo(ImVec2(min.x, y));
        y += awlui::Paragraph(TextRole::Muted, text.c_str(), room, 20.0f * s, colour) + 4.0f * s;
    };
    say(noted ? LF("progress.plan_about", plan.cooldowns, rateText(kFullCreditMs / 1000.0f).c_str(), kHalfCreditMs / 1000) : std::string(L(plan.list.empty() ? "progress.habits_none" : "progress.habits_about")));
    if (noted && !card_->report.pulls.empty()) {
        if (plan.since < 0) {
            say(L("progress.plan_no_pull"));
        } else if (plan.since >= (plan.notes > 1 ? 1 : kManyLeftOut)) {
            const std::string from = dateText(card_->report.pulls[static_cast<size_t>(plan.since)].startedAtMs);
            say(LF(plan.notes > 1 ? "progress.plan_since_before" : "progress.plan_since", from.c_str()));
        }
    }
    if (!noteSays_.empty()) say(noteSays_, T::TextPrimary);
    std::string left;
    const auto add = [&left](const std::string& text) { left += (left.empty() ? "" : kDot) + text; };
    if (!plan.strangers.empty()) {
        std::string names;
        for (const std::string& name : plan.strangers) names += (names.empty() ? "" : ", ") + name;
        add(LF("progress.note_strangers", names.c_str()));
    }
    if (plan.groups > 0) add(LF("progress.note_groups", plan.groups));
    if (plan.unplaced > 0) add(LF("progress.note_unplaced", plan.unplaced));
    if (plan.texts > 0) add(LF("progress.note_texts", plan.texts));
    if (!left.empty()) say(left);
    return y - min.y + 12.0f * s;
}

// Every cooldown in the order of the fight, and how often it is missed
void ProgressScreen::renderAssignments(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    const Assignments& plan = card_->plan;
    const float width = max.x - min.x;
    const float barTop = min.y + renderPlanBar(min, width);
    if (plan.list.empty()) return;

    // Columns: when, for what (when the note says), who, with what, what can
    // be said about it, and the figures from the right
    const bool forWhat = std::ranges::any_of(plan.list, [](const Assignment& a) { return !bossSpellName(a.bossSpellId).empty(); });
    const float whenW = 62.0f * s, figureW = 84.0f * s, usualW = 96.0f * s;
    const float forX = whenW, whoX = forX + (forWhat ? 180.0f * s : 0.0f), whatX = whoX + 140.0f * s, saysX = whatX + 230.0f * s;
    const float usualX = width - usualW, othersX = usualX - figureW, missedX = othersX - figureW, pullsX = missedX - figureW;
    const float line = awlui::LineHeight(TextRole::Caption);
    const auto left = [&](float x, const char* key) { awlui::TextAt(ImVec2(min.x + x + 10.0f * s, barTop), TextRole::Caption, L(key), 0.0f, T::TextSecondary); };
    const auto right = [&](float x, float w, const char* key) {
        awlui::TextAt(ImVec2(min.x + x + w - 12.0f * s - awlui::TextWidth(TextRole::Caption, L(key)), barTop), TextRole::Caption, L(key), 0.0f, T::TextSecondary);
    };
    left(0.0f, "progress.col_due");
    if (forWhat) left(forX, "progress.col_for");
    left(whoX, "common.player");
    left(whatX, "progress.col_cooldown");
    right(pullsX, figureW, "common.pulls");
    right(missedX, figureW, "progress.col_missed");
    right(othersX, figureW, "progress.col_raid");
    right(usualX, usualW, "progress.col_usually");

    const float top = barTop + line + 8.0f * s;
    awlui::LineH(ImVec2(min.x, top), width);
    awlui::MoveTo(ImVec2(min.x, top + 1.0f));
    awlui::BeginArea("##plan", ImVec2(width, max.y - top - 1.0f), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float height = 32.0f * s, icon = 20.0f * s;
    const bool phases = plan.list.back().phase > 1.0f;
    float phase = 0.0f;
    for (size_t i = 0; i < plan.list.size(); ++i) {
        const Assignment& a = plan.list[i];
        const PlayerRow& row = report.players[static_cast<size_t>(a.player)];
        if (phases && a.phase != phase) {
            phase = a.phase;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            awlui::TextAt(ImVec2(at.x + 10.0f * s, at.y + 12.0f * s), TextRole::Caption, LF("progress.note_phase", notePhase(phase).c_str()).c_str(), width, T::TextMuted);
            awlui::MoveTo(ImVec2(at.x, at.y + 32.0f * s));
        }
        const Choice about{a.player, -1, static_cast<int>(i)};
        const bool quiet = !a.judged();
        awlui::PushId(static_cast<int>(i));
        const awlui::RowState r = awlui::BeginRow("##assigned", width, height, choice_ == about);
        if (r.clicked) choice_ = about;
        awlui::CellText(r, 10.0f * s, whenW, TextRole::Number, awlui::format::formatDuration(a.atMs).c_str(), T::TextSecondary);
        if (forWhat) awlui::CellText(r, forX + 10.0f * s, whoX - forX - 20.0f * s, TextRole::Muted, bossSpellName(a.bossSpellId).c_str());
        awlui::CellText(r, whoX + 10.0f * s, whatX - whoX - 20.0f * s, TextRole::Body, row.name.c_str(), nameColour(row.specId));
        float x = whatX + 10.0f * s;
        if (icons_ && r.visible) {
            awlui::CellIcon(r, x, icons_->getSpellIcon(a.spellId), icon);
            x += icon + 8.0f * s;
        }
        awlui::CellText(r, x, saysX - x - 10.0f * s, TextRole::Body, SPELL_NAME(a.spellId), quiet ? T::TextMuted : T::TextPrimary);
        if (const TrendWords says = assignmentWords(a, card_->fromNote); says.key && (quiet || a.standsOut || a.course.trend != Trend::Same)) {
            awlui::CellText(r, saysX + 10.0f * s, pullsX - saysX, TextRole::Muted, L(says.key), says.colour);
        }
        if (a.due > 0) awlui::CellFigure(r, pullsX + figureW - 12.0f * s, std::to_string(a.due).c_str(), T::TextMuted);
        if (!quiet) {
            const std::string missed = a.course.all.amount > 0.0f ? percentText(a.course.now.rate()) : kNothing;
            if (a.standsOut) {
                awlui::FillRect(ImVec2(r.min.x + missedX + 14.0f * s, r.min.y + 4.0f * s), ImVec2(r.min.x + missedX + figureW - 2.0f * s, r.max.y - 4.0f * s),
                                ImVec4(T::Danger.x, T::Danger.y, T::Danger.z, 0.16f), 4.0f * s);
            }
            awlui::CellFigure(r, missedX + figureW - 12.0f * s, missed.c_str(), a.course.all.amount > 0.0f ? T::TextPrimary : T::TextDisabled);
            trendArrow(ImVec2(r.min.x + missedX + figureW - 24.0f * s - awlui::TextWidth(TextRole::Number, missed.c_str()), (r.min.y + r.max.y) * 0.5f),
                       10.0f * s, a.course.trend);
            awlui::CellFigure(r, othersX + figureW - 12.0f * s, percentText(a.course.others).c_str(), T::TextSecondary);
            if (a.usuallyMs) {
                const float off = static_cast<float>(*a.usuallyMs) / 1000.0f;
                const std::string text = std::abs(*a.usuallyMs) <= kFullCreditMs ? std::string(L("progress.on_time"))
                                                              : LF("progress.seconds", ((off > 0.0f ? "+" : "") + rateText(off)).c_str());
                awlui::CellFigure(r, usualX + usualW - 12.0f * s, text.c_str(), T::TextSecondary);
            }
        }
        awlui::EndRow();
        awlui::PopId();
    }
    awlui::Reserve(ImVec2(1.0f, 1.0f));
    awlui::PopSpacing();
    awlui::EndArea();
}

void ProgressScreen::renderAssignmentDetails(ImVec2 min, float width, float bottom) {
    const float s = awlui::Scale();
    const Assignment& a = card_->plan.list[static_cast<size_t>(choice_.assignment)];
    const PlayerRow& row = card_->report.players[static_cast<size_t>(a.player)];
    const Course& course = a.course;
    float y = min.y, x = min.x;
    if (icons_) {
        const float size = 32.0f * s;
        ImGui::GetWindowDrawList()->AddImageRounded(icons_->getSpellIcon(a.spellId), ImVec2(x, y), ImVec2(x + size, y + size), ImVec2(0, 0),
                                                    ImVec2(1, 1), IM_COL32_WHITE, 4.0f * s);
        x += size + 10.0f * s;
    }
    awlui::TextAt(ImVec2(x, y), TextRole::Subheading, SPELL_NAME(a.spellId), width - (x - min.x));
    y += awlui::LineHeight(TextRole::Subheading) + 2.0f * s;
    awlui::TextAt(ImVec2(x, y), TextRole::Body, row.name.c_str(), width - (x - min.x), nameColour(row.specId));
    y += awlui::LineHeight(TextRole::Body) + 10.0f * s;
    if (const TrendWords says = assignmentWords(a, card_->fromNote); says.key) {
        awlui::MoveTo(ImVec2(min.x, y));
        y += awlui::Paragraph(TextRole::Body, L(says.key), width, 20.0f * s, says.colour) + 8.0f * s;
    }

    std::string words;
    const auto add = [&words](const std::string& sentence) { words += (words.empty() ? "" : " ") + sentence; };
    const std::string at = awlui::format::formatDuration(a.atMs);
    add(a.phase > 1.0f ? LF("progress.say_due_phase", at.c_str(), notePhase(a.phase).c_str()) : LF("progress.say_due", at.c_str()));
    if (const std::string boss = bossSpellName(a.bossSpellId); !boss.empty()) add(LF("progress.say_due_for", boss.c_str()));
    if (a.neverCast) {
        add(L("progress.say_never"));
    } else if (a.tooOften) {
        add(L("progress.say_often"));
    } else if (a.notYet) {
        add(L("progress.say_not_yet"));
    } else if (a.due > 0) {
        const auto dateOf = [&](int pull) { return dateText(card_->report.pulls[static_cast<size_t>(pull)].startedAtMs); };
        if (a.wasAtMs && a.movedIn != 0) {
            const std::string was = awlui::format::formatDuration(*a.wasAtMs);
            add(a.movedIn < 0 ? LF("progress.say_moves", was.c_str()) : LF("progress.say_moved", dateOf(a.movedIn).c_str(), was.c_str()));
        }
        if (a.since >= kManyLeftOut) add(LF("progress.say_since", dateOf(a.since).c_str()));
        add(LF("progress.say_used", a.onTime, a.due));
        if (a.early > 0) add(LF("progress.say_pressed_early", a.early));
        if (a.late > 0) add(LF("progress.say_pressed_late", a.late));
        if (a.none > 0) add(LF("progress.say_pressed_none", a.none));
        if (a.dead > 0) add(LF("progress.say_dead", a.dead));
        if (a.usuallyMs && std::abs(*a.usuallyMs) > kFullCreditMs) {
            add(LF(*a.usuallyMs > 0 ? "progress.say_usually_late" : "progress.say_usually_early", rateText(static_cast<float>(std::abs(*a.usuallyMs)) / 1000.0f).c_str()));
        }
        if (card_->fromNote) add(LF("progress.say_others_plan", percentText(course.now.rate()).c_str(), percentText(course.others).c_str()));
    }
    if (a.standsOut) add(luckText(course.luck));
    awlui::MoveTo(ImVec2(min.x, y));
    y += awlui::Paragraph(TextRole::Muted, words.c_str(), width, 20.0f * s) + 14.0f * s;
    if (!a.judged()) return;
    const float chart = courseChart(
        ImVec2(min.x, y), width, course, L("progress.chart_others"),
        [](const Course::Step& step) { return std::pair(step.own.rate(), step.others); }, percentText);
    if (chart > 0.0f) y += chart + 16.0f * s;
    renderMoments(ImVec2(min.x, y), width, bottom, L("progress.list_missed"), a.missed, &a.how);
}

void ProgressScreen::renderDetails(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    awlui::FillRect(min, max, T::Surface1, T::RadiusCard * s);
    const float pad = 16.0f * s, width = max.x - min.x - pad * 2.0f;
    float y = min.y + pad;
    const float x = min.x + pad;
    if (choice_.player < 0) {
        awlui::TextAt(ImVec2(x, y), TextRole::Subheading, L("progress.pick_title"), width);
        awlui::MoveTo(ImVec2(x, y + awlui::LineHeight(TextRole::Subheading) + 8.0f * s));
        awlui::Paragraph(TextRole::Muted, L(view_ == 0 ? "progress.pick_hint" : view_ == 1 ? "progress.pick_hint_me" : "progress.pick_hint_plan"), width, 20.0f * s);
        return;
    }
    if (choice_.assignment >= 0) {
        renderAssignmentDetails(ImVec2(x, y), width, max.y - pad);
        return;
    }
    const PlayerRow& row = report.players[static_cast<size_t>(choice_.player)];
    const bool early = choice_.mechanic == kEarly;
    const Mechanic* mechanic = early ? nullptr : &report.mechanics[static_cast<size_t>(choice_.mechanic)];
    const Cell* cell = early ? nullptr : &row.cells[static_cast<size_t>(choice_.mechanic)];

    awlui::TextAt(ImVec2(x, y), TextRole::Subheading, early ? L("progress.early_deaths") : mechanicName(*mechanic).c_str(), width);
    y += awlui::LineHeight(TextRole::Subheading) + 2.0f * s;
    awlui::TextAt(ImVec2(x, y), TextRole::Body, row.name.c_str(), width, nameColour(row.specId));
    y += awlui::LineHeight(TextRole::Body) + 10.0f * s;

    const Course& course = early ? row.early : cell->course;
    const bool rate = !early && mechanic->kind == MechanicKind::TooLong, theirs = early || !cell->theirJob;
    const bool standsOut = early ? row.earlyStandsOut : cell->standsOut;
    const auto text = [rate](float value) { return rate ? rateText(value) : percentText(value); };
    if (theirs && course.all.pulls > 0) {
        const TrendWords says = trendWords(course, standsOut);
        awlui::MoveTo(ImVec2(x, y));
        y += awlui::Paragraph(TextRole::Body, L(says.key), width, 20.0f * s, says.colour) + 8.0f * s;
    }

    // What it goes by, in words
    std::string words;
    const auto add = [&words](const std::string& sentence) { words += (words.empty() ? "" : " ") + sentence; };
    const bool older = course.all.pulls > course.latest.pulls;
    if (!theirs) {
        add(L("progress.say_tank"));
    } else if (rate) {
        add(LF("progress.say_long", rateText(cell->perMinute).c_str()));
        if (older) add(LF("progress.say_latest_long", course.latest.pulls, rateText(course.latest.rate()).c_str()));
        add(LF("progress.say_others", rateText(course.others).c_str()));
        if (mechanic->likeKills()) add(LF("progress.say_kills_long", rateText(mechanic->usual).c_str()));
    } else {
        add(LF(early ? "progress.say_early" : "progress.say_mistake", static_cast<int>(std::lround(course.all.amount)), course.all.pulls));
        if (older) add(LF("progress.say_latest", course.latest.pulls, static_cast<int>(std::lround(course.latest.amount))));
        add(LF("progress.say_others", percentText(course.others).c_str()));
        if (early) {
            std::string killers;
            for (size_t i = 0; i < row.killers.size() && i < 4; ++i) {
                const uint32_t id = row.killers[i].spellId;
                std::string name = row.killers[i].name;
                if (id == kFallingSpell) name = L("progress.falling");
                if (id == kMeleeSpell) name = L("progress.melee");
                if (name.empty()) name = L("progress.unknown");
                killers += (killers.empty() ? "" : ", ") + LF("progress.times", name.c_str(), row.killers[i].count);
            }
            if (!killers.empty()) add(LF("progress.say_killers", killers.c_str()));
        } else if (mechanic->likeKills()) {
            add(report.measured ? LF("progress.say_kills", percentText(mechanic->usual).c_str()) : std::string(L("progress.say_unmeasured")));
        }
    }
    if (theirs && cell && cell->assigned > 0) add(LF("progress.say_assigned", cell->assigned));
    if (standsOut) add(luckText(course.luck));
    awlui::MoveTo(ImVec2(x, y));
    y += awlui::Paragraph(TextRole::Muted, words.c_str(), width, 20.0f * s) + 14.0f * s;
    if (theirs) {
        const float chart = courseChart(
            ImVec2(x, y), width, course, L("progress.chart_others"),
            [](const Course::Step& step) { return std::pair(step.own.rate(), step.others); }, text);
        if (chart > 0.0f) y += chart + 16.0f * s;
    }
    renderMoments(ImVec2(x, y), width, max.y - pad, L(early ? "progress.list_deaths" : (rate ? "progress.list_long" : "progress.list_hits")),
                  early ? row.deathMoments : cell->moments);
}

void ProgressScreen::renderMoments(ImVec2 min, float width, float bottom, const char* caption, const std::vector<Moment>& moments,
                                   const std::vector<Miss>* how) {
    if (moments.empty()) return;
    const float s = awlui::Scale();
    const ProgressReport& report = card_->report;
    awlui::TextAt(min, TextRole::Caption, caption, width, T::TextMuted);
    const float y = min.y + awlui::LineHeight(TextRole::Caption) + 6.0f * s;
    awlui::LineH(ImVec2(min.x, y), width);
    awlui::MoveTo(ImVec2(min.x, y + 1.0f));
    awlui::BeginArea("##moments", ImVec2(width, bottom - y), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float rowWidth = awlui::Available().x - 4.0f * s;
    for (size_t i = 0; i < moments.size(); ++i) {
        const PullLine& pull = report.pulls[moments[i].pull];
        awlui::PushId(static_cast<int>(i));
        const awlui::RowState line = awlui::BeginRow("##moment", rowWidth, kRowHeight * s);
        const std::string when = dateText(pull.startedAtMs) + " " + timeText(pull.startedAtMs);
        const std::string at = awlui::format::formatDuration(moments[i].atMs);
        const char* watch = L("progress.watch");
        const float watchWidth = awlui::TextWidth(TextRole::Body, watch) + 8.0f * s;
        awlui::CellText(line, 6.0f * s, rowWidth * (how ? 0.4f : 0.55f), TextRole::Body, when.c_str());
        if (how) {
            const Miss& miss = (*how)[i];
            const bool part = miss.press != Press::None && creditFor(miss.offMs) > 0.0f;
            awlui::CellText(line, rowWidth * 0.41f, rowWidth * 0.25f, TextRole::Muted, pressText(miss).c_str(), part ? T::TextMuted : T::TextSecondary);
        }
        awlui::CellFigure(line, rowWidth - watchWidth - 16.0f * s, at.c_str(), T::TextSecondary);
        awlui::CellText(line, rowWidth - watchWidth, watchWidth, TextRole::Body, watch, line.hovered ? T::AccentHover : T::Accent);
        if (line.clicked) {
            const Card::Place& place = card_->places[pull.source];
            pick_ = {place.log, place.startMs, moments[i].atMs};
            picked_ = true;
        }
        awlui::EndRow();
        awlui::PopId();
    }
    awlui::PopSpacing();
    awlui::EndArea();
}

#if AWOWLAB_UI_CAPTURE
void ProgressScreen::showForCapture(std::vector<Boss> bosses, std::shared_ptr<const Card> card, bool me, int player, int column) {
    reader_.reset();
    bosses_ = std::make_shared<const std::vector<Boss>>(std::move(bosses));
    encounterId_ = card->encounterId;
    difficulty_ = card->difficulty;
    view_ = me ? 1 : 0;
    takeCard(std::move(card));
    if (player == -1) return;
    if (me) me_ = card_->report.players[static_cast<size_t>(player)].guid;
    choice_ = {player, column < 0 ? kEarly : column};
}

void ProgressScreen::showPlanForCapture(std::vector<Boss> bosses, std::shared_ptr<const Card> card, int line) {
    showForCapture(std::move(bosses), std::move(card), false, -1, -1);
    view_ = 2;
    if (line >= 0) choice_ = {card_->plan.list[static_cast<size_t>(line)].player, -1, line};
}
#endif

}  // namespace progress

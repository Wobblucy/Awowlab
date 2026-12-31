#include "Planner/PullPage.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/CombatLogsFolder.h"
#include "Core/FightIndex.h"
#include "Core/FileDialog.h"
#include "Core/LastRaid.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanSheet.h"
#include "Core/Settings/WclSettings.h"
#include "Core/Utils/FileNameUtils.h"
#include "Planner/PlanMarks.h"
#include "Planner/RaidMenu.h"
#include "UI/Panels/WarcraftLogs/ReportStrip.h"
#include "warcraftlogs_manager/include/Storage/ResponseCache.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

using awlui::TextRole;
using fight_plan::Does;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr int32_t kLeast = 5000;         // ms of a pull that make a plan
constexpr uint32_t kTestRealm = 50000;   // which reports add to a boss's number there
constexpr int32_t kBefore = 20000, kAfter = 30000;   // around the moment a stage begins, for how one becomes the next

// "Stage One" of "Stage One: Crystalline Assault"
std::string shortName(const std::string& stage) {
    std::string name = stage.substr(0, (std::min)(stage.find(':'), stage.find("\xEF\xBC\x9A")));
    while (name.ends_with(' ')) name.pop_back();
    return name.empty() ? stage : name;
}

int32_t pullMs(double seconds) { return static_cast<int32_t>(std::lround(seconds * 1000)); }

}  // namespace

PullPage::PullPage() = default;
PullPage::~PullPage() = default;

void PullPage::open(uint32_t encounter, std::string boss) {
    encounter_ = encounter;
    boss_ = std::move(boss);
    if (!strip_) {
        strip_ = std::make_unique<ReportStrip>();
        strip_->setSavedReports([this](const ReportStrip::Link& link) {
            if (!reports_) return false;
            return link.fight > 0 ? reports_->hasCachedFightEvents(link.code, link.fight) : reports_->hasCachedReport(link.code);
        });
    }
    FightIndex index;
    index.load();
    std::vector<IndexedSource> sources;
    std::unordered_set<std::string> names;
    for (IndexedSource source : index.sources()) {
        const bool log = source.kind == IndexedSource::Kind::Log;
        std::erase_if(source.pulls, [&](const IndexedPull& pull) { return fightKindOf(pull, log) != FightKind::Raid || (encounter && pull.encounterId % kTestRealm != encounter); });
        for (const IndexedPull& pull : source.pulls) names.insert(pull.name);
        if (!source.pulls.empty()) sources.push_back(std::move(source));
    }
    newNames_.insert(newNames_.end(), names.begin(), names.end());
    any_ = !sources.empty();
    pulls_.build(sources, [this](const std::string& code, int32_t fight) { return !reports_ || reports_->hasCachedFightEvents(code, fight); });
}

void PullPage::take(fight_plan::PullSketch sketch, Wish from) {
    source_ = std::move(from);
    sketch_ = std::move(sketch);
    problem_.clear();
    // What was wrong with a link before is settled
    if (strip_) strip_->close();
    link_[0] = '\0';
    lastLink_.clear();
    fromMs_ = 0;
    untilMs_ = pullMs(sketch_->seconds);
    newNames_.push_back(sketch_->boss);
    for (const auto& unit : sketch_->units) newNames_.push_back(unit.name);
    for (const auto& cast : sketch_->casts) newNames_.push_back(cast.ability.name);
    for (const auto& stage : sketch_->stages) newNames_.push_back(stage.name);
    for (const auto& person : sketch_->people) newNames_.push_back(person.name);
}

void PullPage::fail(std::string why) { problem_ = std::move(why); }

void PullPage::reportFailed() {
    awow::WclLoadFailure& failure = awow::wclLoadFailure();
    if (failure.kind == awow::WclFailure::None || !strip_) return;
    strip_->openFailed(failure);
    std::snprintf(link_, sizeof(link_), "%s", failure.url.c_str());
    lastLink_ = link_;
    failure = {};
}

fight_plan::FightPlan PullPage::plan() const {
    const double from = fromMs_ / 1000.0, until = untilMs_ >= pullMs(sketch_->seconds) ? sketch_->seconds : untilMs_ / 1000.0;
    std::string name = sketch_->boss;
    if (fromMs_ > 0 || until < sketch_->seconds) {
        // A stage or the change between two by name, another stretch by its clock
        const std::vector<Part> parts = this->parts();
        const auto same = std::ranges::find_if(parts, [&](const Part& p) { return p.from == fromMs_ && p.until == untilMs_; });
        const auto change = std::ranges::find_if(parts, [&](const Part& p) { return p.change && fromMs_ >= p.first && untilMs_ <= p.last && fromMs_ < p.at && untilMs_ > p.at; });
        if (same != parts.end()) name += ", " + same->name;
        else if (change != parts.end()) name += ", " + change->name;
        else name += ", " + awlui::format::formatDuration(fromMs_) + "-" + awlui::format::formatDuration(untilMs_);
    }
    return fight_plan::planFrom(*sketch_, from, until, name);
}

std::vector<PullPage::Part> PullPage::parts() const {
    const int32_t whole = pullMs(sketch_->seconds);
    std::vector<Part> parts{{L("planner.whole_pull"), 0, whole}};
    const auto& stages = sketch_->stages;
    if (stages.size() < 2) return parts;
    const auto end = [&](size_t i) { return i + 1 < stages.size() ? pullMs(stages[i + 1].at) : whole; };
    for (size_t i = 0; i < stages.size(); ++i) {
        const int32_t from = pullMs(stages[i].at), until = end(i);
        parts.push_back({stages[i].name, from, until});
        if (i + 1 == stages.size()) break;
        // "Stage Two into Three": the words both begin with once
        const std::string a = shortName(stages[i].name), b = shortName(stages[i + 1].name);
        size_t shared = 0;
        for (size_t k = 0; k < (std::min)(a.size(), b.size()) && a[k] == b[k]; ++k) {
            if (a[k] == ' ') shared = k + 1;
        }
        Part change{LF("planner.into_fmt", a.c_str(), b.c_str() + shared), (std::max)(from, until - kBefore), (std::min)(end(i + 1), until + kAfter)};
        change.change = true;
        change.first = from;
        change.at = until;
        change.last = end(i + 1);
        parts.push_back(std::move(change));
    }
    return parts;
}

// ---- Which pull -----------------------------------------------------------------------------------------------------

float PullPage::stripHeight() const { return strip_ && strip_->isOpen() ? 52.0f * awlui::Scale() : 0.0f; }

void PullPage::drawStrip(ImVec2 min, ImVec2 max, float margin) {
    // A link that was pasted just now has opened it, and it has no room yet
    if (!strip_ || (strip_->isOpen() && max.y <= min.y)) return;
    const float caption = min.x + margin + awlui::TextWidth(TextRole::Caption, L("wcl.strip_label")) + 24.0f * awlui::Scale();
    if (strip_->render(min, max, margin, caption)) wishForLink();
}

void PullPage::submit() {
    lastLink_ = link_;
    problem_.clear();
    if (strip_->submit(link_)) wishForLink();
}

void PullPage::wishForLink() {
    wish_ = Wish{{}, INT32_MIN, strip_->load().url, -1, strip_->load().accessToken};
    link_[0] = '\0';
    lastLink_.clear();
}

void PullPage::drawChoice(ImVec2 min, ImVec2 max, const char* hint) {
    const float s = awlui::Scale(), width = max.x - min.x;
    awlui::MoveTo(min);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::Paragraph(TextRole::Body, hint, (std::min)(width, 760.0f * s), awlui::LineHeight(TextRole::Body) + 5.0f * s, T::TextSecondary);
    awlui::Gap(14.0f * s);
    // What somebody wants between two pulls
    if (awlui::Button(L("planner.last_pull"), awlui::ButtonVariant::Primary)) {
        problem_.clear();
        const std::filesystem::path log = awow::lastLogWith(logsFolder(), encounter_);
        if (log.empty()) problem_ = encounter_ ? LF("planner.last_pull_none_fmt", boss_.c_str()) : L("planner.last_pull_none");
        else wish_ = Wish{.log = awow::files::utf8FromPath(log), .lastOf = encounter_};
    }
    awlui::ItemTooltip(L("planner.last_pull_tip"));
    awlui::SameLineGap(8.0f * s);
    const char* browse = L("home.open_log");
    const float button = awlui::ButtonWidth(browse, awlui::ButtonSize::Md, true);
    if (awlui::PasteField("##planner_paste", link_, sizeof(link_), L("home.wcl_hint"), (std::min)(360.0f * s, width - button - 8.0f * s))) {
        submit();
    } else if (strip_->isOpen() && lastLink_ != link_) {
        lastLink_ = link_;
        strip_->edited(link_);
    }
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(browse, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Folder)) {
        const std::string file = FileDialog::openCombatLogFile(awow::combatLogsFolder().string());
        if (!file.empty()) wish_ = Wish{file};
    }
    if (!problem_.empty()) {
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Body, problem_.c_str(), width, awlui::LineHeight(TextRole::Body) + 4.0f * s, T::Danger);
    }
    awlui::Gap(18.0f * s);
    const float top = awlui::Cursor().y;
    if (!any_) {
        awlui::Paragraph(TextRole::Secondary, encounter_ ? LF("planner.no_pulls_of_fmt", boss_.c_str()).c_str() : L("planner.no_pulls"), width, awlui::LineHeight(TextRole::Secondary) + 4.0f * s, T::TextMuted);
    } else {
        const RecentRow* row = nullptr;
        int pull = -1;
        if (pulls_.draw(min.x, top, max.x, max.y, awlui::DisplaySize().x, L("planner.pick_pull"), &row, &pull) && pull >= 0) {
            const auto at = static_cast<size_t>(pull);
            if (row->source == RecentRow::Source::LocalLog) {
                if (row->missing) problem_ = LF("home.load_failed", row->sourceLabel.c_str(), L("home.reason_unreadable"));
                else if (at < row->pullStartMs.size()) wish_ = Wish{row->logPath, row->pullStartMs[at]};
            } else if (at < row->fightIds.size()) {
                wish_ = Wish{{}, INT32_MIN, row->reportCode, row->fightIds[at]};
            }
        }
    }
    awlui::PopSpacing();
}

// ---- What of it -----------------------------------------------------------------------------------------------------

bool PullPage::drawPull(const fight_plan::PlanSheet& sheet, float width) {
    const float s = awlui::Scale();
    const int32_t whole = pullMs(sketch_->seconds);
    const int32_t from = fromMs_, until = untilMs_;
    awlui::SectionCaption(L("planner.how_much"), nullptr, T::TextMuted, width);
    awlui::Gap(8.0f * s);
    // All of it, one stage, or the change from one to the next
    const std::vector<Part> parts = this->parts();
    const ImVec2 at = awlui::Cursor();
    const float line = (T::ControlHeight + 4.0f) * s;
    float x = 0, y = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        // A stage that comes again is told apart by when
        std::string says = parts[i].name;
        if (std::ranges::count(parts, parts[i].name, &Part::name) > 1) says += "  " + awlui::format::formatDuration(parts[i].change ? parts[i].at : parts[i].from);
        const float wide = (std::min)(width, awlui::ButtonWidth(says.c_str()));
        if (x > 0 && x + wide > width) x = 0, y += line;
        awlui::MoveTo(ImVec2(at.x + x, at.y + y));
        awlui::PushId(static_cast<int>(i));
        const bool now = parts[i].from == fromMs_ && parts[i].until == untilMs_;
        if (awlui::Button(says.c_str(), now ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost)) {
            fromMs_ = parts[i].from;
            untilMs_ = parts[i].until;
        }
        awlui::PopId();
        x += wide + 2.0f * s;
    }
    awlui::MoveTo(at);
    awlui::Reserve(ImVec2(width, y + line));
    awlui::Gap(6.0f * s);
    awlui::NumberSpec clock;
    clock.clock = true;
    clock.step = 1000;
    clock.hi = (std::max)(0, untilMs_ - kLeast);
    const float middle = (T::ControlHeight * s - awlui::LineHeight(TextRole::Body)) * 0.5f;
    const ImVec2 row = awlui::Cursor();
    float after = row.x;
    const auto word = [&](const char* text) {
        awlui::TextAt(ImVec2(after, row.y + middle), TextRole::Body, text, 0.0f, T::TextSecondary);
        after += awlui::TextWidth(TextRole::Body, text) + 8.0f * s;
        awlui::MoveTo(ImVec2(after, row.y));
        after += 112.0f * s + 8.0f * s;
    };
    word(L("planner.how_much_from"));
    awlui::NumberField("##pullfrom", &fromMs_, clock, 112.0f * s);
    clock.lo = (std::min)(whole, fromMs_ + kLeast);
    clock.hi = whole;
    word(L("planner.repeat_to"));
    awlui::NumberField("##pulluntil", &untilMs_, clock, 112.0f * s);
    awlui::MoveTo(row);
    awlui::Reserve(ImVec2(width, T::ControlHeight * s));
    awlui::Gap(20.0f * s);

    // What comes along
    awlui::SectionCaption(L("planner.comes_along"), nullptr, T::TextMuted, width);
    awlui::Gap(4.0f * s);
    const auto pair = [&](const std::string& what, const std::string& times, const std::string& brings) {
        const ImVec2 here = awlui::Cursor();
        const float name = width * 0.44f, lineH = awlui::LineHeight(TextRole::Body) + 4.0f * s, pad = 7.0f * s;
        awlui::TextAt(ImVec2(here.x, here.y + pad), TextRole::Body, what.c_str(), name - 44.0f * s);
        const float timesW = awlui::TextWidth(TextRole::NumberSmall, times.c_str());
        awlui::TextAt(ImVec2(here.x + name - 14.0f * s - timesW, here.y + pad + 2.0f * s), TextRole::NumberSmall, times.c_str(), 0.0f, T::TextMuted);
        const float tall = awlui::WrappedHeight(TextRole::Body, brings.c_str(), width - name, lineH);
        awlui::MoveTo(ImVec2(here.x + name, here.y + pad));
        awlui::Paragraph(TextRole::Body, brings.c_str(), width - name, lineH, T::TextSecondary);
        awlui::MoveTo(here);
        awlui::Reserve(ImVec2(width, tall + 2 * pad));
        awlui::LineH(ImVec2(here.x, here.y + tall + 2 * pad - 1.0f), width);
    };
    std::unordered_set<std::string> bring;
    for (const fight_plan::SheetAbility& ability : sheet.abilities()) {
        std::vector<std::pair<std::string, size_t>> kinds;
        for (const fight_plan::SheetTurn& turn : ability.turns) {
            std::vector<std::pair<std::string, size_t>> here;
            for (const size_t job : turn.jobs) {
                const Does does = sheet.jobs()[job].job->does;
                std::string title = fight_plan::isOnce(does) ? std::string(kindLabel(does)) : sheet.kindTitle(job);
                if (!sheet.jobs()[job].placed) title += std::string(" (") + L("planner.no_spot") + ")";
                const auto it = std::ranges::find(here, title, &std::pair<std::string, size_t>::first);
                if (it == here.end()) here.emplace_back(title, 1);
                else ++it->second;
            }
            for (const auto& [title, count] : here) {
                const auto it = std::ranges::find(kinds, title, &std::pair<std::string, size_t>::first);
                if (it == kinds.end()) kinds.emplace_back(title, count);
                else it->second = (std::max)(it->second, count);
            }
        }
        std::string brings;
        for (const auto& [title, count] : kinds) {
            brings += (brings.empty() ? "" : ", ") + title;
            if (count > 1) brings += " 1-" + std::to_string(count);
        }
        size_t times = 0;
        for (const fight_plan::SheetCast& cast : sheet.casts()) times += cast.cast->spell == ability.spell;
        pair(ability.name, std::to_string(times) + "\xC3\x97", brings);
        bring.insert(ability.name);
    }
    std::vector<std::string> others;
    for (const fight_plan::SheetCast& cast : sheet.casts()) {
        if (!bring.contains(cast.name) && !std::ranges::contains(others, cast.name)) others.push_back(cast.name);
    }
    if (!others.empty()) {
        std::string all;
        for (const std::string& name : others) all += (all.empty() ? "" : ", ") + name;
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Secondary, LF("planner.only_casts_fmt", all.c_str()).c_str(), width, awlui::LineHeight(TextRole::Secondary) + 4.0f * s, T::TextMuted);
    }
    if (!sketch_->places) {
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Secondary, L("planner.no_places"), width, awlui::LineHeight(TextRole::Secondary) + 4.0f * s, T::Warn);
    }
    untilMs_ = std::clamp(untilMs_, (std::min)(whole, fromMs_ + 1000), whole);
    return fromMs_ != from || untilMs_ != until;
}

}  // namespace planner

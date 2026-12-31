#include "Planner/PlannerScreen.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Names.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/BrowserHelper.h"
#include "Core/FileDialog.h"
#include "Core/Tools/ToolsFolder.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanFile.h"
#include "Core/SpellNameDatabase.h"
#include "Core/Utils/ExecutablePath.h"
#include "Core/Utils/FileNameUtils.h"
#include "Parser/SpecializationColors.h"
#include "Planner/PlanMarks.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <ctime>
#include <set>

using awlui::TextRole;
using fight_plan::Role;
using fight_plan::Spot;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr double kLookAgain = 2.0;       // seconds
constexpr float kFacts = 560.0f;
constexpr float kFactsAlone = 560.0f;    // under this there is no picture beside them
constexpr float kPlans = 440.0f;
constexpr float kPlanRow = 63.0f;
constexpr float kForm = 620.0f, kFormAlone = 760.0f;
constexpr uint16_t kDifficulties[] = {14, 15, 16};
constexpr int kMostPlayers = 40;
constexpr const char* kDot = " \xC2\xB7 ";

std::string dayOf(std::filesystem::file_time_type written) {
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(written);
    const std::time_t then = std::chrono::system_clock::to_time_t(std::chrono::floor<std::chrono::seconds>(system));
    const std::time_t now = std::time(nullptr), yesterday = now - 24 * 3600;
    std::tm when{}, today{}, before{};
    localtime_s(&when, &then);
    localtime_s(&today, &now);
    localtime_s(&before, &yesterday);
    const auto same = [&](const std::tm& day) { return when.tm_year == day.tm_year && when.tm_yday == day.tm_yday; };
    if (same(today)) return L("common.today");
    if (same(before)) return L("home.yesterday");
    char text[64];
    const char* format = L("home.date_short");
    // A key without a text comes back as itself
    if (std::string_view(format) == "home.date_short") format = "%m/%d";
    return std::strftime(text, sizeof(text), format, &when) > 0 ? text : std::string();
}

ImVec4 colourOf(uint32_t difficulty) {
    switch (difficulty) {
        case 17: return T::difficultyColour(0);
        case 14: return T::difficultyColour(1);
        case 15: return T::difficultyColour(2);
        case 16: return T::difficultyColour(3);
        default: return T::TextSecondary;
    }
}

const char* nameOf(uint32_t difficulty) { return L(awlui::names::difficultyKey(static_cast<int>(difficulty), awlui::names::DifficultyIds::Game)); }

std::string lengthOf(const fight_plan::FightPlan& plan) { return awlui::format::formatDuration(static_cast<int32_t>(std::lround(plan.seconds * 1000))); }

}  // namespace

PlannerScreen::PlannerScreen(std::filesystem::path folder, fight_plan::NameBook& names)
    : names_(names), shelf_(std::move(folder), &names), examples_(awow::getExecutableDirectoryPath() / "data" / "example_plans") {
    examples_.look();
}

std::string PlannerScreen::shownAs(const std::string& text) const { return namesShown() == NamesShown::Real ? text : names_.clean(text); }

std::vector<RaidMenu::Raid> PlannerScreen::raids(const std::filesystem::path& except) {
    shelf_.look();       // a plan that was opened from its file came here past the page
    constexpr size_t kMost = 10;
    std::vector<RaidMenu::Raid> all;
    std::set<std::set<std::string>> seen;
    for (const Entry& entry : shelf_.entries()) {
        std::error_code error;
        if (!entry.plan || isNameless(*entry.plan) || std::filesystem::equivalent(entry.file, except, error)) continue;
        std::set<std::string> names;
        for (const fight_plan::Player& one : entry.plan->players) names.insert(one.name);
        if (seen.insert(std::move(names)).second) all.push_back({titleOf(*entry.plan), dayOf(entry.written) + kDot + LF("planner.players_fmt", static_cast<int>(entry.plan->players.size())), entry.plan->players});
        if (all.size() == kMost) break;
    }
    return all;
}

void PlannerScreen::refresh() {
    shelf_.look();
    looked_ = awlui::Now();
    for (const Entry& entry : examples_.entries()) {
        if (entry.plan) addLetters(entry.plan->name);
    }
    for (const Entry& entry : shelf_.entries()) {
        addLetters(awow::files::utf8FromPath(entry.file));
        if (!entry.plan) continue;
        addLetters(entry.plan->name);
        addLetters(entry.plan->encounterName);
    }
}

void PlannerScreen::addLetters(std::string text) {
    if (seenNames_.insert(text).second) newNames_.push_back(std::move(text));
}

std::filesystem::path PlannerScreen::bring(const std::filesystem::path& file) {
    std::error_code error;
    return shelf_.bring(file, {awow::files::pathFromUtf8(awow::downloadsFolder()), std::filesystem::temp_directory_path(error), examples_.folder()});
}

void PlannerScreen::remember(const std::filesystem::path& file) {
    shelf_.remember(file);
    std::error_code error;
    const std::filesystem::path full = std::filesystem::absolute(file, error);
    shown_ = (error ? file : full).lexically_normal();
    looked_ = -1e9;      // it may be another plan by the time the page is back
}

void PlannerScreen::explain(const std::filesystem::path& file) {
    refresh();
    const auto it = std::ranges::find_if(shelf_.entries(), [&](const Entry& e) {
        std::error_code error;
        return std::filesystem::equivalent(e.file, file, error);
    });
    if (it != shelf_.entries().end()) unfolded_ = it->file;
}

const PlannerScreen::Entry* PlannerScreen::shown() {
    const auto& examples = examples_.entries();
    if (const auto one = std::ranges::find(examples, shown_, &Entry::file); one != examples.end() && one->plan) return &*one;
    const auto& entries = shelf_.entries();
    auto it = std::ranges::find(entries, shown_, &Entry::file);
    if (it == entries.end() || !it->plan) it = std::ranges::find_if(entries, [](const Entry& e) { return e.plan.has_value(); });
    if (it == entries.end()) return nullptr;
    shown_ = it->file;
    return &*it;
}

PlannerScreen::Outcome PlannerScreen::render() {
    const float s = awlui::Scale();
    if (awlui::Now() - looked_ > kLookAgain) refresh();
    open_ = false;
    for (std::string& name : pulls_.takeNewNames()) addLetters(std::move(name));

    if (!form_) checks_.clear();
    if (!checks_.empty() && pulls_.has()) {
        if (pulls_.sketch()->encounter == checksFor_) {
            checked_ = pulls_.takeSketch();
            picked_ = std::exchange(checks_, {});
            form_.reset();
            open_ = true;
        } else {
            pulls_.forget();
            pulls_.fail(L("planner.other_boss"));
        }
    }
    const awlui::Crumb crumbs[] = {{L("common.home")}, {L("planner.title")}};
    awlui::TaskFrame frame = awlui::BeginTaskFrame("##Planner", L("landing.title"), crumbs, 2, 1, L("common.back"), nullptr, 0);
    awlui::WordTag(ImVec2(frame.trailEnd.x + 10.0f * s, frame.trailEnd.y), L("common.alpha"));
    bool leave = frame.crumbClicked == 0;
    if (awlui::KeysFree() && awlui::KeyPressed(ImGuiKey_Escape)) {
        if (form_) form_.reset();
        else leave = true;
    }

    if (form_ && form_->fromLog) {
        const float strip = pulls_.stripHeight();
        pulls_.drawStrip(frame.min, ImVec2(frame.max.x, frame.min.y + strip), frame.margin);
        frame.min.y += strip;
    }
    const float wide = frame.max.x - frame.min.x;
    const float plans = frame.max.x - (std::min)(kPlans * s, wide * 0.36f);
    const Entry* entry = shown();
    if (form_) {
        const float left = frame.min.x + frame.margin, all = plans - 24.0f * s - left;
        const bool list = form_->fromLog && !pulls_.has();        // of pulls, with nothing to show beside it yet
        const float form = all < kFormAlone * s || list ? all : (std::min)(kForm * s, all * 0.55f);
        drawForm(ImVec2(left, frame.min.y + 36.0f * s), ImVec2(left + form, frame.max.y));
        // It may have been left just now
        if (form_ && form < all && form_->draft.plan) drawPreview(form_->draft, ImVec2(left + form + 28.0f * s, frame.min.y + 36.0f * s), ImVec2(plans - 12.0f * s, frame.max.y - 28.0f * s));
    } else if (entry) {
        const float left = frame.min.x + frame.margin, all = plans - 24.0f * s - left;
        // A small window with big text has room for the facts alone
        const float facts = all < kFactsAlone * s ? all : (std::min)(kFacts * s, (plans - frame.min.x) * 0.45f);
        drawFacts(*entry, ImVec2(left, frame.min.y + 36.0f * s), ImVec2(left + facts, frame.max.y - 28.0f * s));
        drawPreview(*entry, ImVec2(left + facts + 28.0f * s, frame.min.y + 36.0f * s), ImVec2(plans - 12.0f * s, frame.max.y - 28.0f * s));
    } else {
        if (awlui::EmptyNote("##noplans", L("planner.none_title"), L("planner.none_hint"), L("planner.new_plan"), frame.min, ImVec2(plans, frame.max.y))) openForm();
    }
    awlui::LineV(ImVec2(plans, frame.min.y), frame.max.y - frame.min.y, T::BorderStrong);
    // The list last: what it does to the shelf is for the next picture
    drawList(ImVec2(plans + 24.0f * s, frame.min.y + 32.0f * s), ImVec2(frame.max.x - 18.0f * s, frame.max.y));
    awlui::EndTaskFrame();
    return open_ ? Outcome::Open : leave ? Outcome::Leave : pulls_.wishes() ? Outcome::Read : Outcome::Stay;
}

void PlannerScreen::pick(const Entry& entry) {
    picked_ = isExample(entry) ? bring(entry.file) : entry.file;
    open_ = true;
}

void PlannerScreen::openFile() {
    const std::string file = FileDialog::openPlanFile(L("planner.open_file"), awow::downloadsFolder());
    if (file.empty()) return;
    picked_ = bring(awow::files::pathFromUtf8(file));
    open_ = true;
}

// ---- A new plan -----------------------------------------------------------------------------------------------------

void PlannerScreen::askForPull(const std::filesystem::path& file, uint32_t encounter, std::string boss) {
    form_.reset();
    form_.emplace();
    form_->fromLog = true;
    checks_ = file;
    checksFor_ = encounter;
    pulls_.forget();
    pulls_.fail({});
    pulls_.open(encounter, std::move(boss));
}

void PlannerScreen::openForm() {
    if (form_) return;
    form_.emplace();
    // The first boss whose casts are known, so that is what a new plan looks like
    for (form_->boss = 0; form_->boss < fight_plan::raidBosses().size(); ++form_->boss) {
        readTimeline();
        if (form_->timeline) break;
    }
    chooseBoss(form_->boss < fight_plan::raidBosses().size() ? form_->boss : 0);
}

void PlannerScreen::chooseBoss(size_t boss) {
    form_->boss = boss;
    form_->stage = 0;
    form_->stages.clear();
    const uint32_t encounter = fight_plan::raidBosses()[boss].encounter;
    for (BossBook::Stage& stage : BossBook::read(awow::getExecutableDirectoryPath() / "data", encounter, kDifficulties[form_->difficulty]).stages) {
        // A heading such as an enemy's name is no part of the fight
        if (stage.phase > 0) form_->stages.push_back({std::move(stage.name), stage.phase, {}});
    }
    readTimeline();
    redraft();
}

void PlannerScreen::readTimeline() {
    form_->timeline.reset();
    const std::filesystem::path folder = awow::getExecutableDirectoryPath() / "data" / "boss_timelines";
    const std::string boss = std::to_string(fight_plan::raidBosses()[form_->boss].encounter);
    // The closest difficulty when this one was never seen, the harder one first
    std::array order = std::to_array(kDifficulties);
    const int wanted = kDifficulties[form_->difficulty];
    std::ranges::sort(order, {}, [&](int one) { return 2 * std::abs(one - wanted) + (one < wanted ? 1 : 0); });
    for (const uint16_t difficulty : order) {
        const auto text = fight_plan::readPlanFile(folder / (boss + "-" + std::to_string(difficulty) + ".awplan"));
        if (!text) continue;
        auto plan = fight_plan::readPlan(*text);
        if (!plan) continue;
        std::unordered_set<uint32_t> spells;
        for (const fight_plan::Cast& cast : plan->casts) spells.insert(cast.spell);
        SpellNameDatabase::instance().loadSpellIds(spells);
        form_->timeline = std::move(*plan);
        return;
    }
}

void PlannerScreen::redraft() {
    form_->draft.written += std::chrono::seconds(1);     // so the picture is made again
    if (form_->fromLog) {
        form_->draft.plan = pulls_.has() ? std::optional(pulls_.plan()) : std::nullopt;
        return;
    }
    fight_plan::NewPlan wanted;
    wanted.boss = fight_plan::raidBosses()[form_->boss];
    wanted.bossName = wanted.boss.name;
    if (form_->stage < form_->stages.size()) {
        wanted.stage = form_->stages[form_->stage].name;
        wanted.phase = form_->stages[form_->stage].phase;
    }
    wanted.difficulty = kDifficulties[form_->difficulty];
    wanted.tanks = form_->raid[0];
    wanted.healers = form_->raid[1];
    wanted.melee = form_->raid[2];
    wanted.ranged = form_->raid[3];
    wanted.nameOf = [](Role, uint16_t spec, int) { return std::string(parser::getClassName(spec)); };
    form_->draft.plan = fight_plan::startEmpty(wanted);
    if (!form_->timeline || !form_->filled) return;
    fight_plan::addTimeline(*form_->draft.plan, *form_->timeline, [](uint32_t spell) {
        const SpellNameDatabase& names = SpellNameDatabase::instance();
        return names.hasSpellName(spell) ? std::string(names.getSpellName(spell)) : std::string();
    });
    if (form_->stage == 0) form_->draft.plan->name = wanted.bossName;     // it goes on to the end from there
}

void PlannerScreen::drawForm(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const bool list = form_->fromLog && !pulls_.has();     // it scrolls by itself
    awlui::MoveTo(min);
    awlui::BeginArea("##newplan", ImVec2(max.x - min.x, max.y - min.y), ImVec2(0.0f, 0.0f), !list);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const bool checking = !checks_.empty();
    awlui::Paragraph(TextRole::Heading, L(checking ? "planner.check_title" : "planner.new_plan"), awlui::Available().x, awlui::LineHeight(TextRole::Heading) + 2.0f * s);
    awlui::Gap(14.0f * s);
    if (checking) {
        pulls_.drawChoice(awlui::Cursor(), max, L("planner.check_hint"));
        awlui::PopSpacing();
        awlui::EndArea();
        return;
    }
    const char* const ways[] = {L("planner.start_empty"), L("planner.from_log")};
    int way = form_->fromLog;
    if (awlui::SegmentedChoice("##way", ways, 2, &way)) {
        form_->fromLog = way == 1;
        form_->problem.clear();
        if (form_->fromLog && !pulls_.has()) pulls_.open();
        redraft();
    }
    awlui::Gap(18.0f * s);
    const float width = (std::min)(kForm * s, awlui::Available().x);
    if (form_->fromLog && !pulls_.has()) pulls_.drawChoice(awlui::Cursor(), max, L("planner.pull_hint"));
    else if (form_->fromLog && form_->draft.plan) drawPullForm(width);
    else drawEmptyForm(width);
    if (!list) awlui::Gap(16.0f * s);
    awlui::PopSpacing();
    awlui::EndArea();
}

bool PlannerScreen::drawStart(const char* label, bool possible, float width) {
    const float s = awlui::Scale();
    awlui::BeginDisabled(!possible);
    if (awlui::Button(label, awlui::ButtonVariant::Primary, awlui::ButtonSize::Lg)) start();
    awlui::EndDisabled();
    awlui::Gap(12.0f * s);
    if (awlui::Button(L("common.cancel"), awlui::ButtonVariant::Ghost)) form_.reset();
    if (form_ && !form_->problem.empty()) {
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Body, form_->problem.c_str(), width, awlui::LineHeight(TextRole::Body) + 4.0f * s, T::Danger);
    }
    return form_.has_value();
}

void PlannerScreen::drawPullForm(float width) {
    const float s = awlui::Scale();
    const fight_plan::FightPlan& plan = *form_->draft.plan;
    const std::string facts = nameOf(plan.difficulty) + std::string(kDot) + lengthOf(plan) + kDot + LF("planner.players_fmt", static_cast<int>(plan.players.size()));
    awlui::Paragraph(TextRole::Subheading, plan.encounterName.c_str(), width, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Paragraph(TextRole::Secondary, facts.c_str(), width, awlui::LineHeight(TextRole::Secondary) + 4.0f * s, T::TextSecondary);
    awlui::Gap(4.0f * s);
    if (awlui::Button(L("planner.another_pull"), awlui::ButtonVariant::Ghost)) {
        pulls_.forget();
        pulls_.open();
        redraft();
        return;
    }
    awlui::Gap(14.0f * s);
    const bool changed = pulls_.drawPull(*previewOf(form_->draft).sheet, width);
    awlui::Gap(16.0f * s);
    awlui::Paragraph(TextRole::Secondary, L("planner.from_log_hint"), width, awlui::LineHeight(TextRole::Secondary) + 4.0f * s, T::TextMuted);
    awlui::Gap(18.0f * s);
    if (changed) redraft();
    drawStart(L("planner.build_plan"), true, width);
}

void PlannerScreen::drawEmptyForm(float width) {
    const float s = awlui::Scale(), label = 128.0f * s, room = width - label;
    // A row with a control in it
    const auto row = [&](const char* what, float height, auto&& control) {
        const ImVec2 at = awlui::Cursor();
        awlui::TextAt(ImVec2(at.x, at.y + 14.0f * s), TextRole::Body, what, label - 12.0f * s, T::TextSecondary);
        awlui::MoveTo(ImVec2(at.x + label, at.y + 8.0f * s));
        control();
        awlui::MoveTo(at);
        awlui::Reserve(ImVec2(width, height));
        awlui::LineH(ImVec2(at.x, at.y + height - 1.0f), width);
    };
    // Some words of which one is chosen, over as many lines as they need
    const auto choice = [&](const char* what, const std::vector<const char*>& names, size_t now) {
        const float line = (T::ControlHeight + 4.0f) * s;
        std::vector<ImVec2> places;
        float x = 0, y = 0;
        for (const char* name : names) {
            const float wide = (std::min)(room, awlui::ButtonWidth(name));
            if (x > 0 && x + wide > room) x = 0, y += line;
            places.push_back(ImVec2(x, y));
            x += wide + 2.0f * s;
        }
        std::optional<size_t> clicked;
        row(what, y + line + 14.0f * s, [&] {
            const ImVec2 at = awlui::Cursor();
            awlui::PushId(what);
            for (size_t i = 0; i < names.size(); ++i) {
                awlui::PushId(static_cast<int>(i));
                awlui::MoveTo(ImVec2(at.x + places[i].x, at.y + places[i].y));
                if (awlui::Button(names[i], i == now ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost)) clicked = i;
                awlui::PopId();
            }
            awlui::PopId();
        });
        return clicked && *clicked != now ? clicked : std::nullopt;
    };
    std::vector<const char*> names;
    for (const fight_plan::RaidBoss& boss : fight_plan::raidBosses()) names.push_back(boss.name);
    if (const auto boss = choice(L("ctx.boss"), names, form_->boss)) chooseBoss(*boss);
    if (form_->stages.size() > 1) {
        names.clear();
        for (const BossBook::Stage& stage : form_->stages) names.push_back(stage.name.c_str());
        if (form_->timeline && form_->filled) names.front() = L("planner.whole_fight");
        if (const auto stage = choice(L("planner.begins_in"), names, form_->stage)) {
            form_->stage = *stage;
            redraft();
        }
    }
    if (const auto difficulty = choice(L("planner.difficulty"), {nameOf(14), nameOf(15), nameOf(16)}, static_cast<size_t>(form_->difficulty))) {
        form_->difficulty = static_cast<int>(*difficulty);
        readTimeline();
        redraft();
    }
    if (form_->timeline) {
        const auto filled = choice(L("planner.its_casts"), {L("planner.casts_filled"), L("planner.casts_none")}, form_->filled ? 0 : 1);
        if (filled) {
            form_->filled = *filled == 0;
            redraft();
        }
    }
    const char* const roles[] = {L("common.tanks"), L("common.healers"), L("common.melee"), L("common.ranged")};
    int all = 0;
    for (int i = 0; i < 4; ++i) {
        row(roles[i], 46.0f * s, [&] {
            awlui::NumberSpec spec;
            spec.hi = 30;
            awlui::PushId(i);
            if (awlui::NumberField("##count", &form_->raid[i], spec, 96.0f * s)) redraft();
            awlui::PopId();
        });
        all += form_->raid[i];
    }
    awlui::Gap(14.0f * s);
    // What the plan will have in it, and where that is from
    std::string says = form_->timeline ? std::string() : L("planner.no_timeline") + std::string(" ");
    if (form_->timeline && form_->filled) {
        const fight_plan::FightPlan& plan = *form_->draft.plan;
        says = LF("planner.timeline_fmt", static_cast<int>(plan.casts.size()), lengthOf(plan).c_str(), nameOf(form_->timeline->difficulty));
        if (form_->timeline->difficulty != plan.difficulty) says += " " + LF("planner.timeline_other_fmt", nameOf(plan.difficulty));
        says += " " + std::string(L("planner.timeline_drag")) + " ";
    }
    says += L("planner.new_hint");
    awlui::Paragraph(TextRole::Secondary, says.c_str(), width, awlui::LineHeight(TextRole::Secondary) + 4.0f * s, T::TextMuted);
    awlui::Gap(18.0f * s);
    drawStart(LF("planner.start_fmt", all).c_str(), all > 0 && all <= kMostPlayers, width);
}

void PlannerScreen::start() {
    fight_plan::FightPlan plan = *form_->draft.plan;
    // The second one for a boss can be told from the first
    const std::string name = plan.name;
    const auto taken = [&] { return std::ranges::any_of(shelf_.entries(), [&](const Entry& e) { return e.plan && e.plan->name == plan.name; }); };
    for (int again = 2; taken(); ++again) plan.name = name + " " + std::to_string(again);
    std::error_code error;
    std::filesystem::create_directories(shelf_.folder(), error);
    const auto text = names_.textOf(plan);
    // The file's name can be read by everybody too
    const std::filesystem::path file = fight_plan::planFileFor(shelf_.folder(), names_.clean(plan.name));
    if (const auto made = text ? fight_plan::writePlanFile(file, *text, {}) : std::unexpected(text.error()); !made) {
        form_->problem = made.error();
        return;
    }
    picked_ = file;
    open_ = true;
    // An empty one goes again when nothing is done with it
    fresh_ = !form_->fromLog;
    pulls_.forget();
    form_.reset();
}

void PlannerScreen::drawList(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale(), width = max.x - min.x;
    awlui::MoveTo(min);
    awlui::BeginArea("##plans", ImVec2(width, max.y - min.y), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = awlui::Available().x;
    if (awlui::Button(L("planner.new_plan"), awlui::ButtonVariant::Primary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Plus)) openForm();
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("planner.open_file"), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Folder)) openFile();
    awlui::Gap(8.0f * s);
    awlui::Paragraph(TextRole::Secondary, L("planner.drop_hint"), room, awlui::LineHeight(TextRole::Secondary) + 3.0f * s, T::TextMuted);
    awlui::Gap(18.0f * s);
    awlui::SectionCaption(L("planner.your_plans"), nullptr, T::TextMuted, room);
    awlui::Gap(4.0f * s);
    bool again = false;
    for (size_t i = 0; i < shelf_.entries().size(); ++i) {
        const Entry& entry = shelf_.entries()[i];
        awlui::PushId(static_cast<int>(i));
        drawRow(entry, room);
        if (!entry.plan && unfolded_ == entry.file) {
            drawBroken(entry, room);
            again = again || picked_ == entry.file;
        }
        awlui::PopId();
    }
    if (!examples_.entries().empty()) {
        awlui::Gap(24.0f * s);
        awlui::SectionCaption(L("planner.examples"), nullptr, T::TextMuted, room);
        awlui::Gap(4.0f * s);
        awlui::PushId("examples");
        for (const Entry& entry : examples_.entries()) {
            if (entry.plan) drawRow(entry, room);
        }
        awlui::PopId();
    }
    awlui::Gap(16.0f * s);
    awlui::PopSpacing();
    awlui::EndArea();
    if (again) {
        picked_.clear();
        refresh();
    }
}

void PlannerScreen::drawRow(const Entry& entry, float width) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    const ImVec2 max(at.x + width, at.y + kPlanRow * s);
    if (awlui::HitArea("##plan", ImVec2(width, kPlanRow * s))) {
        if (entry.plan) {
            pick(entry);
        } else {
            unfolded_ = unfolded_ == entry.file ? std::filesystem::path() : entry.file;
        }
    }
    if (awlui::LastItemHovered()) {
        awlui::FillRect(at, max, T::Surface1);
        awlui::SetMouseShape(awlui::MouseShape::Hand);
        if (entry.plan && !form_) shown_ = entry.file;
    }
    const float x = at.x + 6.0f * s, room = width - 12.0f * s;
    const std::string name = entry.plan ? titleOf(*entry.plan) : awow::files::utf8FromPath(entry.file.filename());
    awlui::TextAt(ImVec2(x, at.y + 11.0f * s), TextRole::Subheading, name.c_str(), room);
    const char* first = entry.plan ? nameOf(entry.plan->difficulty) : L("planner.cant_open");
    const float y = at.y + 34.0f * s;
    awlui::TextAt(ImVec2(x, y), TextRole::Secondary, first, room, entry.plan ? colourOf(entry.plan->difficulty) : T::Danger);
    std::string rest = (entry.plan ? kDot + lengthOf(*entry.plan) : std::string()) + (isExample(entry) ? std::string() : kDot + dayOf(entry.written));
    // Of several with one name, which file it is
    if (entry.plan && std::ranges::count_if(shelf_.entries(), [&](const Entry& one) { return one.plan && titleOf(*one.plan) == name && one.plan->difficulty == entry.plan->difficulty; }) > 1) {
        rest += kDot + awow::files::utf8FromPath(entry.file.stem());
    }
    awlui::TextAt(ImVec2(x + awlui::TextWidth(TextRole::Secondary, first), y), TextRole::Secondary, rest.c_str(), 0.0f, T::TextMuted);
    awlui::LineH(ImVec2(at.x, max.y - 1.0f), width);
}

void PlannerScreen::drawBroken(const Entry& entry, float width) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    const float room = width - 30.0f * s, line = awlui::LineHeight(TextRole::Secondary) + 3.0f * s, code = awlui::LineHeight(TextRole::NumberSmall) + 5.0f * s;
    const float hint = awlui::WrappedHeight(TextRole::Secondary, L("planner.broken_hint"), room, line);
    const float reason = awlui::WrappedHeight(TextRole::NumberSmall, entry.problem.c_str(), room, code);
    const float height = 12.0f * s + hint + 6.0f * s + reason + 10.0f * s + T::ControlHeight * s + 12.0f * s;
    awlui::FillRect(at, ImVec2(at.x + width, at.y + height), T::Surface1, 5.0f * s);
    awlui::FillRect(at, ImVec2(at.x + 2.0f * s, at.y + height), T::Danger);
    const float x = at.x + 16.0f * s;
    awlui::MoveTo(ImVec2(x, at.y + 12.0f * s));
    awlui::Paragraph(TextRole::Secondary, L("planner.broken_hint"), room, line);
    awlui::MoveTo(ImVec2(x, at.y + 18.0f * s + hint));
    awlui::Paragraph(TextRole::NumberSmall, entry.problem.c_str(), room, code, T::TextPrimary);
    awlui::MoveTo(ImVec2(x, at.y + 28.0f * s + hint + reason));
    if (awlui::Button(L("common.try_again"))) picked_ = entry.file;
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("common.show_in_folder"), awlui::ButtonVariant::Ghost)) BrowserHelper::showInFolder(awow::files::utf8FromPath(entry.file));
    awlui::MoveTo(at);
    awlui::Reserve(ImVec2(width, height + 10.0f * s));
}

void PlannerScreen::drawFacts(const Entry& entry, ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    float width = max.x - min.x;
    const fight_plan::FightPlan& plan = *entry.plan;
    const float label = 128.0f * s, tall = 48.0f * s, under = 22.0f * s;
    // A long name is set smaller
    TextRole role = TextRole::Display;
    const auto line = [&] { return awlui::LineHeight(role) + 2.0f * s; };
    if (awlui::WrappedHeight(role, titleOf(plan).c_str(), width, line()) > line() * 2.5f) role = TextRole::Heading;
    // The facts scroll when they don't fit; the buttons under them are always there
    const float needed = awlui::WrappedHeight(role, titleOf(plan).c_str(), width, line()) + under + tall * (plan.stages.size() > 1 ? 5.0f : 4.0f) + 2.0f * s;
    const float buttons = (std::min)(min.y + needed + 26.0f * s, max.y - 94.0f * s);
    awlui::MoveTo(min);
    awlui::BeginArea("##facts", ImVec2(width, buttons - 12.0f * s - min.y), ImVec2(0.0f, 0.0f), min.y + needed > buttons - 12.0f * s);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    width = awlui::Available().x;     // less when there is a scroll bar
    awlui::Paragraph(role, titleOf(plan).c_str(), width, line());
    awlui::Gap(under);
    awlui::LineH(awlui::Cursor(), width);
    const auto fact = [&](const char* what, const std::string& value, ImVec4 colour) {
        const ImVec2 at = awlui::FormRow(what, label, width, tall);
        awlui::TextAt(ImVec2(at.x, at.y - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, value.c_str(), width - label, colour);
    };
    fact(L("ctx.boss"), plan.encounterName, T::TextPrimary);
    fact(L("planner.difficulty"), nameOf(plan.difficulty), colourOf(plan.difficulty));
    fact(L("common.length"), lengthOf(plan), T::TextPrimary);
    std::array<int, 4> raid{};
    for (const fight_plan::Player& player : plan.players) ++raid[static_cast<size_t>(fight_plan::roleOf(player.spec))];
    const ImVec2 at = awlui::FormRow(L("common.raid"), label, width, tall);
    const awlui::IconFn signs[] = {awlui::icons::RoleTank, awlui::icons::RoleHealer, awlui::icons::RoleMelee, awlui::icons::RoleRanged};
    const char* roles[] = {L("common.tanks"), L("common.healers"), L("common.melee"), L("common.ranged")};
    float x = at.x;
    for (size_t i = 0; i < raid.size(); ++i) {
        const std::string count = std::to_string(raid[i]);
        const float size = 16.0f * s, next = x + size + 7.0f * s + awlui::TextWidth(TextRole::Number, count.c_str());
        signs[i](awlui::DrawList(), ImVec2(x, at.y - size * 0.5f), size, awlui::ToU32(T::TextSecondary));
        awlui::TextAt(ImVec2(x + size + 7.0f * s, at.y - awlui::LineHeight(TextRole::Number) * 0.5f), TextRole::Number, count.c_str());
        if (awlui::MouseIn(ImVec2(x - 4.0f * s, at.y - 14.0f * s), ImVec2(next + 4.0f * s, at.y + 14.0f * s))) awlui::ShowTooltip(roles[i]);
        x = next + 24.0f * s;
    }
    if (plan.stages.size() > 1) {
        std::string stages;
        for (const fight_plan::FightStage& stage : plan.stages) stages += (stages.empty() ? "" : ", ") + shownAs(stage.name);
        fact(L("planner.stages"), stages, T::TextPrimary);
    }
    awlui::PopSpacing();
    awlui::EndArea();
    awlui::MoveTo(ImVec2(min.x, buttons));
    awlui::BeginArea("##factsdo", ImVec2(max.x - min.x, max.y - buttons));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    if (awlui::Button(L("planner.open"), awlui::ButtonVariant::Primary, awlui::ButtonSize::Lg)) pick(entry);
    awlui::Gap(18.0f * s);
    if (awlui::Button(L("common.share"), awlui::ButtonVariant::Ghost)) share_.open();
    share_.draw(plan, names_, icons_, awlui::LastItemMin(), awlui::LastItemMax());
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("common.show_in_folder"), awlui::ButtonVariant::Ghost)) BrowserHelper::showInFolder(awow::files::utf8FromPath(entry.file));
    awlui::PopSpacing();
    awlui::EndArea();
}

const PlannerScreen::Preview& PlannerScreen::previewOf(const Entry& entry) {
    if (!preview_ || preview_->file != entry.file || preview_->written != entry.written) {
        preview_ = std::make_unique<Preview>();
        preview_->file = entry.file;
        preview_->written = entry.written;
        preview_->plan = *entry.plan;
        preview_->fight = fight_plan::playPlan(preview_->plan);
        preview_->sheet = std::make_unique<fight_plan::PlanSheet>(preview_->plan, preview_->fight);
        if (floors_) preview_->floor = floors_(preview_->plan.encounter);
    }
    return *preview_;
}

void PlannerScreen::drawPreview(const Entry& entry, ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale(), width = max.x - min.x, height = max.y - min.y;
    if (width < 120.0f * s || height < 120.0f * s) return;
    previewOf(entry);
    const fight_plan::FightPlan& plan = preview_->plan;
    const fight_plan::PlanSheet& sheet = *preview_->sheet;
    const auto [low, high] = sheet.ground(0);
    const float perYard = (std::min)(width / static_cast<float>((std::max)(30.0, high.east - low.east) + 2 * kAround),
                                     height / static_cast<float>((std::max)(30.0, high.north - low.north) + 2 * kAround));
    const Spot middle{(low.east + high.east) / 2, (low.north + high.north) / 2};
    const ImVec2 centre((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const auto at = [&](Spot spot) {
        return ImVec2(centre.x + static_cast<float>(spot.east - middle.east) * perYard, centre.y - static_cast<float>(spot.north - middle.north) * perYard);
    };

    ImDrawList* draw = awlui::DrawList();
    const float round = T::RadiusCard * s;
    awlui::FillRect(min, max, T::Surface1, round);
    if (const auto& floor = preview_->floor) {
        // World x is north and y west. The pictures have south at the top, see PlaneGeometry::generateEncounterPlane.
        const ImVec2 a = at({plan.middleY - floor->maxY, floor->maxX - plan.middleX}), b = at({plan.middleY - floor->minY, floor->minX - plan.middleX});
        draw->PushClipRect(min, max, true);
        draw->AddImage(floor->texture, a, b, ImVec2(1, 1), ImVec2(0, 0), IM_COL32(190, 190, 190, 255));
        draw->PopClipRect();
    }
    draw->PushClipRect(min, max, true);
    for (const fight_plan::Enemy& enemy : plan.enemies) {
        if (!sheet.isThere(enemy.id, 0)) continue;
        const ImVec2 p = at(sheet.whereIs(enemy.id, 0));
        const float r = (std::max)((enemy.boss ? 3.0f : 1.5f) * perYard, 8.0f * s);
        ImVec4 fill = T::Danger;
        fill.w = 0.25f;
        draw->AddCircleFilled(p, r, awlui::ToU32(fill));
        draw->AddCircle(p, r, awlui::ToU32(T::Danger), 0, 2.0f * s);
    }
    for (const fight_plan::Player& player : plan.players) {
        if (sheet.isThere(player.id, 0)) drawPlayer(draw, at(sheet.whereIs(player.id, 0)), std::clamp(kPlayerYards * perYard, 9.0f * s, 13.0f * s), player.spec);
    }
    for (const fight_plan::Enemy& enemy : plan.enemies) {
        if (enemy.boss && sheet.isThere(enemy.id, 0)) {
            const ImVec2 p = at(sheet.whereIs(enemy.id, 0));
            drawMapText(draw, ImVec2(p.x, p.y + (std::max)(3.0f * perYard, 8.0f * s) + 12.0f * s), enemy.name.c_str(), T::TextPrimary);
        }
    }
    draw->PopClipRect();
    awlui::StrokeRect(min, max, T::BorderSubtle, round);
}

}  // namespace planner

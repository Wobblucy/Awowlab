// The menus of an open plan's band: casts to add and groups. And what they ask for: a name, a stretch to repeat
#include "Planner/PlanView.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Core/Utils/ExecutablePath.h"
#include "Core/SpellNameDatabase.h"
#include "Planner/CastTip.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>
#include <utility>

using awlui::TextRole;
using fight_plan::FightPlan;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kBookWidth = 400.0f;
constexpr float kSpellRow = 34.0f;
constexpr float kPadding = 12.0f;
constexpr double kShortest = 1;          // seconds of a stretch to repeat

}  // namespace

void PlanView::readBook(const Inputs& in) {
    if (book_ && book_->encounter == plan_->encounter && book_->difficulty == plan_->difficulty) return;
    book_ = BossBook::read(awow::getExecutableDirectoryPath() / "data", plan_->encounter, plan_->difficulty);
    std::unordered_set<uint32_t> spells;
    for (const BossBook::Stage& stage : book_->stages) {
        for (const BossBook::Entry& entry : stage.entries) spells.insert(entry.ability.spell);
    }
    if (in.icons) in.icons->loadMappingsForIds(spells);
}

void PlanView::castTip(const Inputs& in, const fight_plan::SheetCast& cast) {
    readBook(in);
    constexpr size_t kNamed = 6;
    std::string about = clockOf(cast.begins) + " \xC2\xB7 " + castTimeText(cast.lands - cast.begins);
    if (!cast.people.empty()) {
        std::string who;
        for (size_t i = 0; i < (std::min)(cast.people.size(), kNamed); ++i) who += (i ? ", " : "") + plan_->players[cast.people[i]].name;
        if (cast.people.size() > kNamed) who += " +" + std::to_string(cast.people.size() - kNamed);
        about += "\n" + LF("planner.cast_on_fmt", who.c_str());
    }
    showCastTip(in.icons, cast.cast->spell, cast.title, about, book_->wordsFor(cast.cast->spell, cast.name));
}

// Where it lands, or all the way from its caster when it is drawn from there. Its art can stay longer than the plan has it.
const fight_plan::SheetCast* PlanView::castAt(Spot floor) const {
    constexpr double kLeast = 5, kLingers = 1;
    const fight_plan::SheetCast* best = nullptr;
    double nearest = 0;
    for (const fight_plan::SheetCast& cast : sheet_->casts()) {
        if (t_ < cast.begins - 0.01) continue;
        const BossBook::Words* words = book_ ? book_->wordsFor(cast.cast->spell, cast.name) : nullptr;
        if (t_ > (std::max)(cast.ends, words ? cast.lands + words->seconds : 0) + kLingers) continue;
        const double then = (std::min)(t_, cast.lands);
        std::vector<Spot> spots;
        for (const size_t player : cast.people) spots.push_back(sheet_->whereIs(plan_->players[player].id, then));
        for (const fight_plan::Place& target : cast.cast->targets) {
            const auto job = std::ranges::find(sheet_->jobs(), target.unit, [](const fight_plan::SheetJob& j) { return j.job->id; });
            if (job == sheet_->jobs().end()) spots.push_back(sheet_->where(target, then));
            else if (job->people.empty()) spots.push_back(sheet_->where(sheet_->placeOf(job - sheet_->jobs().begin(), then), then));
        }
        const Spot from = sheet_->whereIs(cast.cast->by, then);
        const double reach = (std::max)(cast.cast->radius, kLeast);
        for (const Spot& to : spots) {
            Spot close = to;
            const double east = to.east - from.east, north = to.north - from.north, length = east * east + north * north;
            if (cast.cast->fromCaster && length > 0) {
                const double part = std::clamp(((floor.east - from.east) * east + (floor.north - from.north) * north) / length, 0.0, 1.0);
                close = {from.east + east * part, from.north + north * part};
            }
            const double away = std::hypot(floor.east - close.east, floor.north - close.north);
            if (away > reach || (best && away >= nearest)) continue;
            best = &cast;
            nearest = away;
        }
    }
    return best;
}

// An icon on the floor is a cast's, or that of a debuff it brought
void PlanView::spellTip(const Inputs& in, uint32_t spell) {
    if (toldCast_ || markAt(awlui::MousePos())) return;       // whoever stands there says who they are
    readBook(in);
    const BossBook::Words* words = book_->wordsFor(spell, {});
    const fight_plan::SheetCast* latest = nullptr;
    for (const fight_plan::SheetCast& cast : sheet_->casts()) {
        if (cast.begins > t_ + 1e-3) continue;
        if (cast.cast->spell != spell && (!words || book_->wordsFor(cast.cast->spell, cast.name) != words)) continue;
        if (!latest || cast.begins >= latest->begins) latest = &cast;
    }
    if (latest) castTip(in, *latest);
    else showCastTip(in.icons, spell, words ? words->name : SpellNameDatabase::instance().getSpellName(spell), {}, words);
}

void PlanView::drawAddCast(const Inputs& in, bool asked, ImVec2 min, ImVec2 max) {
    if (asked || addCast_) {
        readBook(in);
        in.playback.pause();
        awlui::OpenMenu("##addcast");
    }
    addCast_ = false;
    if (!awlui::MenuOpen("##addcast") || !book_) {
        wearOn_.clear();
        return;
    }
    const float s = awlui::Scale(), width = kBookWidth * s, padding = kPadding * s;
    if (!awlui::BeginPanelPopup("##addcast", min, max, width, padding, awlui::DisplaySize().y * 0.62f, awlui::MenuAlign::Left)) return;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = awlui::Available().x;
    awlui::Paragraph(TextRole::Subheading, (wearOn_.empty() ? LF("planner.add_cast_at_fmt", clockOf(t_).c_str()) : LF("planner.effect_on_fmt", sheet_->titleOf(wearOn_).c_str(), clockOf(t_).c_str())).c_str(), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    if (book_->stages.empty()) {
        awlui::Gap(6.0f * s);
        awlui::Paragraph(TextRole::Body, L("planner.no_spells"), room, awlui::LineHeight(TextRole::Body) + 4.0f * s, T::TextSecondary);
    }
    // The stage it is comes first
    std::vector<size_t> order;
    for (size_t i = 0; i < book_->stages.size(); ++i) order.push_back(i);
    if (!plan_->stages.empty() && !order.empty()) {
        // A stage somebody named themselves belongs to the boss's last one before it
        size_t planned = sheet_->stageAt(t_);
        while (planned > 0 && !std::ranges::contains(book_->stages, plan_->stages[planned].name, &BossBook::Stage::name)) --planned;
        const size_t now = book_->stageCalled(plan_->stages[planned].name);
        std::ranges::stable_partition(order, [&](size_t i) { return i == now; });
    }
    const BossBook::Entry* clicked = nullptr;
    for (const size_t i : order) {
        const BossBook::Stage& stage = book_->stages[i];
        awlui::PushId(static_cast<int>(i));
        awlui::Gap(8.0f * s);
        if (!stage.name.empty()) awlui::SectionCaption(stage.name.c_str(), nullptr, T::TextMuted, room);
        std::string whose;
        for (const BossBook::Entry& entry : stage.entries) {
            // Those who aren't the boss have a heading of their own
            const std::string by = entry.ability.by && !entry.ability.by->theBoss ? entry.ability.by->name : std::string();
            if (by != whose) {
                whose = by;
                awlui::Gap(6.0f * s);
                awlui::SectionCaption(by.empty() ? plan_->encounterName.c_str() : by.c_str(), nullptr, T::TextMuted, room);
            }
            const ImVec2 at = awlui::Cursor();
            awlui::PushId(static_cast<int>(entry.ability.spell));
            if (awlui::HitArea("##spell", ImVec2(room, kSpellRow * s), entry.ability.name.c_str())) clicked = &entry;
            if (awlui::LastItemHovered()) {
                awlui::FillRect(at, ImVec2(at.x + room, at.y + kSpellRow * s), T::Surface3, 4.0f * s);
                awlui::SetMouseShape(awlui::MouseShape::Hand);
                std::string about = castTimeText(entry.ability.seconds);
                if (!entry.ability.brings.empty()) {
                    std::string who;
                    for (const fight_plan::Character& one : entry.ability.brings) who += (who.empty() ? "" : ", ") + one.name;
                    about += "\n" + LF("planner.brings_fmt", who.c_str());
                }
                if (entry.textOnly) about += "\n" + std::string(L("preview.text_only_note"));
                showCastTip(in.icons, entry.ability.spell, entry.ability.name, about, book_->wordsFor(entry.ability.spell, entry.ability.name));
            }
            const float icon = 24.0f * s, y = at.y + (kSpellRow * s - icon) * 0.5f;
            if (in.icons) awlui::DrawImage(in.icons->getSpellIcon(entry.ability.spell), ImVec2(at.x + 4.0f * s, y), ImVec2(at.x + 4.0f * s + icon, y + icon));
            float right = at.x + room - 6.0f * s;
            const auto tag = [&](const char* text) {
                right -= awlui::TextWidth(TextRole::Caption, text);
                awlui::TextAt(ImVec2(right, at.y + (kSpellRow * s - awlui::LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption, text, 0.0f, T::TextMuted);
                right -= 10.0f * s;
            };
            if (entry.textOnly) tag(L("planner.text_only"));
            if (entry.mythicOnly) tag(L("planner.mythic_only"));
            const float x = at.x + icon + 13.0f * s;
            awlui::TextAt(ImVec2(x, at.y + (kSpellRow * s - awlui::LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, entry.ability.name.c_str(), right - x,
                          entry.textOnly ? T::TextSecondary : T::TextPrimary);
            awlui::PopId();
        }
        awlui::PopId();
    }
    if (clicked && !wearOn_.empty()) {
        putEffect(*clicked);
        awlui::CloseMenu();
    } else if (clicked) {
        std::string id;
        const fight_plan::Cast* last = fight_plan::lastLike(*plan_, clicked->ability.name);
        const bool floor = last ? fight_plan::landsOnFloor(*last) : clicked->ability.needs == fight_plan::Needs::Floor;
        if (change(Did::AddCast, [&](FightPlan& plan) { id = fight_plan::addCast(plan, clicked->ability, t_); })) {
            pick(Picked::cast(id));
            // It lands somewhere, and only the planner knows where
            if (floor) {
                aim_ = Aim::Target;
                aimAt_ = id;
            } else {
                placeNext(id);
            }
        }
        awlui::CloseMenu();
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
}

void PlanView::drawGroups(bool asked, ImVec2 min, ImVec2 max) {
    if (asked) awlui::OpenMenu("##groupsmenu");
    if (!awlui::BeginMenuPopupAbove("##groupsmenu", min, max, awlui::MenuAlign::Left)) return;
    const auto row = [&](const std::string& name) {
        const std::string count = std::to_string(fight_plan::membersOf(*plan_, {name}, t_).size());
        const bool now = picked_.kind == Picked::Kind::People && picked_.who == Names{name};
        if (awlui::MenuItem({.label = sheet_->groupName(name).c_str(), .figure = count.c_str(), .checked = now})) pick(Picked::people({name}));
    };
    for (const char* name : {"everyone", "tanks", "healers", "melee", "ranged"}) row(name);
    const Names own = fight_plan::groupsOf(*plan_);
    if (!own.empty()) {
        awlui::MenuSeparator();
        for (const std::string& name : own) {
            if (!fight_plan::membersOf(*plan_, {name}, t_).empty()) row(name);
        }
    }
    awlui::MenuSeparator();
    Names some = pickedIds();
    std::erase_if(some, [&](const std::string& id) { return !fight_plan::playerCalled(*plan_, id); });
    const bool several = some.size() > 1;
    const std::string name = several ? LF("planner.name_these_fmt", static_cast<int>(some.size())) : std::string(L("planner.name_group"));
    if (awlui::MenuItem(name.c_str(), nullptr, several, several ? nullptr : L("planner.name_group_tip"))) askName(some, {});
    const bool late = t_ > 0.5;
    if (awlui::MenuItem(late ? LF("planner.new_stage_fmt", clockOf(t_).c_str()).c_str() : L("planner.new_stage"), nullptr, late, L("planner.new_stage_tip"))) {
        const int number = static_cast<int>(plan_->stages.size()) + (plan_->stages.empty() ? 2 : 1);
        if (change(Did::Stage, [&](FightPlan& plan) { fight_plan::addStage(plan, LF("planner.stage_fmt", number), LF("planner.stage_fmt", 1), t_); })) timeline_.askStage(t_);
    }
    awlui::EndMenuPopup();
}

// ---- A name ---------------------------------------------------------------------------------------------------------

void PlanView::askName(Names who, const std::string& now) {
    naming_.who = std::move(who);
    naming_.again = !now.empty();
    naming_.was = now;
    naming_.asked = true;
    naming_.taken = false;
    std::snprintf(naming_.text, sizeof(naming_.text), "%s", now.c_str());
}

bool PlanView::giveName(const std::string& name) {
    const Names who = naming_.who;
    // As it was shown, which may not be the name it has
    if (naming_.again && name == naming_.was) return true;
    const auto called = [&](FightPlan& plan) { return std::ranges::find(plan.players, who.front(), &fight_plan::Player::id); };
    if (naming_.again && fight_plan::playerCalled(*plan_, who.front())) {
        change(Did::Rename, [&](FightPlan& plan) { called(plan)->name = name; });
        return true;
    }
    if (naming_.again && fight_plan::castCalled(*plan_, who.front())) {
        change(Did::Rename, [&](FightPlan& plan) { std::ranges::find(plan.casts, who.front(), &fight_plan::Cast::id)->name = name; });
        return true;
    }
    if (naming_.again && fight_plan::enemyCalled(*plan_, who.front())) {
        change(Did::Rename, [&](FightPlan& plan) { std::ranges::find(plan.enemies, who.front(), &fight_plan::Enemy::id)->name = name; });
        return true;
    }
    if (naming_.again) {
        if (!fight_plan::nameIsFree(*plan_, name)) return false;
        if (change(Did::Rename, [&](FightPlan& plan) { fight_plan::renameGroup(plan, who.front(), name); })) pick(Picked::people({name}));
        return true;
    }
    // A group there is already gets new people from this stage on
    if (!fight_plan::nameIsFree(*plan_, name) && !std::ranges::contains(fight_plan::groupsOf(*plan_), name)) return false;
    if (change(Did::Group, [&](FightPlan& plan) { fight_plan::setGroup(plan, name, who, t_); })) pick(Picked::people({name}));
    return true;
}

void PlanView::drawNaming(ImVec2 min, ImVec2 max) {
    if (naming_.asked) awlui::OpenMenu("##naming");
    const bool fresh = std::exchange(naming_.asked, false);
    const float s = awlui::Scale(), width = 340.0f * s, padding = kPadding * s, room = width - 2 * padding;
    if (!awlui::MenuOpen("##naming") || naming_.who.empty()) return;
    if (!awlui::BeginPanelPopup("##naming", min, max, width, padding, awlui::DisplaySize().y * 0.5f, awlui::MenuAlign::Left)) return;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const int count = static_cast<int>(naming_.who.size());
    awlui::Paragraph(TextRole::Subheading, naming_.again ? L("planner.new_name") : LF("planner.name_these_fmt", count).c_str(), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Gap(8.0f * s);
    if (fresh || awlui::JustOpened()) awlui::FocusNext();
    const char* save = L("planner.set_name");
    const float button = awlui::ButtonWidth(save, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary);
    bool done = awlui::InlineField("##newname", naming_.text, sizeof(naming_.text), L("planner.name_hint"), room - button - 8.0f * s, false, naming_.taken);
    awlui::SameLineGap(8.0f * s);
    done = awlui::Button(save, awlui::ButtonVariant::Primary) || done;
    if (done && naming_.text[0]) {
        naming_.taken = !giveName(naming_.text);
        if (!naming_.taken) awlui::CloseMenu();
    }
    if (naming_.taken) {
        awlui::Gap(6.0f * s);
        awlui::Paragraph(TextRole::Caption, L("planner.name_taken"), room, awlui::LineHeight(TextRole::Caption) + 3.0f * s, T::Danger);
    }
    const Names own = fight_plan::groupsOf(*plan_);
    if (!naming_.again && !own.empty()) {
        awlui::Gap(12.0f * s);
        const bool stages = plan_->stages.size() > 1;
        awlui::Paragraph(TextRole::Caption, stages ? LF("planner.or_group_stage_fmt", plan_->stages[sheet_->stageAt(t_)].name.c_str()).c_str() : L("planner.or_group"), room,
                         awlui::LineHeight(TextRole::Caption) + 5.0f * s, T::TextMuted);
        std::vector<std::string> titles;
        std::vector<const char*> texts;
        for (const std::string& name : own) titles.push_back(sheet_->groupName(name));
        for (const std::string& title : titles) texts.push_back(title.c_str());
        const int clicked = awlui::NameChips("##owngroups", texts.data(), nullptr, static_cast<int>(texts.size()), room);
        if (clicked >= 0) {
            giveName(own[static_cast<size_t>(clicked)]);
            awlui::CloseMenu();
        }
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
}

// ---- A stretch to repeat --------------------------------------------------------------------------------------------

void PlanView::copyPicked() {
    // With the names it has, not those it may be shown with
    if (auto copy = fight_plan::copyOf(shown_->plan, *shown_->sheet, picked_, t_)) clip_ = std::move(copy);
}

void PlanView::pasteThere() {
    if (!clip_) return;
    Picked made;
    if (change(Did::Paste, [&](fight_plan::FightPlan& plan) { made = fight_plan::paste(plan, *sheet_, *clip_, t_, picked_); }) && made) pick(made);
}

void PlanView::startRepeat() {
    if (repeat_) {
        repeat_.reset();
        return;
    }
    // The stage it is, or all of it; what is picked stays for afterwards
    fight_plan::Stretch stretch{0, plan_->seconds, 0, 1};
    for (const fight_plan::FightStage& stage : plan_->stages) {
        const double at = fight_plan::secondsOf(*plan_, stage.at);
        if (at <= t_ + 1e-6) stretch.from = at;
        else if (at < stretch.to) stretch.to = at;
    }
    if (stretch.to - stretch.from < kShortest) stretch = {0, plan_->seconds, 0, 1};
    stretch.every = stretch.to - stretch.from;
    repeat_ = stretch;
}

}  // namespace planner

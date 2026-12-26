#include "PlayAlong/PlayAlongSetup.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "Core/Benchmark/ClassificationSuggester.h"
#include "Core/Benchmark/ProfileExtractor.h"
#include "Core/Benchmark/SpellClassification.h"
#include "Database/SpellCastDatabase.h"
#include "Database/EventTypes.h"
#include "Parser/SpecializationColors.h"
#include <algorithm>

namespace PlayAlong {

PlayAlongSetup::PlayAlongSetup(const std::vector<PlayerInfo>& players, const PickContext& context,
                               const SpellCastDatabase* casts, const ExtractedData* data,
                               const std::string& startWith)
    : context_(context), casts_(casts), data_(data) {
    picker_.setPlayers(players);
    picker_.setContext(context_);
    for (const auto& player : players) {
        if (!startWith.empty() && player.guid == startWith) take(player);
    }
}

void PlayAlongSetup::take(const PlayerInfo& player) {
    chosen_ = player;
    step_ = 1;
    keys_.load(player.specId);
    roles_ = benchmark_ui::UIClassificationReview{};

    // What the player cast in this pull, melee aside
    castInPull_.clear();
    spellNames_.clear();
    if (casts_) {
        const auto& all = casts_->getAllActorCasts();
        if (const auto it = all.find(player.guid); it != all.end()) {
            for (const auto& cast : it->second) {
                if (cast.spell_id > 1) castInPull_.insert(cast.spell_id);
            }
        }
    }
    // Keys from other pulls stay saved but don't count here
    keys_.setUsedSpells(castInPull_);

    // The same role suggestions the Compare wizard makes, so the table has
    // this player's spells in it; rulings already made are kept
    if (data_) {
        int32_t pullEnd = 0;
        for (const auto& cast : data_->spellCastEvents) pullEnd = std::max(pullEnd, cast.end_timestamp_ms);
        auto& store = benchmark::ClassificationStore::instance();
        std::unordered_set<uint32_t> ignored;
        if (const auto* existing = store.find(player.specId)) {
            for (uint32_t id : existing->ignoredSpellIds()) ignored.insert(id);
        }
        const std::string specName = parser::getSpecName(player.specId);
        benchmark::SuggesterInput input =
            benchmark::buildSuggesterInput(*data_, player.guid, player.specId, specName, pullEnd, ignored);
        input.fallbackName = [](uint32_t id) {
            return SpellNameDatabase::instance().hasSpellName(id) ? std::string(SPELL_NAME(id)) : std::string();
        };
        benchmark::SpecClassification suggested = benchmark::suggestClassifications(input);
        suggested.specId = player.specId;
        suggested.specName = specName;
        store.mergeSuggestions(suggested);
    }
    nameSpells();
}

void PlayAlongSetup::nameSpells() {
    spellNames_.clear();
    namesRevision_ = SpellNameDatabase::instance().revision();
    if (!chosen_) return;
    if (const auto* spec = benchmark::ClassificationStore::instance().find(chosen_->specId)) {
        // Auto-attack is logged as spell 1, which the game data has an unrelated old spell for
        for (const auto& [id, spell] : spec->spells) {
            spellNames_[id] = id == benchmark::kMeleeSpellId ? std::string(L("common.melee")) : std::string(SPELL_NAME(id));
        }
        for (const auto& [id, aura] : spec->auras) spellNames_[id] = SPELL_NAME(id);
    }
}

int PlayAlongSetup::keysLeft() const {
    const auto* spec = benchmark::ClassificationStore::instance().find(chosen_ ? chosen_->specId : 0);
    int left = 0;
    for (uint32_t id : castInPull_) {
        if (keys_.hasKeybind(id)) continue;
        if (spec) {
            const auto it = spec->spells.find(id);
            if (it != spec->spells.end() && it->second.role == benchmark::CastRole::Ignored) continue;
            if (it == spec->spells.end()) continue;   // not in the table, so not offered
        }
        ++left;
    }
    return left;
}

PlayAlongSetup::Result PlayAlongSetup::render(SpellIconLoader* icons) {
    if (step_ == 1 && chosen_) return renderKeys(icons);

    const float s = awlui::Scale();
    // The pull's crumb goes back to the replay
    awlui::Crumb crumbs[2];
    int crumbCount = 0;
    if (!context_.where.empty()) crumbs[crumbCount++] = {context_.where.c_str()};
    crumbs[crumbCount++] = {L("pick.for_play_along")};
    const awlui::KeyHint keys[] = {{"Enter", L("pick.key_choose")}};
    const awlui::TaskFrame frame = awlui::BeginTaskFrame("##PlayAlongSetup", L("landing.title"), crumbs, crumbCount,
                                                         crumbCount - 1, L("common.back"), keys, 1);
    Result result = Result::Running;
    if (frame.crumbClicked >= 0 || awlui::KeyPressed(ImGuiKey_Escape)) result = Result::Replay;

    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    const float top = frame.min.y + 12.0f * s;
    const float tabsH = awlui::CountTabsHeight();

    // The steps, with who is chosen beside Player, and Next at the right
    const std::string playerTab = LF("prepare.step_n", 1, L("common.player"));
    const std::string keysTab = LF("prepare.step_n", 2, L("playalong.step_keys"));
    const char* labels[2] = {playerTab.c_str(), keysTab.c_str()};
    const std::string who = chosen_ ? chosen_->name : std::string();
    const char* counts[2] = {who.empty() ? nullptr : who.c_str(), nullptr};
    const bool enabled[2] = {true, chosen_.has_value()};
    int tab = step_;
    awlui::MoveTo(ImVec2(left, top));
    if (awlui::CountTabs("##playalong_steps", labels, counts, 2, &tab, enabled, right - left) && tab == 1 && chosen_) {
        take(*chosen_);
    }
    const float controlY = top + (tabsH - awlui::theme::ControlHeight * s) * 0.5f;
    float x = right;
    if (chosen_) {
        const char* next = L("playalong.next_keys");
        x -= awlui::ButtonWidth(next, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
        awlui::MoveTo(ImVec2(x, controlY));
        if (awlui::Button(next, awlui::ButtonVariant::Ghost)) take(*chosen_);
        x -= 24.0f * s;
    }
    const char* explain = L("playalong.explain_player");
    const float explainW = awlui::TextWidth(awlui::TextRole::Body, explain);
    if (x - explainW > left + awlui::CountTabsWidth(labels, counts, 2) + 24.0f * s) {
        awlui::TextAt(ImVec2(x - explainW, top + (tabsH - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f),
                      awlui::TextRole::Body, explain, 0.0f, awlui::theme::TextMuted);
    }

    const int taken = picker_.renderBody(left, top + tabsH + 16.0f * s, right - left);
    awlui::EndTaskFrame();

    if (taken >= 0 && result == Result::Running) take(picker_.player(taken));
    return result;
}

PlayAlongSetup::Result PlayAlongSetup::renderKeys(SpellIconLoader* icons) {
    const float s = awlui::Scale();
    awlui::Crumb crumbs[2];
    int crumbCount = 0;
    if (!context_.where.empty()) crumbs[crumbCount++] = {context_.where.c_str()};
    crumbs[crumbCount++] = {L("pick.for_play_along")};
    const awlui::KeyHint keys[] = {{"1-0", L("classify.key_role")}, {"Enter", L("classify.confirm")}};
    const awlui::TaskFrame frame = awlui::BeginTaskFrame("##PlayAlongSetup", L("landing.title"), crumbs, crumbCount,
                                                         crumbCount - 1, L("common.back"), keys, 2);
    Result result = Result::Running;
    if (frame.crumbClicked >= 0 || awlui::KeyPressed(ImGuiKey_Escape)) result = Result::Replay;

    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    const float top = frame.min.y + 12.0f * s;
    const float tabsH = awlui::CountTabsHeight();

    // The steps, with who is chosen and how many keys are left
    const int keysLeft = this->keysLeft();
    const std::string playerTab = LF("prepare.step_n", 1, L("common.player"));
    const std::string keysTab = LF("prepare.step_n", 2, L("playalong.step_keys"));
    const std::string leftText = keysLeft > 0 ? LF("playalong.keys_left", keysLeft) : std::string();
    const char* labels[2] = {playerTab.c_str(), keysTab.c_str()};
    const char* counts[2] = {chosen_->name.c_str(), leftText.empty() ? nullptr : leftText.c_str()};
    int tab = 1;
    awlui::MoveTo(ImVec2(left, top));
    if (awlui::CountTabs("##playalong_steps", labels, counts, 2, &tab, nullptr, right - left) && tab == 0) {
        step_ = 0;
    }

    // Start, once every spell cast in this pull has a key or is ruled Ignored
    const float controlY = top + (tabsH - awlui::theme::ControlHeight * s) * 0.5f;
    const char* start = L("playalong.start");
    float x = right - awlui::ButtonWidth(start, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary);
    awlui::MoveTo(ImVec2(x, controlY));
    awlui::BeginDisabled(keysLeft > 0);
    if (awlui::Button(start, awlui::ButtonVariant::Primary)) result = Result::Start;
    awlui::EndDisabled();
    if (keysLeft > 0) awlui::ItemTooltip(LF("playalong.start_blocked", keysLeft).c_str());
    const std::string explain = LF("playalong.keys_saved", parser::getSpecName(chosen_->specId));
    const float explainW = awlui::TextWidth(awlui::TextRole::Body, explain.c_str());
    x -= 24.0f * s;
    if (x - explainW > left + awlui::CountTabsWidth(labels, counts, 2) + 24.0f * s) {
        awlui::TextAt(ImVec2(x - explainW, top + (tabsH - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f),
                      awlui::TextRole::Body, explain.c_str(), 0.0f, awlui::theme::TextMuted);
    }

    benchmark_ui::ClassificationReviewContext context;
    context.specId = chosen_->specId;
    context.specName = parser::getSpecName(chosen_->specId);
    // The language changed since the names were taken
    if (namesRevision_ != SpellNameDatabase::instance().revision()) nameSpells();
    context.spellNames = &spellNames_;
    context.iconLoader = icons;
    context.keys = &keys_;
    context.castInPull = &castInPull_;
    roles_.renderBody(context, left, top + tabsH + 16.0f * s, right, frame.max.y);
    awlui::EndTaskFrame();
    return result;
}

} // namespace PlayAlong

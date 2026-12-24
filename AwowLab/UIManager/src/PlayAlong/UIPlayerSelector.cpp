#include "PlayAlong/UIPlayerSelector.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Parser/SpecializationColors.h"
#include "UI/ActorAppearanceSettings.h"
#include "UI/GroupRoster.h"
#include <algorithm>
#include <cstdio>

namespace PlayAlong {
namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr int kColumns = 5;
const char* const kColumnKeys[kColumns] = {"common.tanks", "common.healers", "common.melee", "common.ranged",
                                           "pick.role_unknown"};

int columnOf(uint16_t specId) {
    switch (ActorAppearanceSettings::getRoleFromSpecId(specId)) {
        case ActorRole::Tank: return 0;
        case ActorRole::Healer: return 1;
        case ActorRole::MeleeDPS: return 2;
        case ActorRole::RangedDPS: return 3;
        case ActorRole::Unknown: break;
    }
    return 4;
}

const char* purposeKey(PickFor purpose) {
    switch (purpose) {
        case PickFor::Reference: return "common.save_a_reference";
        case PickFor::Compare: return "common.compare_a_pull";
        case PickFor::Package: return "pick.for_package";
        case PickFor::Self: return "common.watch_live";
        case PickFor::PlayAlong: break;
    }
    return "pick.for_play_along";
}

const char* actionKey(PickFor purpose) {
    switch (purpose) {
        case PickFor::Reference: return "common.use_as_reference";
        case PickFor::Compare: return "common.compare";
        case PickFor::Package: return "pick.act_package";
        case PickFor::Self: return "pick.act_self";
        case PickFor::PlayAlong: break;
    }
    return "pick.act_play_along";
}

}  // namespace

void UIPlayerSelector::setPlayers(const std::vector<PlayerInfo>& players) {
    players_ = players;
    // Each column sorted by name; the cursor's order runs down the left
    // column, then the right
    order_.clear();
    column_.resize(players_.size());
    for (size_t i = 0; i < players_.size(); ++i) column_[i] = columnOf(players_[i].specId);
    for (int column : {0, 1, 2, 3, 4}) {
        std::vector<int> in;
        for (size_t i = 0; i < players_.size(); ++i) {
            if (column_[i] == column) in.push_back(static_cast<int>(i));
        }
        std::sort(in.begin(), in.end(), [this](int a, int b) { return players_[a].name < players_[b].name; });
        order_.insert(order_.end(), in.begin(), in.end());
    }
    setContext(context_);
}

void UIPlayerSelector::setContext(const PickContext& context) {
    context_ = context;
    cursor_ = 0;
    for (size_t i = 0; i < order_.size(); ++i) {
        if (!context_.self.empty() && players_[order_[i]].name == context_.self) cursor_ = static_cast<int>(i);
    }
}

void UIPlayerSelector::reset() {
    selection_ = PlayerSelection{};
    isOpen_ = false;
    cancelled_ = false;
}

void UIPlayerSelector::choose(int index) {
    selection_.selected = true;
    selection_.playerGuid = players_[index].guid;
    selection_.playerName = players_[index].name;
    selection_.specId = players_[index].specId;
    isOpen_ = false;
}

int UIPlayerSelector::renderBody(float left, float listTop, float width) {
    const float s = awlui::Scale();
    int taken = -1;

    // Two columns: tanks over healers, melee over ranged; players whose
    // role isn't known go under the shorter one
    int leftCount = 0;
    int rightCount = 0;
    int unknown = 0;
    for (int c : column_) {
        leftCount += c <= 1 ? 1 : 0;
        rightCount += c == 2 || c == 3 ? 1 : 0;
        unknown += c == 4 ? 1 : 0;
    }
    const bool unknownLeft = leftCount <= rightCount;
    const float gap = 24.0f * s;
    const float columnW = (width - gap) * 0.5f;
    const float rowH = 40.0f * s;

    // Keyboard: arrows move the cursor, Enter takes it
    const int count = static_cast<int>(order_.size());
    if (count > 0 && awlui::KeysFree()) {
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) cursor_ = std::min(cursor_ + 1, count - 1);
        if (awlui::KeyPressed(ImGuiKey_UpArrow)) cursor_ = std::max(cursor_ - 1, 0);
        if (awlui::EnterPressed()) taken = order_[cursor_];
    }

    const auto drawColumn = [&](float x, std::initializer_list<int> columns) {
        awlui::MoveTo(ImVec2(x, listTop));
        for (int column : columns) {
            int inColumn = 0;
            for (int c : column_) inColumn += c == column ? 1 : 0;
            if (inColumn == 0) continue;
            const std::string number = std::to_string(inColumn);
            const ImVec2 at = awlui::Cursor();
            awlui::MoveTo(ImVec2(x, at.y));
            awlui::SectionCaption(L(kColumnKeys[column]), number.c_str(), T::TextMuted, columnW);
            for (int i = 0; i < count; ++i) {
                const int index = order_[i];
                if (column_[index] != column) continue;
                const PlayerInfo& player = players_[index];
                // "Kirrow-Zul'jin-US" shows as Kirrow, with the realm beside it
                const std::string name = awlui::format::playerName(player.name);
                const std::string realm = awlui::format::playerRealm(player.name);
                const uint32_t colour = player.specId != 0       ? specColour(player.specId)
                                      : !player.className.empty() ? classColour(player.className)
                                                                  : IM_COL32(160, 160, 160, 255);
                const char* spec = player.specId != 0 ? parser::getSpecName(player.specId) : player.className.c_str();
                const bool you = !context_.self.empty() && player.name == context_.self;
                awlui::MoveTo(ImVec2(x, awlui::Cursor().y));
                char id[32];
                std::snprintf(id, sizeof(id), "##player%d", index);
                const awlui::PlayerRowResult row =
                    awlui::PlayerRow(id, name.c_str(), realm.c_str(), colour, spec, you ? L("common.you") : nullptr,
                                     L(actionKey(context_.purpose)), i == cursor_, columnW, rowH);
                if (row.hovered) cursor_ = i;
                if (row.clicked) taken = index;
            }
            awlui::Reserve(ImVec2(columnW, 12.0f * s));
        }
    };
    if (unknownLeft) {
        drawColumn(left, {0, 1, 4});
        drawColumn(left + columnW + gap, {2, 3});
    } else {
        drawColumn(left, {0, 1});
        drawColumn(left + columnW + gap, {2, 3, 4});
    }
    if (count == 0) {
        awlui::TextAt(ImVec2(left, listTop), TextRole::Secondary, L("pick.nobody"), width);
    }
    return taken;

}

bool UIPlayerSelector::render() {
    if (!isOpen_) return false;
    const float s = awlui::Scale();

    awlui::Crumb crumbs[4];
    int crumbCount = 0;
    crumbs[crumbCount++] = {L("common.home")};
    crumbs[crumbCount++] = {L(purposeKey(context_.purpose))};
    if (!context_.where.empty()) crumbs[crumbCount++] = {context_.where.c_str()};
    crumbs[crumbCount++] = {L("pick.pick_player")};
    const awlui::KeyHint keys[] = {{"Enter", L("pick.key_choose")}};
    const awlui::TaskFrame frame = awlui::BeginTaskFrame("##PlayerSelector", L("landing.title"), crumbs, crumbCount, 1,
                                                         L("common.cancel"), keys, 1);
    bool cancelled = frame.crumbClicked == 0;

    const float left = frame.min.x + frame.margin;
    const float width = frame.max.x - frame.margin - left;
    awlui::MoveTo(ImVec2(left, frame.min.y + 12.0f * s));
    char instruction[256];
    std::snprintf(instruction, sizeof(instruction), "%s", L(context_.purpose == PickFor::Self ? "pick.ask_self"
                                                            : context_.purpose == PickFor::Reference ? "pick.ask_reference"
                                                            : context_.purpose == PickFor::Compare ? "pick.ask_compare"
                                                            : context_.purpose == PickFor::Package ? "pick.ask_package"
                                                                                                   : "pick.ask_play_along"));
    cancelled |= awlui::PickBar(L(purposeKey(context_.purpose)), instruction, L("common.cancel"), width, 40.0f * s);

    const float listTop = frame.min.y + 12.0f * s + 40.0f * s + 16.0f * s;
    if (awlui::KeyPressed(ImGuiKey_Escape)) cancelled = true;
    const int taken = renderBody(left, listTop, width);
    if (taken >= 0) choose(taken);

    awlui::EndTaskFrame();

    if (cancelled && !selection_.selected) {
        cancelled_ = true;
        isOpen_ = false;
    }
    return !isOpen_;
}

} // namespace PlayAlong

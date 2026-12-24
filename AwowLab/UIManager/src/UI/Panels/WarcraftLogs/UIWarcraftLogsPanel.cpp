#include "UI/Panels/WarcraftLogs/UIWarcraftLogsPanel.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Widgets.h"
#include "Core/FightIndex.h"
#include "Core/WarcraftLogsSession.h"
#include "Core/LocalizationManager.h"
#include "Core/Settings/WclSettings.h"
#include "Adapter/WclToAwowAdapter.h"
#include <imgui.h>
#include <ctime>

UIWarcraftLogsPanel::UIWarcraftLogsPanel()
    : session_(nullptr)
    , selectedFightId_(-1)
    , fightSelected_(false)
    , cancelled_(false)
    , isLoading_(false)
    , progressValue_(0.0f)
{
}

void UIWarcraftLogsPanel::setSession(warcraftlogs::WarcraftLogsSession* session) {
    session_ = session;
    selectedFightId_ = -1;
    fightSelected_ = false;
    cancelled_ = false;
}

void UIWarcraftLogsPanel::reset() {
    session_ = nullptr;
    selectedFightId_ = -1;
    fightSelected_ = false;
    cancelled_ = false;
    isLoading_ = false;
    progressMessage_.clear();
    progressValue_ = 0.0f;
}

void UIWarcraftLogsPanel::setProgress(const std::string& message, float progress) {
    progressMessage_ = message;
    progressValue_ = progress;
}

bool UIWarcraftLogsPanel::render() {
    if (fightSelected_ || cancelled_) return false;
    const float s = awlui::Scale();

    // The report as the home page lists it, read from the fight index once
    const std::string code = session_ ? session_->getReportCode() : std::string();
    if (code != reportCode_) {
        reportCode_ = code;
        FightIndex index;
        index.load();
        std::vector<IndexedSource> sources;
        if (const IndexedSource* source = index.source(code)) sources.push_back(*source);
        warcraftlogs::WarcraftLogsSession* session = session_;
        list_.build(sources, [session](const std::string&, int32_t fightId) {
            return session && session->isFightCached(fightId);
        });
    }

    const awlui::Crumb crumbs[3] = {{L("common.home")}, {code.c_str()}, {L("pick.pick_fight")}};
    const awlui::KeyHint keys[] = {{"Enter", L("pick.key_choose")}};
    const awlui::TaskFrame frame =
        awlui::BeginTaskFrame("##FightSelector", L("landing.title"), crumbs, 3, 1, L("common.cancel"), keys, 1);
    if (frame.crumbClicked == 0) cancelled_ = true;

    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    awlui::MoveTo(ImVec2(left, frame.min.y + 12.0f * s));
    if (awlui::PickBar(L("pick.for_report"), L("pick.ask_fight"), L("common.cancel"), right - left, 40.0f * s)) {
        cancelled_ = true;
    }
    if (awlui::KeyPressed(ImGuiKey_Escape)) cancelled_ = true;

    const RecentRow* row = nullptr;
    int pull = 0;
    if (list_.draw(left, frame.min.y + 64.0f * s, right, frame.max.y, frame.max.x - frame.min.x, L("pick.act_pull"),
                   &row, &pull) &&
        pull >= 0 && pull < static_cast<int>(row->fightIds.size())) {
        selectedFightId_ = row->fightIds[pull];
        fightSelected_ = true;
    }

    awlui::EndTaskFrame();
    return fightSelected_;
}

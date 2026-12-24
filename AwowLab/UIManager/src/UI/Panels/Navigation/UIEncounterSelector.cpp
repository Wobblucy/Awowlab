#include "UI/Panels/Navigation/UIEncounterSelector.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Widgets.h"
#include "Core/FightIndex.h"
#include "Core/LocalizationManager.h"
#include "Encounter/EncounterSegment.h"
#include <imgui.h>

void UIEncounterSelector::setEncounters(const std::vector<EncounterSegment>& encounters, const std::string& logPath) {
    encounters_ = encounters;
    const size_t slash = logPath.find_last_of("\\/");
    logName_ = slash == std::string::npos ? logPath : logPath.substr(slash + 1);
    selectedIndex_ = 0;
    encounterSelected_ = false;
    refreshRequested_ = false;
    returnToHomeRequested_ = false;

    FightIndex index;
    index.load();
    list_.build({index.logView(logPath, encounters_)}, nullptr);
}

void UIEncounterSelector::setFileInfo(size_t, size_t, size_t) {}

bool UIEncounterSelector::render() {
    if (encounterSelected_) return false;
    const float s = awlui::Scale();

    const awlui::Crumb crumbs[3] = {{L("common.home")},
                                    {logName_.empty() ? L("pick.combat_log") : logName_.c_str()},
                                    {L("pick.pick_pull")}};
    const awlui::KeyHint keys[] = {{"F5", L("pick.key_read_again")}, {"Enter", L("pick.key_choose")}};
    const awlui::TaskFrame frame =
        awlui::BeginTaskFrame("##EncounterSelector", L("landing.title"), crumbs, 3, 1, L("common.cancel"), keys, 2);
    if (frame.crumbClicked == 0) returnToHomeRequested_ = true;

    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    awlui::MoveTo(ImVec2(left, frame.min.y + 12.0f * s));
    if (awlui::PickBar(L("pick.for_open"), L("pick.ask_pull"), L("common.cancel"), right - left, 40.0f * s)) {
        returnToHomeRequested_ = true;
    }
    if (awlui::KeyPressed(ImGuiKey_Escape)) returnToHomeRequested_ = true;
    if (awlui::KeyPressed(ImGuiKey_F5)) refreshRequested_ = true;

    const RecentRow* row = nullptr;
    int pull = 0;
    if (list_.draw(left, frame.min.y + 64.0f * s, right, frame.max.y, frame.max.x - frame.min.x, L("pick.act_pull"),
                   &row, &pull) &&
        pull >= 0 && pull < static_cast<int>(row->pullStartMs.size())) {
        for (size_t i = 0; i < encounters_.size(); ++i) {
            if (encounters_[i].startTimestamp_ms == row->pullStartMs[pull]) {
                selectedIndex_ = i;
                encounterSelected_ = true;
                break;
            }
        }
    }

    awlui::EndTaskFrame();
    return encounterSelected_;
}

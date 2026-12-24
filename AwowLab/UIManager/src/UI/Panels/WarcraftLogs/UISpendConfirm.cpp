#include "UI/Panels/WarcraftLogs/UISpendConfirm.h"
#include "UI/Panels/WarcraftLogs/ReportStrip.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"

namespace awow {

UISpendConfirm::UISpendConfirm(std::string fightName, int points, int usedThisHour)
    : fightName_(std::move(fightName)), points_(points), usedThisHour_(usedThisHour) {}

UISpendConfirm::Result UISpendConfirm::render() {
    const float s = awlui::Scale();
    const awlui::Crumb crumbs[2] = {{fightName_.c_str()}, {L("common.download")}};
    const awlui::KeyHint keys[] = {{"Enter", L("common.download")}};
    const awlui::TaskFrame frame =
        awlui::BeginTaskFrame("##SpendConfirm", L("landing.title"), crumbs, 2, 1, L("common.back"), keys, 1);
    Result result = Result::Waiting;
    if (frame.crumbClicked >= 0 || awlui::KeyPressed(ImGuiKey_Escape)) result = Result::Back;

    const float left = frame.min.x + frame.margin;
    const float width = std::min(frame.max.x - frame.margin - left, 720.0f * s);
    const float top = frame.min.y + 24.0f * s;
    // An area at the margin, so every line flows from there
    awlui::MoveTo(ImVec2(left, top));
    awlui::BeginArea("##spend", ImVec2(width, frame.max.y - top));
    awlui::PushSpacing(ImVec2(8.0f * s, 10.0f * s));

    awlui::Text(awlui::TextRole::Heading, "%s", L("wcl.spend_title"));
    awlui::TextWrapped(awlui::TextRole::Body, "%s", LF("wcl.spend_body", fightName_.c_str(), points_).c_str());
    if (usedThisHour_ > 0) {
        awlui::TextWrapped(awlui::TextRole::Muted, "%s", LF("wcl.spend_used", usedThisHour_).c_str());
    }
    awlui::Gap(8.0f * s);

    if (awlui::Button(L("common.download"), awlui::ButtonVariant::Primary) || awlui::EnterPressed()) {
        result = Result::Download;
    }
    awlui::SameLineGap(12.0f * s);
    if (awlui::Button(L("common.back"), awlui::ButtonVariant::Ghost)) result = Result::Back;
    awlui::Gap(4.0f * s);
    awlui::Checkbox(L("wcl.spend_dont_ask"), &dontAsk_);

    // What the points are, as the report strip's tooltip explains them
    awlui::Gap(16.0f * s);
    awlui::SectionCaption(L("common.points"), nullptr, awlui::theme::TextMuted, width);
    ReportStrip::pointsTooltipBody();

    awlui::PopSpacing();
    awlui::EndArea();
    awlui::EndTaskFrame();
    return result;
}

} // namespace awow

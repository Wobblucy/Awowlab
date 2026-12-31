#include "Planner/CastTip.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "Core/LocalizationManager.h"
#include "UI/SpellIconLoader.h"

#include <cmath>
#include <cstdio>

using awlui::TextRole;

namespace planner {

void showCastTip(SpellIconLoader* icons, uint32_t spell, const std::string& title, const std::string& about, const BossBook::Words* words) {
    if (!awlui::BeginRichTooltipNow()) return;
    const float s = awlui::Scale(), icon = awlui::LineHeight(TextRole::Subheading) + 4.0f * s;
    const ImVec2 at = awlui::Cursor();
    float x = at.x;
    if (icons) {
        awlui::DrawImage(icons->getSpellIcon(spell), at, ImVec2(at.x + icon, at.y + icon));
        x += icon + 8.0f * s;
    }
    awlui::MoveTo(ImVec2(x, at.y + 2.0f * s));
    awlui::Text(TextRole::Subheading, "%s", title.c_str());
    if (!about.empty()) awlui::TextWrapped(TextRole::Secondary, "%s", about.c_str());
    if (words && !words->does.empty()) {
        awlui::Gap(2.0f * s);
        awlui::TextWrapped(TextRole::Body, "%s", words->does.c_str());
    }
    awlui::EndRichTooltip();
}

std::string castTimeText(double seconds) {
    if (seconds < 0.05) return L("planner.instant");
    char text[16];
    std::snprintf(text, sizeof(text), std::abs(seconds - std::round(seconds)) < 0.05 ? "%.0f" : "%.1f", seconds);
    return LF("planner.cast_time_fmt", text);
}

}  // namespace planner

#include "UI/Overlay/UIStalenessIndicator.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "Core/LocalizationManager.h"
#include <cstdio>

void UIStalenessIndicator::renderCompact(std::chrono::seconds secondsSinceWrite) {
    int64_t seconds = secondsSinceWrite.count();
    ImVec4 color = getColor(seconds);

    char timeBuf[32];
    formatTime(seconds, timeBuf, sizeof(timeBuf));

    // A coloured dot and the short time, centred on the buttons beside them
    ImVec2 cursorPos = awlui::Cursor();
    cursorPos.y += (awlui::theme::ControlHeight * awlui::Scale() - awlui::TextLineHeight()) / 2.0f;
    const float radius = 3.0f;
    const ImVec2 center(cursorPos.x + radius, cursorPos.y + awlui::TextLineHeight() / 2.0f);
    awlui::DrawList()->AddCircleFilled(center, radius, awlui::ToU32(color));

    awlui::MoveTo(ImVec2(cursorPos.x + radius * 2 + 4.0f, cursorPos.y));
    awlui::TextIn(awlui::TextRole::Body, ImVec4(0.7f, 0.7f, 0.7f, 1.0f), timeBuf);

    if (awlui::LastItemHovered()) {
        renderTooltip(seconds);
    }
}

ImVec4 UIStalenessIndicator::getColor(int64_t seconds) {
    if (seconds < 10) {
        // Green - fresh
        return ImVec4(0.2f, 0.9f, 0.3f, 1.0f);
    } else if (seconds < 60) {
        // Yellow - somewhat stale
        return ImVec4(0.9f, 0.9f, 0.2f, 1.0f);
    } else if (seconds < 120) {
        // Orange - stale
        return ImVec4(0.9f, 0.6f, 0.2f, 1.0f);
    } else {
        // Red - very stale
        return ImVec4(0.9f, 0.3f, 0.2f, 1.0f);
    }
}

const char* UIStalenessIndicator::formatTime(int64_t seconds, char* buffer, size_t bufferSize) {
    if (seconds < 60) {
        snprintf(buffer, bufferSize, "%llds", seconds);
    } else if (seconds < 3600) {
        int minutes = static_cast<int>(seconds / 60);
        int secs = static_cast<int>(seconds % 60);
        snprintf(buffer, bufferSize, "%dm %ds", minutes, secs);
    } else {
        int hours = static_cast<int>(seconds / 3600);
        int minutes = static_cast<int>((seconds % 3600) / 60);
        snprintf(buffer, bufferSize, "%dh %dm", hours, minutes);
    }
    return buffer;
}

void UIStalenessIndicator::renderTooltip(int64_t seconds) {
    if (!awlui::BeginRichTooltipNow()) return;

    const char* state = seconds < 10    ? L("overlay.log_fresh")
                        : seconds < 60  ? L("overlay.log_slightly_behind")
                        : seconds < 120 ? L("overlay.log_stale")
                                        : L("overlay.log_very_stale");
    awlui::TextIn(awlui::TextRole::Body, getColor(seconds), state);
    awlui::Divider(4.0f * awlui::Scale());
    awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextPrimary, L("overlay.log_flush_note"), true);

    awlui::EndRichTooltip();
}

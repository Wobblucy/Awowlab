#include "UI/Panels/Navigation/UIHelpPanel.h"
#include "Core/ReplayLayout.h"
#include "Core/LocalizationManager.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include <algorithm>

namespace {

struct Shortcut {
    const char* keys;
    const char* description;
};

}  // namespace

void UIHelpPanel::render() {
    if (!visible_) return;

    const awlui::ToolWindowFrame frame =
        replay::ReplayLayout::instance().beginPanel("help", L("help.title"), &visible_);
    if (frame.shown) {
        const float s = awlui::Scale();
        const Shortcut playback[] = {
            {L("common.space"), L("help.space")},
            {L("help.key_q"), L("help.q")},
            {L("help.key_e"), L("help.e")},
            {L("help.key_shift_drag"), L("help.shift_drag")},
            {"[ / ]", L("help.brackets")},
        };
        const Shortcut speed[] = {
            {L("help.key_1"), L("help.speed_1")},
            {L("help.key_2"), L("help.speed_2")},
            {L("help.key_3"), L("help.speed_3")},
            {L("help.key_4"), L("help.speed_4")},
            {L("help.key_5"), L("help.speed_5")},
        };
        const Shortcut camera[] = {
            {L("help.key_wasd"), L("help.wasd")},
            {L("help.key_r"), L("help.r")},
            {"T", L("help.t")},
            {L("help.key_lmb"), L("help.lmb")},
            {L("help.key_rmb"), L("help.rmb")},
            {L("help.key_scroll"), L("help.scroll")},
        };
        const Shortcut other[] = {
            {L("help.key_f1"), L("help.f1")},
            {"H", L("help.h")},
            {"M", L("common.map_notes")},
            {"Ctrl+1-5", L("help.ctrl_numbers")},
            {L("help.key_f5"), L("help.f5")},
            {"Shift+F10", L("help.shift_f10")},
            {"Del", L("help.del_note")},
        };
        struct Section {
            const char* title;
            const Shortcut* rows;
            int count;
        };
        const Section sections[] = {
            {L("help.playback"), playback, static_cast<int>(std::size(playback))},
            {L("common.speed"), speed, static_cast<int>(std::size(speed))},
            {L("common.camera"), camera, static_cast<int>(std::size(camera))},
            {L("help.other"), other, static_cast<int>(std::size(other))},
        };

        // Every description starts in one column, after the widest key
        float keyColumn = 0.0f;
        for (const Section& section : sections) {
            for (int i = 0; i < section.count; ++i) {
                keyColumn = std::max(keyColumn, awlui::KeycapWidth(section.rows[i].keys));
            }
        }
        keyColumn += 12.0f * s;

        awlui::MoveTo(frame.min);
        awlui::BeginArea("##help", ImVec2(frame.max.x - frame.min.x, frame.max.y - frame.min.y), ImVec2(0.0f, 0.0f),
                         true);
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        const float width = awlui::Available().x;
        const float rowH = 26.0f * s;
        for (size_t n = 0; n < std::size(sections); ++n) {
            const Section& section = sections[n];
            if (n > 0) awlui::Gap(10.0f * s);
            awlui::SectionCaption(section.title, nullptr, awlui::theme::TextMuted, width);
            awlui::Gap(2.0f * s);
            for (int i = 0; i < section.count; ++i) {
                renderShortcutRow(section.rows[i].keys, section.rows[i].description, keyColumn, width, rowH);
            }
        }
        awlui::Gap(10.0f * s);
        awlui::Muted(L("help.close_hint"));
        awlui::PopSpacing();
        awlui::EndArea();
    }
    replay::ReplayLayout::instance().endPanel();
}

void UIHelpPanel::renderShortcutRow(const char* keys, const char* description, float keyColumn, float width,
                                    float height) {
    const ImVec2 at = awlui::Cursor();
    const float capHeight = awlui::LineHeight(awlui::TextRole::Label) + 4.0f;
    awlui::MoveTo(ImVec2(at.x, at.y + (height - capHeight) * 0.5f));
    awlui::Keycap(keys);
    // A description too long for one line wraps, and the row grows with it
    const float room = std::max(width - keyColumn, 1.0f);
    const float lineH = awlui::LineHeight(awlui::TextRole::Body);
    const float textH = awlui::WrappedHeight(awlui::TextRole::Body, description, room, lineH);
    const float rowH = std::max(height, textH + (height - lineH));
    awlui::MoveTo(ImVec2(at.x + keyColumn, at.y + (height - lineH) * 0.5f));
    awlui::Paragraph(awlui::TextRole::Body, description, room, lineH);
    awlui::MoveTo(at);
    awlui::Reserve(ImVec2(width, rowH));
}

#include "AwlUI/Text.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstring>

namespace awlui {

namespace {

struct RoleStyle {
    ImFont* font;
    ImVec4 colour;
};

RoleStyle styleFor(TextRole role) {
    const theme::FontSet& fonts = theme::fonts();
    switch (role) {
        case TextRole::Display:    return {fonts.display ? fonts.display : fonts.heading, theme::TextPrimary};
        case TextRole::Heading:    return {fonts.heading ? fonts.heading : fonts.medium, theme::TextPrimary};
        case TextRole::Subheading: return {fonts.medium, theme::TextPrimary};
        case TextRole::Label:      return {fonts.medium, theme::TextSecondary};
        case TextRole::Secondary:  return {nullptr, theme::TextSecondary};
        case TextRole::Muted:      return {nullptr, theme::TextMuted};
        case TextRole::Disabled:   return {nullptr, theme::TextDisabled};
        case TextRole::Number:     return {fonts.mono, theme::TextSecondary};
        case TextRole::Caption:    return {fonts.caption ? fonts.caption : fonts.medium, theme::TextMuted};
        case TextRole::NumberSmall: return {fonts.monoSmall ? fonts.monoSmall : fonts.mono, theme::TextMuted};
        case TextRole::Body:
        default:                   return {nullptr, theme::TextPrimary};
    }
}

void drawV(TextRole role, bool wrapped, const char* fmt, va_list args) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    ImGui::PushStyleColor(ImGuiCol_Text, style.colour);
    if (wrapped) {
        ImGui::TextWrappedV(fmt, args);
    } else {
        ImGui::TextV(fmt, args);
    }
    ImGui::PopStyleColor();
    if (style.font) ImGui::PopFont();
}

void drawPlain(TextRole role, const char* text) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    ImGui::PushStyleColor(ImGuiCol_Text, style.colour);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    if (style.font) ImGui::PopFont();
}

}  // namespace

ImVec4 statusColour(Status status) {
    switch (status) {
        case Status::Success: return theme::Success;
        case Status::Warning: return theme::Warn;
        case Status::Error:   return theme::Danger;
        case Status::Info:
        default:              return theme::Info;
    }
}

ImVec4 statusTint(Status status) {
    ImVec4 colour = statusColour(status);
    colour.w = 0.14f;
    return colour;
}

void Text(TextRole role, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    drawV(role, false, fmt, args);
    va_end(args);
}

void TextWrapped(TextRole role, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    drawV(role, true, fmt, args);
    va_end(args);
}

void TextStatus(Status status, const char* fmt, ...) {
    ImGui::PushStyleColor(ImGuiCol_Text, statusColour(status));
    va_list args;
    va_start(args, fmt);
    ImGui::TextV(fmt, args);
    va_end(args);
    ImGui::PopStyleColor();
}

void Heading(const char* text)    { drawPlain(TextRole::Heading, text); }
void Subheading(const char* text) { drawPlain(TextRole::Subheading, text); }
void Label(const char* text)      { drawPlain(TextRole::Label, text); }
void Muted(const char* text)      { drawPlain(TextRole::Muted, text); }

void Hint(const char* text) {
    TextIn(TextRole::Muted, theme::TextMuted, text, true);
}

void Bullet(const char* text) {
    ImGui::Bullet();
    TextIn(TextRole::Body, theme::TextPrimary, text);
}

void TextIn(TextRole role, ImVec4 colour, const char* text, bool wrapped) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    if (wrapped) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
    } else {
        ImGui::TextUnformatted(text);
    }
    ImGui::PopStyleColor();
    if (style.font) ImGui::PopFont();
}

namespace {

constexpr const char* kEllipsis = "\xE2\x80\xA6";   // U+2026

// Draws wrapped lines `pitch` apart from the cursor and reserves the space.
// The font must already be pushed.
float drawLines(const char* text, ImU32 colour, float wrapWidth, float pitch) {
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    const float scale = size / font->FontSize;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    const char* end = text + std::strlen(text);
    const char* line = text;
    float y = origin.y;
    float widest = 0.0f;
    int lines = 0;
    while (line < end) {
        const char* cut = font->CalcWordWrapPositionA(scale, line, end, wrapWidth);
        if (cut == line) ++cut;   // a word wider than the wrap width still takes a line
        const char* lineEnd = cut;
        // A newline ends the line and is not drawn
        for (const char* c = line; c < cut; ++c) {
            if (*c == '\n') { lineEnd = c; cut = c + 1; break; }
        }
        draw->AddText(font, size, ImVec2(origin.x, y), colour, line, lineEnd);
        widest = std::max(widest, font->CalcTextSizeA(size, FLT_MAX, 0.0f, line, lineEnd).x);
        ++lines;
        y += pitch;
        // Spaces at the start of the next line are skipped, as ImGui does
        line = cut;
        while (line < end && (*line == ' ' || *line == '\t')) ++line;
    }
    // The last line is a font line tall, not a full pitch
    const float height = lines > 0 ? (lines - 1) * pitch + size : 0.0f;
    ImGui::Dummy(ImVec2(widest, height));
    return height;
}

// Height of wrapped text whose lines are `pitch` apart, in the current font
float linesHeight(const char* text, float wrapWidth, float pitch) {
    const float size = ImGui::GetFontSize();
    const float h = ImGui::CalcTextSize(text, nullptr, false, wrapWidth).y;
    const int lines = std::max(1, static_cast<int>(std::lround(h / size)));
    return (lines - 1) * pitch + size;
}

}  // namespace

float Paragraph(TextRole role, const char* text, float wrapWidth, float lineHeight) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    const float height = drawLines(text, ImGui::GetColorU32(style.colour), wrapWidth, lineHeight);
    if (style.font) ImGui::PopFont();
    return height;
}

float Paragraph(TextRole role, const char* text, float wrapWidth, float lineHeight, ImVec4 colour) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    const float height = drawLines(text, ImGui::GetColorU32(colour), wrapWidth, lineHeight);
    if (style.font) ImGui::PopFont();
    return height;
}

float WrappedHeight(TextRole role, const char* text, float wrapWidth, float lineHeight) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    const float h = linesHeight(text, wrapWidth, lineHeight);
    if (style.font) ImGui::PopFont();
    return h;
}

float LineHeight(TextRole role) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    const float h = ImGui::GetFontSize();
    if (style.font) ImGui::PopFont();
    return h;
}

float TextWidth(TextRole role, const char* text) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    const float w = ImGui::CalcTextSize(text, nullptr, true).x;
    if (style.font) ImGui::PopFont();
    return w;
}

void TextAt(ImVec2 pos, TextRole role, const char* text, float maxWidth) {
    TextAt(pos, role, text, maxWidth, styleFor(role).colour);
}

void TextAt(ImVec2 pos, TextRole role, const char* text, float maxWidth, ImVec4 colour) {
    TextOn(ImGui::GetWindowDrawList(), pos, role, text, maxWidth, colour);
}

float LinesOn(ImDrawList* draw, ImVec2 pos, TextRole role, const char* text, float width, ImVec4 colour) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    if (draw) draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, ImGui::GetColorU32(colour), text, nullptr, width);
    const float height = ImGui::CalcTextSize(text, nullptr, false, width).y;
    if (style.font) ImGui::PopFont();
    return height;
}

void TextOn(ImDrawList* draw, ImVec2 pos, TextRole role, const char* text, float maxWidth, ImVec4 colour) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    const ImU32 c = ImGui::GetColorU32(colour);
    const char* cut = maxWidth > 0.0f ? EllipsisCut(text, maxWidth, nullptr) : nullptr;
    if (!cut) {
        draw->AddText(pos, c, text);
    } else {
        draw->AddText(pos, c, text, cut);
        draw->AddText(ImVec2(pos.x + ImGui::CalcTextSize(text, cut).x, pos.y), c, kEllipsis);
    }
    if (style.font) ImGui::PopFont();
}

const char* EllipsisCut(const char* text, float maxWidth, float* keptWidth) {
    const float full = ImGui::CalcTextSize(text).x;
    if (full <= maxWidth) {
        if (keptWidth) *keptWidth = full;
        return nullptr;
    }
    const float ellipsis = ImGui::CalcTextSize(kEllipsis).x;
    // Forward one UTF-8 character at a time until the next would not fit
    const char* end = text;
    float width = 0.0f;
    while (*end) {
        const char* next = end + 1;
        while (*next && (static_cast<unsigned char>(*next) & 0xC0) == 0x80) ++next;
        const float w = ImGui::CalcTextSize(text, next).x;
        if (w + ellipsis > maxWidth) break;
        width = w;
        end = next;
    }
    if (keptWidth) *keptWidth = width + ellipsis;
    return end;
}

void TextEllipsis(TextRole role, const char* text, float maxWidth) {
    const RoleStyle style = styleFor(role);
    if (style.font) ImGui::PushFont(style.font);
    float width = 0.0f;
    const char* cut = EllipsisCut(text, maxWidth, &width);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 colour = ImGui::GetColorU32(style.colour);
    if (!cut) {
        draw->AddText(pos, colour, text);
    } else {
        draw->AddText(pos, colour, text, cut);
        const float kept = ImGui::CalcTextSize(text, cut).x;
        draw->AddText(ImVec2(pos.x + kept, pos.y), colour, kEllipsis);
    }
    ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight()));
    if (style.font) ImGui::PopFont();
    if (cut && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", text);
    }
}

}  // namespace awlui

#include "AwlUI/Fields.h"

#include "AwlUI/Format.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

namespace awlui {

namespace T = theme;

namespace {

ImU32 U32(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

constexpr float kRadius = 4.0f;

// A plain InputText dressed as a field: Surface2 well, a border for its state
bool fieldInput(const char* id, char* buf, size_t size, const char* hint, float width, bool mono, bool error,
                ImGuiInputTextFlags flags, bool* active) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = 26.0f * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const theme::FontSet& fonts = theme::fonts();
    ImFont* font = mono && fonts.mono ? fonts.mono : nullptr;
    if (font) ImGui::PushFont(font);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, T::Surface2);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, T::Surface2);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, T::Surface2);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, T::TextMuted);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, kRadius * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, (height - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::SetNextItemWidth(width);
    const bool entered = ImGui::InputTextWithHint(id, hint, buf, size, flags | ImGuiInputTextFlags_EnterReturnsTrue);
    const bool isActive = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);
    if (font) ImGui::PopFont();
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(hint ? hint : id);
#endif
    const ImVec4 border = error ? T::Danger : isActive ? T::Accent : hovered ? T::BorderStrong : T::BorderSubtle;
    ImGui::GetWindowDrawList()->AddRect(min, ImVec2(min.x + width, min.y + height), U32(border), kRadius * s);
    if (active) *active = isActive;
    return entered;
}

}  // namespace

bool InlineField(const char* id, char* buf, size_t size, const char* hint, float width, bool mono, bool error) {
    return fieldInput(id, buf, size, hint, width, mono, error, ImGuiInputTextFlags_None, nullptr);
}

bool LabelField(const char* id, char* buf, size_t size, const char* placeholder, float width, bool rowHovered) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID editingKey = ImGui::GetID("##editing");
    const ImGuiID draftKey = ImGui::GetID("##draft");
    bool kept = false;
    if (storage->GetBool(editingKey, false)) {
        // The draft lives in ImGui's buffer while editing; Esc drops it
        static char draft[128];
        if (storage->GetBool(draftKey, false)) {
            std::snprintf(draft, sizeof(draft), "%s", buf);
            storage->SetBool(draftKey, false);
            ImGui::SetKeyboardFocusHere();
        }
        bool active = false;
        const bool entered = fieldInput("##label", draft, std::min(size, sizeof(draft)), placeholder, width + 40.0f * s,
                                        false, false, ImGuiInputTextFlags_AutoSelectAll, &active);
        if (entered) {
            std::snprintf(buf, size, "%s", draft);
            kept = true;
            storage->SetBool(editingKey, false);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape) || (!active && !ImGui::IsItemActivated() &&
                                                            ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                                                            !ImGui::IsItemHovered())) {
            storage->SetBool(editingKey, false);
        }
    } else {
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const char* shown = buf[0] ? buf : placeholder;
        const float textW = TextWidth(TextRole::Subheading, shown);
        const float height = 26.0f * s;
        if (ImGui::InvisibleButton("##label", ImVec2(std::max(std::min(textW, width), 1.0f), height))) {
            storage->SetBool(editingKey, true);
            storage->SetBool(draftKey, true);
        }
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(shown);
#endif
        const float y = min.y + (height - LineHeight(TextRole::Subheading)) * 0.5f;
        TextAt(ImVec2(min.x, y), TextRole::Subheading, shown, width);
        if (rowHovered || ImGui::IsItemHovered()) {
            // Dotted underline: it can be edited
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float lineY = y + LineHeight(TextRole::Subheading) + 1.0f * s;
            for (float x = min.x; x < min.x + std::min(textW, width); x += 3.0f * s) {
                draw->AddRectFilled(ImVec2(x, lineY), ImVec2(x + 1.0f * s, lineY + 1.0f * s), U32(T::TextMuted));
            }
        }
    }
    ImGui::PopID();
    return kept;
}

bool SecondsField(const char* id, int32_t* ms, int32_t minMs, int32_t maxMs, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float height = 24.0f * s;
    const ImVec2 max(min.x + width, min.y + height);
    ImGui::InvisibleButton("##seconds", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool focused = ImGui::IsItemFocused();
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID startKey = ImGui::GetID("##start");
    int32_t value = *ms;
    if (ImGui::IsItemActivated()) storage->SetInt(startKey, value);
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        // 0.1s for every 4px dragged
        const float dx = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x;
        value = storage->GetInt(startKey, value) + static_cast<int32_t>(std::lround(dx / (4.0f * s))) * 100;
    }
    if (focused || active) {
        const int32_t step = ImGui::GetIO().KeyShift ? 5000 : 500;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) value -= step;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) value += step;
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) value = 0;
    }
    if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    value = std::clamp(value, minMs, maxMs);
    const bool changed = value != *ms;
    *ms = value;

    char text[24];
    std::snprintf(text, sizeof(text), "%s%.1fs", value < 0 ? "-" : "+", std::abs(value) / 1000.0);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(text);
#endif
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(T::Surface1), kRadius * s);
    const ImVec4 border = focused || active ? T::Accent : hovered ? T::BorderStrong : T::BorderSubtle;
    draw->AddRect(min, max, U32(border), kRadius * s);
    const float textW = TextWidth(TextRole::Number, text);
    TextAt(ImVec2(max.x - 8.0f * s - textW, min.y + (height - LineHeight(TextRole::Number)) * 0.5f), TextRole::Number,
           text, 0.0f, value == 0 ? T::TextMuted : T::TextPrimary);
    ImGui::PopID();
    return changed;
}

bool WeightCell(const char* id, float* weight, float width, bool rowHovered, bool enabled) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float height = 24.0f * s;
    const float valueW = 44.0f * s;
    const float trackW = std::max(width - valueW - 8.0f * s, 20.0f * s);
    ImGui::BeginDisabled(!enabled);
    ImGui::InvisibleButton("##weight", ImVec2(width, height));
    ImGui::EndDisabled();
    const bool hovered = enabled && ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool focused = ImGui::IsItemFocused();
    float value = std::clamp(*weight, 0.0f, 1.0f);
    if (active) {
        const float mouseX = ImGui::GetIO().MousePos.x;
        if (mouseX <= min.x + trackW + 6.0f * s) {
            const float t = std::clamp((mouseX - min.x) / trackW, 0.0f, 1.0f);
            value = std::round(t * 20.0f) / 20.0f;
        }
    }
    if (focused && enabled) {
        const float step = ImGui::GetIO().KeyShift ? 0.25f : 0.05f;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) value -= step;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) value += step;
        if (ImGui::IsKeyPressed(ImGuiKey_0) || ImGui::IsKeyPressed(ImGuiKey_Keypad0)) value = 0.0f;
        if (ImGui::IsKeyPressed(ImGuiKey_Delete)) value = 1.0f;
        value = std::clamp(std::round(value * 20.0f) / 20.0f, 0.0f, 1.0f);
    }
    const bool changed = std::abs(value - *weight) > 0.0001f;
    *weight = value;

    char text[16];
    std::snprintf(text, sizeof(text), "%d%%", static_cast<int>(std::lround(value * 100.0f)));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(text);
#endif
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float midY = min.y + height * 0.5f;
    const bool full = value >= 0.9995f;
    const ImVec4 fill = !enabled ? T::TextDisabled : full ? T::TextMuted : T::TextPrimary;
    draw->AddRectFilled(ImVec2(min.x, midY - 2.0f * s), ImVec2(min.x + trackW, midY + 2.0f * s), U32(T::Surface3),
                        2.0f * s);
    draw->AddRectFilled(ImVec2(min.x, midY - 2.0f * s), ImVec2(min.x + trackW * value, midY + 2.0f * s), U32(fill),
                        2.0f * s);
    for (int q = 1; q <= 3; ++q) {
        const float x = min.x + trackW * 0.25f * q;
        draw->AddRectFilled(ImVec2(x, midY + 3.0f * s), ImVec2(x + 1.0f, midY + 6.0f * s), U32(T::BorderStrong));
    }
    if (enabled && (rowHovered || hovered || active || focused)) {
        const ImVec2 grab(min.x + trackW * value, midY);
        draw->AddCircleFilled(grab, 6.0f * s, U32(T::TextPrimary));
        if (focused) draw->AddCircle(grab, 8.0f * s, U32(T::Accent), 0, 2.0f * s);
    }
    const float textW = TextWidth(TextRole::Number, text);
    TextAt(ImVec2(min.x + width - textW, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number, text, 0.0f,
           !enabled ? T::TextDisabled : full ? T::TextMuted : T::TextPrimary);
    ImGui::PopID();
    return changed;
}

// --- Number fields ---------------------------------------------------------------

namespace {

// The text of the number field being typed in; one at a time
char gNumberDraft[32];
ImGuiID gNumberOwner = 0;
bool gNumberStart = false;
// The field to give the keys back to once typing in it ends with Enter or Esc
ImGuiID gNumberRefocus = 0;

std::string numberText(int32_t value, const NumberSpec& spec) {
    if (spec.clock) return spec.tenths ? format::formatClockTenths(value) : format::formatClock(value);
    if (spec.tenths) {
        const int32_t size = std::abs(value);
        return (value < 0 ? "-" : "") + std::to_string(size / 10) + "." + std::to_string(size % 10);
    }
    return std::to_string(value);
}

// "3.5", "3,5" or "1:04.5", in units of which one has `perUnit`; seconds go before the point, minutes before the colon
bool parseDecimal(const char* text, bool clock, int perUnit, int32_t* out) {
    const char* p = text;
    while (*p == ' ') ++p;
    const bool below = *p == '-';
    if (below) ++p;
    double value = 0;
    int digits = 0;
    bool colon = false;
    for (;; ++p) {
        if (*p >= '0' && *p <= '9' && digits < 8) {
            value = value * 10 + (*p - '0');
            ++digits;
        } else if (*p == ':' && clock && !colon && digits > 0) {
            // What came before it was minutes
            const char* rest = p + 1;
            double seconds = 0;
            int more = 0;
            for (; *rest >= '0' && *rest <= '9' && more < 3; ++rest, ++more) seconds = seconds * 10 + (*rest - '0');
            if (more == 0 || seconds >= 60) return false;
            value = value * 60 + seconds;
            colon = true;
            p = rest;
            break;
        } else {
            break;
        }
    }
    if (*p == '.' || *p == ',') {
        ++p;
        for (double part = 0.1; *p >= '0' && *p <= '9'; ++p, part /= 10, ++digits) value += (*p - '0') * part;
    }
    while (*p == ' ') ++p;
    if (*p != '\0' || digits == 0 || value > 1e6) return false;
    *out = static_cast<int32_t>(std::lround(value * 10)) * (perUnit / 10) * (below ? -1 : 1);
    return true;
}

// The typed text as a value in range, or false
bool parseNumber(const char* text, const NumberSpec& spec, int32_t* out) {
    int32_t parsed = 0;
    if (spec.tenths) {
        if (!parseDecimal(text, spec.clock, spec.clock ? 1000 : 10, &parsed)) return false;
    } else if (spec.clock) {
        if (!format::parseClock(text, &parsed)) return false;
    } else {
        const char* p = text;
        while (*p == ' ') ++p;
        char* end = nullptr;
        const long long whole = std::strtoll(p, &end, 10);
        if (end == p) return false;
        while (*end == ' ') ++end;
        if (*end != '\0' || whole < INT32_MIN || whole > INT32_MAX) return false;
        parsed = static_cast<int32_t>(whole);
    }
    if (parsed < spec.lo || parsed > spec.hi) return false;
    *out = parsed;
    return true;
}

// A minus or a plus at one end of the field
bool numberStepCell(const char* id, ImVec2 min, float width, float height, bool plus, bool enabled) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::SetCursorScreenPos(min);
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, height), ImGuiButtonFlags_PressedOnClick);
    ImGui::EndDisabled();
    ImGui::PopItemFlag();
    const bool hovered = enabled && ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered) {
        draw->AddRectFilled(ImVec2(min.x + 2.0f * s, min.y + 2.0f * s),
                            ImVec2(min.x + width - 2.0f * s, min.y + height - 2.0f * s), U32(T::Surface3), kRadius * s);
    }
    const ImU32 colour = U32(!enabled ? T::TextDisabled : hovered ? T::TextPrimary : T::TextSecondary);
    const ImVec2 c(min.x + width * 0.5f, min.y + height * 0.5f);
    const float arm = 4.0f * s;
    draw->AddLine(ImVec2(c.x - arm, c.y), ImVec2(c.x + arm, c.y), colour, 1.5f * s);
    if (plus) draw->AddLine(ImVec2(c.x, c.y - arm), ImVec2(c.x, c.y + arm), colour, 1.5f * s);
    return pressed && enabled;
}

}  // namespace

bool NumberField(const char* id, int32_t* value, const NumberSpec& spec, float width) {
    if (!value) return false;
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const float h = T::ControlHeight * s;
    const float cell = 20.0f * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + h);
    const int32_t step = spec.clock ? (spec.tenths ? 500 : 1000) : std::max(spec.step, 1);
    const int32_t bigStep = step * 10;
    // One beyond the limits stays as it is until somebody changes it
    int32_t v = std::clamp(*value, spec.lo, spec.hi);
    const int32_t before = v;
    const auto stepBy = [&](int32_t from, int32_t delta) {
        const long long next = static_cast<long long>(from) + delta;
        return static_cast<int32_t>(std::clamp<long long>(next, spec.lo, spec.hi));
    };
    const float textMinX = min.x + cell;
    const float textW = std::max(width - cell * 2.0f, 1.0f);
    const ImGuiID fieldId = ImGui::GetID("##number_edit");

    // The well first, its edge from the draft as it stands
    ImDrawList* draw = ImGui::GetWindowDrawList();
    {
        int32_t unused = 0;
        const bool typing = gNumberOwner == fieldId;
        const bool bad = typing && !parseNumber(gNumberDraft, spec, &unused);
        const bool editing = typing && ImGui::GetActiveID() == fieldId;
        const bool hovered = ImGui::IsMouseHoveringRect(min, max) && ImGui::IsWindowHovered();
        draw->AddRectFilled(min, max, U32(T::Surface2), kRadius * s);
        const ImVec4 border = bad ? T::Danger : editing ? T::Accent : hovered ? T::BorderStrong : T::BorderSubtle;
        draw->AddRect(min, max, U32(border), kRadius * s);
    }

    if (gNumberOwner == fieldId) {
        // Typing: the field holds the draft until Enter or leaving it
        ImGui::SetCursorScreenPos(ImVec2(textMinX, min.y));
        if (gNumberStart) {
            ImGui::SetKeyboardFocusHere();
            gNumberStart = false;
        }
        const theme::FontSet& fonts = theme::fonts();
        if (fonts.mono) ImGui::PushFont(fonts.mono);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f * s, (h - ImGui::GetTextLineHeight()) * 0.5f));
        ImGui::SetNextItemWidth(textW);
        const bool entered = ImGui::InputText("##number_edit", gNumberDraft, sizeof(gNumberDraft),
                                              ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        if (fonts.mono) ImGui::PopFont();
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(gNumberDraft);
#endif
        const bool active = ImGui::IsItemActive();
        int32_t typed = 0;
        const bool valid = parseNumber(gNumberDraft, spec, &typed);
        if (active) {
            int32_t delta = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) delta = ImGui::GetIO().KeyShift ? bigStep : step;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) delta = ImGui::GetIO().KeyShift ? -bigStep : -step;
            if (delta != 0) {
                v = stepBy(valid ? typed : v, delta);
                std::snprintf(gNumberDraft, sizeof(gNumberDraft), "%s", numberText(v, spec).c_str());
                if (ImGuiInputTextState* state = ImGui::GetInputTextState(ImGui::GetItemID())) {
                    state->ReloadUserBufAndSelectAll();
                }
            }
        }
        // Done with the keys, the keys stay on the field
        const bool byKeys = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || entered;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && (active || ImGui::IsItemDeactivated())) {
            gNumberOwner = 0;
        } else if (entered || ImGui::IsItemDeactivated()) {
            if (valid) v = typed;
            gNumberOwner = 0;
        }
        if (gNumberOwner == 0 && byKeys) gNumberRefocus = fieldId;
    } else {
        // The number as text, centred; a click or Enter starts typing
        ImGui::SetCursorScreenPos(ImVec2(textMinX, min.y));
        if (gNumberRefocus == fieldId) {
            ImGui::SetFocusID(ImGui::GetID("##number"), ImGui::GetCurrentWindow());
            gNumberRefocus = 0;
        }
        const bool pressed = ImGui::InvisibleButton("##number", ImVec2(textW, h), ImGuiButtonFlags_EnableNav);
        const std::string shown = numberText(v, spec);
        const char* text = v == 0 && spec.zeroLabel ? spec.zeroLabel : shown.c_str();
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(text);
#endif
        static const ImGuiKey kKeys[] = {ImGuiKey_UpArrow, ImGuiKey_DownArrow};
        const bool focused = ImGui::IsItemFocused();
        if (focused) {
            for (ImGuiKey key : kKeys) ImGui::SetKeyOwner(key, ImGui::GetItemID());
            int32_t delta = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) delta = ImGui::GetIO().KeyShift ? bigStep : step;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) delta = ImGui::GetIO().KeyShift ? -bigStep : -step;
            v = stepBy(v, delta);
        }
        if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f) {
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
            v = stepBy(v, ImGui::GetIO().MouseWheel > 0.0f ? step : -step);
        }
        if (pressed) {
            std::snprintf(gNumberDraft, sizeof(gNumberDraft), "%s", shown.c_str());
            gNumberOwner = fieldId;
            gNumberStart = true;
        }
        const bool isZeroLabel = v == 0 && spec.zeroLabel;
        const TextRole role = isZeroLabel ? TextRole::Body : TextRole::Number;
        const float valueW = TextWidth(role, text);
        const float suffixW = spec.suffix && !isZeroLabel ? 4.0f * s + TextWidth(TextRole::Caption, spec.suffix) : 0.0f;
        const float x = textMinX + std::max((textW - valueW - suffixW) * 0.5f, 4.0f * s);
        const float midY = min.y + h * 0.5f;
        TextAt(ImVec2(x, midY - LineHeight(role) * 0.5f), role, text, textW - 8.0f * s,
               isZeroLabel ? T::TextMuted : T::TextPrimary);
        if (suffixW > 0.0f) {
            TextAt(ImVec2(x + valueW + 4.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption,
                   spec.suffix, 0.0f, T::TextMuted);
        }
        if (detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadius * s);
    }

    if (numberStepCell("##minus", min, cell, h, false, v > spec.lo)) v = stepBy(v, -step);
    if (numberStepCell("##plus", ImVec2(max.x - cell, min.y), cell, h, true, v < spec.hi)) v = stepBy(v, step);

    ImGui::SetCursorScreenPos(min);
    ImGui::Dummy(ImVec2(width, h));
    ImGui::PopID();
    if (v == before) return false;
    *value = v;
    return true;
}

float SegmentedChoiceWidth(const char* const labels[], int count) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float width = 0.0f;
    for (int i = 0; i < count; ++i) width += TextWidth(TextRole::Body, labels[i]) + 24.0f * s;
    return width;
}

bool SegmentedChoice(const char* id, const char* const labels[], int count, int* chosen) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float height = 26.0f * s;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    float x = start.x;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const float w = TextWidth(TextRole::Body, labels[i]) + 24.0f * s;
        const ImVec2 min(x, start.y);
        const ImVec2 max(x + w, start.y + height);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(min);
        if (ImGui::InvisibleButton("##segment", ImVec2(w, height), ImGuiButtonFlags_EnableNav) && *chosen != i) {
            *chosen = i;
            changed = true;
        }
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(labels[i]);
#endif
        const bool on = *chosen == i;
        const bool hovered = ImGui::IsItemHovered();
        if (on || hovered) draw->AddRectFilled(min, max, U32(T::Surface2), kRadius * s);
        if (on) draw->AddRect(min, max, U32(T::BorderStrong), kRadius * s);
        if (detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadius * s);
        TextAt(ImVec2(min.x + 12.0f * s, min.y + (height - LineHeight(TextRole::Body)) * 0.5f), TextRole::Body,
               labels[i], 0.0f, on ? T::TextPrimary : T::TextSecondary);
        ImGui::PopID();
        x += w;
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(x - start.x, height));
    ImGui::PopID();
    return changed;
}

}  // namespace awlui

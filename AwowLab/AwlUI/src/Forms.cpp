#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"

#include <imgui_internal.h>
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// The pieces forms are made of: one-line sliders, form rows, file rows,
// sentences with controls in them, rows of buttons, radio lists and tag lists.
namespace awlui {

namespace T = theme;

namespace {

ImU32 formColour(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

// --- Sliders -------------------------------------------------------------------

constexpr float kSliderTrack = 4.0f;
constexpr float kSliderGrab = 7.0f;
constexpr float kSliderMinTrack = 40.0f;

std::string sliderText(const SliderSpec& spec, float value) {
    char text[64];
    std::snprintf(text, sizeof(text), spec.fmt ? spec.fmt : "%.1f", value);
    return text;
}

float sliderStep(const SliderSpec& spec, bool whole) {
    float step = spec.step > 0.0f ? spec.step : (spec.hi - spec.lo) / 100.0f;
    if (whole) step = std::max(1.0f, std::round(step));
    return step > 0.0f ? step : 1.0f;
}

float snapTo(float value, float lo, float step) {
    return lo + std::round((value - lo) / step) * step;
}

// The draft of a typed slider value; only one is typed into at a time
char gSliderDraft[32];

bool formSlider(const char* id, float* v, const SliderSpec& spec, bool whole) {
    const float s = Scale();
    const float lo = std::min(spec.lo, spec.hi);
    const float hi = std::max(spec.lo, spec.hi);
    const float valueW = SliderValueWidth(spec);
    const float total = spec.width > 0.0f ? spec.width : ImGui::GetContentRegionAvail().x;
    const float trackW = std::max(total - valueW - T::SpaceS * s, kSliderMinTrack * s);
    const float h = T::ControlHeight * s;
    const float grabR = kSliderGrab * s;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float before = *v;
    float value = std::clamp(*v, lo, hi);

    ImGui::PushID(id);
    ImGui::InvisibleButton("##track", ImVec2(trackW, h), ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(id);
#endif
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const bool focused = ImGui::IsItemFocused();
    const bool showFocus = detail::ItemShowsFocus();
    static const ImGuiKey kKeys[] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_Home, ImGuiKey_End,
                                     ImGuiKey_Delete};
    detail::ClaimKeys(kKeys, 5);
    const float x0 = pos.x + grabR;
    const float x1 = pos.x + trackW - grabR;
    const float step = sliderStep(spec, whole);
    // Only a mouse press drags; Enter or Space on the track leaves the value alone
    const bool byMouse = ImGui::GetCurrentContext()->ActiveIdSource == ImGuiInputSource_Mouse;
    if (held && byMouse && x1 > x0) {
        const float t = std::clamp((ImGui::GetIO().MousePos.x - x0) / (x1 - x0), 0.0f, 1.0f);
        value = lo + t * (hi - lo);
        if (whole || spec.step > 0.0f) value = snapTo(value, lo, step);
    }
    if (focused) {
        const float stride = step * (ImGui::GetIO().KeyShift ? 10.0f : 1.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) value = snapTo(value - stride, lo, step);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) value = snapTo(value + stride, lo, step);
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) value = lo;
        if (ImGui::IsKeyPressed(ImGuiKey_End, false)) value = hi;
        if (spec.resetTo && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) value = *spec.resetTo;
    }
    value = std::clamp(value, lo, hi);
    if (whole) value = std::round(value);
    if (spec.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ShowTooltip(spec.tooltip);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float midY = pos.y + h * 0.5f;
    const float t = hi > lo ? (value - lo) / (hi - lo) : 0.0f;
    const float grabX = x0 + (x1 - x0) * t;
    const float track = kSliderTrack * s;
    draw->AddRectFilled(ImVec2(x0, midY - track * 0.5f), ImVec2(x1, midY + track * 0.5f), formColour(T::Surface2),
                        track * 0.5f);
    if (grabX > x0) {
        draw->AddRectFilled(ImVec2(x0, midY - track * 0.5f), ImVec2(grabX, midY + track * 0.5f),
                            formColour(T::ControlOn), track * 0.5f);
    }
    const float r = (hovered || held) ? grabR + 1.0f * s : grabR;
    draw->AddCircleFilled(ImVec2(grabX, midY), r, formColour(T::TextPrimary));
    draw->AddCircle(ImVec2(grabX, midY), r, formColour(T::BorderStrong), 0, 1.5f * s);
    if (showFocus) detail::FocusRing(pos, ImVec2(pos.x + trackW, pos.y + h), T::RadiusControl * s);

    // The value at the right; a double-click types one in
    const ImVec2 valueMin(pos.x + trackW + T::SpaceS * s, pos.y);
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID typingKey = ImGui::GetID("##typing");
    const bool typing = storage->GetBool(typingKey, false);
    if (typing) {
        ImGui::SetCursorScreenPos(ImVec2(valueMin.x, pos.y + (h - 26.0f * s) * 0.5f));
        if (storage->GetBool(ImGui::GetID("##typing_start"), false)) {
            storage->SetBool(ImGui::GetID("##typing_start"), false);
            ImGui::SetKeyboardFocusHere();
        }
        const bool entered = InlineField("##typed", gSliderDraft, sizeof(gSliderDraft), nullptr, valueW, true);
        const bool active = ImGui::IsItemActive();
        if (entered) {
            char* end = nullptr;
            const float typed = std::strtof(gSliderDraft, &end);
            if (end != gSliderDraft) {
                value = std::clamp(typed, lo, hi);
                if (whole) value = std::round(value);
            }
            storage->SetBool(typingKey, false);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                   (!active && !ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
            storage->SetBool(typingKey, false);
        }
    } else {
        ImGui::SetCursorScreenPos(valueMin);
        ImGui::InvisibleButton("##value", ImVec2(valueW, h));
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            std::snprintf(gSliderDraft, sizeof(gSliderDraft), whole ? "%.0f" : "%g", value);
            storage->SetBool(typingKey, true);
            storage->SetBool(ImGui::GetID("##typing_start"), true);
        }
        if (spec.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ShowTooltip(spec.tooltip);
        const std::string text = sliderText(spec, value);
        const float w = TextWidth(TextRole::NumberSmall, text.c_str());
        TextAt(ImVec2(valueMin.x + valueW - w, midY - LineHeight(TextRole::NumberSmall) * 0.5f),
               TextRole::NumberSmall, text.c_str(), 0.0f, T::TextSecondary);
    }

    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(trackW + T::SpaceS * s + valueW, h));
    ImGui::PopID();
    *v = value;
    return value != before;
}

}  // namespace

float SliderValueWidth(const SliderSpec& spec) {
    const float a = TextWidth(TextRole::NumberSmall, sliderText(spec, spec.lo).c_str());
    const float b = TextWidth(TextRole::NumberSmall, sliderText(spec, spec.hi).c_str());
    return std::ceil(std::max(a, b));
}

bool SliderFloat(const char* id, float* v, const SliderSpec& spec) {
    if (!v) return false;
    return formSlider(id, v, spec, false);
}

bool SliderInt(const char* id, int* v, const SliderSpec& spec) {
    if (!v) return false;
    float value = static_cast<float>(*v);
    formSlider(id, &value, spec, true);
    const int whole = static_cast<int>(std::lround(value));
    const bool changed = whole != *v;
    *v = whole;
    return changed;
}

// --- Form rows -----------------------------------------------------------------

namespace {

constexpr float kFormIndentStep = 24.0f;
constexpr float kHelpMark = 16.0f;

// A row whose control is being drawn, between BeginRowValue and EndRowValue
struct OpenRowValue {
    FormRowFrame row;
    ImVec2 after;
};
std::vector<OpenRowValue> gOpenRowValues;

// The revert links clicked, reported by the row on the next frame, and the
// rows whose control had the keys last frame (they keep the link showing)
std::unordered_map<ImGuiID, int> gRowReverted;
std::unordered_map<ImGuiID, int> gRowFocused;

}  // namespace

FormRowFrame FormRow(const FormRowSpec& row, float width) {
    const float s = Scale();
    FormRowFrame frame;
    const char* label = row.label ? row.label : "";
    const ImVec2 min = ImGui::GetCursorScreenPos();
    frame.id = ImGui::GetID(row.label ? row.label : "##form_row");
    const float labelW = row.labelWidth > 0.0f ? row.labelWidth : T::FormLabelWidth * s;
    const float indent = static_cast<float>(std::max(row.indent, 0)) * kFormIndentStep * s;
    const float baseH = row.height > 0.0f ? row.height : T::FormRowHeight * s;
    const float controlH = T::ControlHeight * s;
    const bool offerRevert = row.sourceIsUser && row.revertLabel && row.revertLabel[0];
    const float linkRoom =
        offerRevert ? ButtonWidth(row.revertLabel, ButtonSize::Md, false, false, ButtonVariant::Link) + 12.0f * s : 0.0f;
    frame.value = ImVec2(min.x + indent + labelW, min.y + baseH * 0.5f);
    frame.valueWidth = std::max(min.x + width - frame.value.x - linkRoom, 1.0f);
    frame.revertLabel = offerRevert ? row.revertLabel : nullptr;

    const char* note = row.error && row.error[0] ? row.error : (row.hint && row.hint[0] ? row.hint : nullptr);
    const float noteWidth = std::max(min.x + width - frame.value.x, 1.0f);
    const float noteH = note ? T::SpaceXS * s + WrappedHeight(TextRole::Caption, note, noteWidth,
                                                               LineHeight(TextRole::Caption))
                             : 0.0f;
    const float height = baseH + noteH;
    frame.min = min;
    frame.max = ImVec2(min.x + width, min.y + height);
    frame.hovered = ImGui::IsMouseHoveringRect(frame.min, frame.max) && ImGui::IsWindowHovered();
    const int frameNo = ImGui::GetFrameCount();
    const auto reverted = gRowReverted.find(frame.id);
    if (reverted != gRowReverted.end()) {
        frame.reverted = offerRevert && reverted->second >= frameNo - 1;
        gRowReverted.erase(reverted);
    }

    // The label, then the (?) and the source tag after it
    const float midY = frame.value.y;
    const float x = min.x + indent;
    const float helpW = row.help ? (kHelpMark + 6.0f) * s : 0.0f;
    const float tagW = row.source && row.source[0] ? TextWidth(TextRole::Caption, row.source) + 14.0f * s : 0.0f;
    const float labelRoom = std::max(labelW - 12.0f * s - helpW - tagW, 20.0f * s);
    const float labelTop = midY - LineHeight(TextRole::Body) * 0.5f;
    TextAt(ImVec2(x, labelTop), TextRole::Body, label, labelRoom, row.enabled ? T::TextSecondary : T::TextDisabled);
    // A label cut short shows whole on hover
    if (TextWidth(TextRole::Body, label) > labelRoom &&
        ImGui::IsMouseHoveringRect(ImVec2(x, labelTop), ImVec2(x + labelRoom, labelTop + LineHeight(TextRole::Body))) &&
        ImGui::IsWindowHovered()) {
        ShowTooltip(label);
    }
    float after = x + std::min(TextWidth(TextRole::Body, label), labelRoom) + 6.0f * s;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (row.help) {
        const float mark = kHelpMark * s;
        const ImVec2 markMin(after, midY - mark * 0.5f);
        ImGui::SetCursorScreenPos(markMin);
        ImGui::PushOverrideID(frame.id);
        ImGui::InvisibleButton("##help", ImVec2(mark, mark));
        ImGui::PopID();
        const bool hovered = ImGui::IsItemHovered();
        const ImVec4 colour = hovered ? T::TextPrimary : T::TextMuted;
        draw->AddCircle(ImVec2(markMin.x + mark * 0.5f, midY), mark * 0.5f - 0.5f * s, formColour(colour), 0,
                        1.2f * s);
        const float qW = TextWidth(TextRole::Caption, "?");
        TextAt(ImVec2(markMin.x + (mark - qW) * 0.5f, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption,
               "?", 0.0f, colour);
        if (hovered) ShowTooltip(row.help);
        after += mark + 6.0f * s;
    }
    if (row.source && row.source[0]) {
        const float w = TextWidth(TextRole::Caption, row.source) + 8.0f * s;
        const float h = LineHeight(TextRole::Caption) + 4.0f * s;
        const ImVec2 tagMin(after, midY - h * 0.5f);
        if (row.sourceIsUser) {
            draw->AddRectFilled(tagMin, ImVec2(tagMin.x + w, tagMin.y + h), formColour(T::Surface3),
                                T::RadiusControl * s);
        }
        TextAt(ImVec2(tagMin.x + 4.0f * s, tagMin.y + 2.0f * s), TextRole::Caption, row.source, 0.0f,
               row.sourceIsUser ? T::TextPrimary : T::TextMuted);
    }

    // The hint or the error under the control
    if (note) {
        ImGui::SetCursorScreenPos(ImVec2(frame.value.x, midY + controlH * 0.5f + T::SpaceXS * s));
        Paragraph(TextRole::Caption, note, noteWidth, LineHeight(TextRole::Caption),
                  row.error && row.error[0] ? T::Danger : T::TextMuted);
    }

    draw->AddLine(ImVec2(min.x, frame.max.y - 0.5f), ImVec2(frame.max.x, frame.max.y - 0.5f), formColour(T::Divider));
    ImGui::SetCursorScreenPos(min);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::SetCursorScreenPos(ImVec2(min.x, frame.max.y));
    return frame;
}

void BeginRowValue(const FormRowFrame& row, float controlHeight) {
    const float h = controlHeight > 0.0f ? controlHeight : T::ControlHeight * Scale();
    OpenRowValue open;
    open.row = row;
    open.after = ImGui::GetCursorScreenPos();
    gOpenRowValues.push_back(open);
    ImGui::SetCursorScreenPos(ImVec2(row.value.x, row.value.y - h * 0.5f));
    ImGui::SetNextItemWidth(row.valueWidth);
}

void EndRowValue() {
    IM_ASSERT(!gOpenRowValues.empty());
    if (gOpenRowValues.empty()) return;
    const OpenRowValue open = gOpenRowValues.back();
    gOpenRowValues.pop_back();
    const int frameNo = ImGui::GetFrameCount();
    if (ImGui::IsItemFocused()) gRowFocused[open.row.id] = frameNo;
    if (open.row.revertLabel) {
        const auto focused = gRowFocused.find(open.row.id);
        const bool keyed = focused != gRowFocused.end() && focused->second >= frameNo - 1;
        const float w = ButtonWidth(open.row.revertLabel, ButtonSize::Md, false, false, ButtonVariant::Link);
        const float h = LineHeight(TextRole::Body);
        ImGui::SetCursorScreenPos(ImVec2(open.row.max.x - w, open.row.value.y - h * 0.5f));
        // Always laid out, so it stays in the tab order; drawn while the row
        // is hovered or has the keys
        ImGui::PushOverrideID(open.row.id);
        const bool show = open.row.hovered || keyed;
        if (show) {
            if (Button(open.row.revertLabel, ButtonVariant::Link)) gRowReverted[open.row.id] = frameNo;
            if (ImGui::IsItemFocused()) gRowFocused[open.row.id] = frameNo;
        } else {
            ImGui::Dummy(ImVec2(w, h));
        }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(open.after);
}

// --- File rows -----------------------------------------------------------------

const char* PathTail(const char* path, float maxWidth, bool* cut) {
    if (cut) *cut = false;
    if (!path) return "";
    if (TextWidth(TextRole::Number, path) <= maxWidth) return path;
    if (cut) *cut = true;
    const float ellipsis = TextWidth(TextRole::Number, "\xE2\x80\xA6");
    const char* tail = path;
    while (*tail) {
        if (TextWidth(TextRole::Number, tail) + ellipsis <= maxWidth) return tail;
        ++tail;
        while (*tail && (static_cast<unsigned char>(*tail) & 0xC0) == 0x80) ++tail;
    }
    return tail;
}

bool PathRow(const char* id, const PathRowSpec& row, float width) {
    const float s = Scale();
    const bool hasDetail = row.detail && row.detail[0];
    const float labelW = row.labelWidth > 0.0f ? row.labelWidth : T::FormLabelWidth * s;
    const float height = row.height > 0.0f ? row.height : (T::FormRowHeight + (hasDetail ? 16.0f : 0.0f)) * s;
    const ImVec2 at = FormRow(row.label ? row.label : "", labelW, width, height);
    const ImVec2 back = ImGui::GetCursorScreenPos();
    const float left = at.x - labelW;
    const float buttonW =
        row.buttonLabel ? ButtonWidth(row.buttonLabel, ButtonSize::Md, false, false, row.variant) : 0.0f;
    const float stateW = row.state ? TextWidth(TextRole::Body, row.state) + 16.0f * s : 0.0f;
    const float valueW = std::max(width - labelW - buttonW - stateW - 16.0f * s, 20.0f * s);
    const float lineH = LineHeight(TextRole::Number);
    const float pathY = hasDetail ? at.y - lineH : at.y - lineH * 0.5f;
    ImGui::PushID(id);
    if (row.path && row.path[0]) {
        bool cut = false;
        const char* tail = PathTail(row.path, valueW, &cut);
        if (cut) {
            const float ellipsisW = TextWidth(TextRole::Number, "\xE2\x80\xA6");
            TextAt(ImVec2(at.x, pathY), TextRole::Number, "\xE2\x80\xA6", 0.0f, T::TextMuted);
            TextAt(ImVec2(at.x + ellipsisW, pathY), TextRole::Number, tail, 0.0f, T::TextPrimary);
            if (ImGui::IsMouseHoveringRect(ImVec2(at.x, pathY), ImVec2(at.x + valueW, pathY + lineH)) &&
                ImGui::IsWindowHovered()) {
                ShowTooltip(row.path);
            }
        } else {
            TextAt(ImVec2(at.x, pathY), TextRole::Number, row.path, 0.0f, T::TextPrimary);
        }
    } else if (row.emptyText) {
        TextAt(ImVec2(at.x, at.y - LineHeight(TextRole::Body) * 0.5f - (hasDetail ? lineH * 0.5f : 0.0f)),
               TextRole::Body, row.emptyText, valueW, T::TextMuted);
    }
    if (hasDetail) {
        TextAt(ImVec2(at.x, at.y + 2.0f * s), TextRole::NumberSmall, row.detail, valueW, row.detailColour);
    }
    if (row.state) {
        TextAt(ImVec2(left + width - buttonW - stateW, at.y - LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
               row.state, 0.0f, row.stateColour);
    }
    bool pressed = false;
    if (row.buttonLabel) {
        ImGui::SetCursorScreenPos(ImVec2(left + width - buttonW, at.y - T::ControlHeight * s * 0.5f));
        pressed = Button(row.buttonLabel, row.variant);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(back);
    return pressed;
}

// --- Sentences -----------------------------------------------------------------

namespace {

constexpr float kSentenceLine = 28.0f;

// Places parts one after another, starting a new line when the next one
// would cross the width. Words sit a space apart; a slot sits `gap` from
// whatever is beside it.
struct SentenceFlow {
    float width = 0.0f;
    float space = 0.0f;
    float gap = 0.0f;
    float x = 0.0f;
    int line = 0;
    bool started = false;   // something is on the current line
    bool lastSlot = false;

    detail::SentencePlace place(float w, bool slot, bool tight) {
        float lead = 0.0f;
        if (started) lead = tight ? 2.0f : (slot || lastSlot) ? gap : space;
        if (started && x + lead + w > width) {
            ++line;
            x = 0.0f;
            lead = 0.0f;
        }
        detail::SentencePlace out;
        out.line = line;
        out.x = x + lead;
        x = out.x + w;
        started = true;
        lastSlot = slot;
        return out;
    }
};

struct OpenSentence {
    ImGuiID id = 0;
    ImVec2 origin;
    SentenceFlow flow;
};
std::vector<OpenSentence> gSentences;
std::unordered_map<ImGuiID, float> gSentenceHeights;

}  // namespace

namespace detail {

int LayoutSentence(const float* widths, const bool* slots, int count, float width, float space, float gap,
                   SentencePlace* out) {
    SentenceFlow flow;
    flow.width = width;
    flow.space = space;
    flow.gap = gap;
    for (int i = 0; i < count; ++i) {
        const SentencePlace place = flow.place(widths[i], slots[i], false);
        if (out) out[i] = place;
    }
    return count > 0 ? flow.line + 1 : 0;
}

}  // namespace detail

void BeginSentence(const char* id, float width) {
    const float s = Scale();
    OpenSentence sentence;
    sentence.id = ImGui::GetID(id);
    sentence.origin = ImGui::GetCursorScreenPos();
    sentence.flow.width = width;
    sentence.flow.space = TextWidth(TextRole::Body, " ");
    sentence.flow.gap = 6.0f * s;
    gSentences.push_back(sentence);
    ImGui::PushID(id);
}

void SentenceText(const char* text, TextRole role) {
    IM_ASSERT(!gSentences.empty());
    if (gSentences.empty() || !text) return;
    OpenSentence& sentence = gSentences.back();
    const float s = Scale();
    const float lineH = kSentenceLine * s;
    const char* p = text;
    char word[256];
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        const char* end = p;
        while (*end && *end != ' ') ++end;
        const size_t n = std::min(static_cast<size_t>(end - p), sizeof(word) - 1);
        std::memcpy(word, p, n);
        word[n] = '\0';
        // Punctuation straight after a control keeps close to it
        const bool tight = sentence.flow.lastSlot && std::strchr(",.;:!?)", word[0]) != nullptr;
        const float w = TextWidth(role, word);
        const detail::SentencePlace place = sentence.flow.place(w, false, tight);
        const float top = sentence.origin.y + static_cast<float>(place.line) * lineH;
        TextAt(ImVec2(sentence.origin.x + place.x, top + (lineH - LineHeight(role)) * 0.5f), role, word);
        p = end;
    }
}

void SentenceSlot(float slotWidth, float slotHeight) {
    IM_ASSERT(!gSentences.empty());
    if (gSentences.empty()) return;
    OpenSentence& sentence = gSentences.back();
    const float s = Scale();
    const float lineH = kSentenceLine * s;
    const float h = slotHeight > 0.0f ? slotHeight : T::ControlHeight * s;
    const detail::SentencePlace place = sentence.flow.place(slotWidth, true, false);
    const float top = sentence.origin.y + static_cast<float>(place.line) * lineH;
    ImGui::SetCursorScreenPos(ImVec2(sentence.origin.x + place.x, top + (lineH - h) * 0.5f));
}

void EndSentence() {
    IM_ASSERT(!gSentences.empty());
    if (gSentences.empty()) return;
    const OpenSentence sentence = gSentences.back();
    gSentences.pop_back();
    ImGui::PopID();
    const float height = static_cast<float>(sentence.flow.line + 1) * kSentenceLine * Scale();
    gSentenceHeights[sentence.id] = height;
    ImGui::SetCursorScreenPos(sentence.origin);
    ImGui::Dummy(ImVec2(sentence.flow.width, height));
}

float SentenceHeight(const char* id) {
    const auto found = gSentenceHeights.find(ImGui::GetID(id));
    return found == gSentenceHeights.end() ? kSentenceLine * Scale() : found->second;
}

// --- Buttons -------------------------------------------------------------------

namespace {
constexpr float kDoneSeconds = 2.0f;
}  // namespace

float StripButtonWidth(const StripButton& button) {
    float w = ButtonWidth(button.label ? button.label : "", ButtonSize::Md, false, false, button.variant,
                          button.shortcut);
    if (button.doneLabel) {
        // The check and the done label in a Secondary face
        w = std::max(w, ButtonWidth(button.doneLabel, ButtonSize::Md, true, false, ButtonVariant::Secondary));
    }
    return w;
}

bool StripButtonAt(const char* id, const StripButton& button) {
    const float s = Scale();
    ImGui::PushID(id);
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID doneKey = ImGui::GetID("##done_at");
    const float now = static_cast<float>(ImGui::GetTime());
    const float doneAt = storage->GetFloat(doneKey, -1000.0f);
    const bool done = button.doneLabel && now - doneAt < kDoneSeconds;
    const float w = StripButtonWidth(button);
    const float h = T::ControlHeight * s;
    bool pressed = false;
    ImGui::BeginDisabled(!button.enabled);
    if (done) {
        KeepAnimating();
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + w, min.y + h);
        pressed = ImGui::InvisibleButton("##button", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(button.doneLabel);
#endif
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(min, max, formColour(T::Surface2), T::RadiusControl * s);
        draw->AddRect(min, max, formColour(T::BorderSubtle), T::RadiusControl * s);
        const float icon = 16.0f * s;
        const float labelW = TextWidth(TextRole::Body, button.doneLabel);
        const float x = min.x + (w - icon - 8.0f * s - labelW) * 0.5f;
        const float midY = (min.y + max.y) * 0.5f;
        icons::Check(draw, ImVec2(x, midY - icon * 0.5f), icon, formColour(T::Success));
        TextAt(ImVec2(x + icon + 8.0f * s, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
               button.doneLabel, 0.0f, T::Success);
        if (detail::ItemShowsFocus()) detail::FocusRing(min, max, T::RadiusControl * s);
    } else {
        char label[160];
        std::snprintf(label, sizeof(label), "%s##button", button.label ? button.label : "");
        pressed = Button(label, button.variant, ButtonSize::Md, ImVec2(w, 0.0f), nullptr, false, button.shortcut);
    }
    ImGui::EndDisabled();
    if (button.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip)) {
        ShowTooltip(button.tooltip);
    }
    pressed = pressed && button.enabled;
    if (pressed && button.doneLabel) storage->SetFloat(doneKey, now);
    ImGui::PopID();
    return pressed;
}

float ButtonRowWidth(const StripButton* buttons, int count) {
    const float s = Scale();
    float w = 0.0f;
    for (int i = 0; i < count; ++i) w += StripButtonWidth(buttons[i]) + (i > 0 ? T::SpaceS * s : 0.0f);
    return w;
}

int ButtonRow(const char* id, const StripButton* buttons, int count, float width, int leftCount) {
    if (!buttons || count <= 0) return -1;
    const float s = Scale();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float gap = T::SpaceS * s;
    leftCount = std::clamp(leftCount, 0, count);
    int primary = -1;
    int escape = -1;
    for (int i = 0; i < count; ++i) {
        if (buttons[i].variant == ButtonVariant::Primary) {
            IM_ASSERT(primary < 0 && "a row of buttons has one Primary at most");
            if (primary < 0) primary = i;
        }
        if (buttons[i].shortcut && std::strcmp(buttons[i].shortcut, "Esc") == 0) escape = i;
    }
    ImGui::PushID(id);
    int pressed = -1;
    float x = start.x;
    for (int i = 0; i < leftCount; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(x, start.y));
        ImGui::PushID(i);
        if (StripButtonAt("##row_button", buttons[i])) pressed = i;
        ImGui::PopID();
        x += StripButtonWidth(buttons[i]) + gap;
    }
    x = start.x + width - ButtonRowWidth(buttons + leftCount, count - leftCount);
    for (int i = leftCount; i < count; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(x, start.y));
        ImGui::PushID(i);
        if (StripButtonAt("##row_button", buttons[i])) pressed = i;
        ImGui::PopID();
        x += StripButtonWidth(buttons[i]) + gap;
    }
    ImGui::PopID();
    if (pressed < 0 && primary >= 0 && buttons[primary].enabled && EnterPressed()) pressed = primary;
    if (pressed < 0 && escape >= 0 && buttons[escape].enabled && KeyPressed(ImGuiKey_Escape, false)) pressed = escape;
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, T::ControlHeight * s));
    return pressed;
}

// --- Radio lists -----------------------------------------------------------------

namespace {

constexpr float kRadioRow = 28.0f;
constexpr float kRadioRowTall = 44.0f;
constexpr float kRadioRing = 16.0f;
constexpr float kRadioTextX = 26.0f;

// Whether a row's detail goes under its label instead of after it
bool radioDetailUnder(const RadioItem& item, float width) {
    if (!item.detail || !item.detail[0]) return false;
    const float s = Scale();
    float room = width - kRadioTextX * s;
    if (!item.enabled && item.reason) room -= TextWidth(TextRole::Caption, item.reason) + 16.0f * s;
    return TextWidth(TextRole::Body, item.label ? item.label : "") + 10.0f * s +
               TextWidth(TextRole::Body, item.detail) > room;
}

float radioRowHeight(const RadioItem& item, float width) {
    return (radioDetailUnder(item, width) ? kRadioRowTall : kRadioRow) * Scale();
}

}  // namespace

float RadioListHeight(const RadioItem* items, int count, float width) {
    float h = 0.0f;
    for (int i = 0; i < count; ++i) h += radioRowHeight(items[i], width);
    return h;
}

bool RadioList(const char* id, const RadioItem* items, int count, int* chosen, float width) {
    if (!items || !chosen || count <= 0) return false;
    const float s = Scale();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);

    // The list is one tab stop: the chosen row. The arrows move the choice,
    // and the keys with it.
    ImGuiContext& g = *ImGui::GetCurrentContext();
    int focusedRow = -1;
    if (g.NavWindow == ImGui::GetCurrentWindow()) {
        for (int i = 0; i < count; ++i) {
            ImGui::PushID(i);
            if (ImGui::GetID("##radio") == g.NavId) focusedRow = i;
            ImGui::PopID();
        }
    }
    const auto usable = [&](int i) { return items[i].enabled; };
    const auto stepFrom = [&](int from, int dir) {
        for (int i = from + dir; i >= 0 && i < count; i += dir) {
            if (usable(i)) return i;
        }
        return from;
    };
    int moveTo = -1;
    if (focusedRow >= 0) {
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) moveTo = stepFrom(focusedRow, -1);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) moveTo = stepFrom(focusedRow, 1);
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) moveTo = stepFrom(-1, 1);
        if (ImGui::IsKeyPressed(ImGuiKey_End, false)) moveTo = stepFrom(count, -1);
        if (moveTo >= 0 && !usable(moveTo)) moveTo = -1;
    }
    const int before = *chosen;
    if (moveTo >= 0) *chosen = moveTo;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    float y = start.y;
    const int tabStop = (*chosen >= 0 && *chosen < count && usable(*chosen)) ? *chosen : stepFrom(-1, 1);
    for (int i = 0; i < count; ++i) {
        const RadioItem& item = items[i];
        const float h = radioRowHeight(item, width);
        const ImVec2 min(start.x, y);
        const ImVec2 max(start.x + width, y + h);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(min);
        if (i == moveTo) ImGui::SetKeyboardFocusHere();
        ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, i != tabStop);
        ImGui::BeginDisabled(!item.enabled);
        const bool clicked = ImGui::InvisibleButton("##radio", ImVec2(width, h), ImGuiButtonFlags_EnableNav);
        ImGui::EndDisabled();
        ImGui::PopItemFlag();
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(item.label ? item.label : "");
#endif
        if (i == focusedRow || i == moveTo) {
            static const ImGuiKey kKeys[] = {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home, ImGuiKey_End};
            detail::ClaimKeys(kKeys, 4);
        }
        if (clicked && item.enabled) *chosen = i;
        const bool hovered = item.enabled && ImGui::IsItemHovered();
        if (hovered) draw->AddRectFilled(min, max, formColour(RowHover()), 4.0f * s);
        const bool on = *chosen == i;
        const float lineMid = min.y + kRadioRow * s * 0.5f;
        const ImVec2 centre(min.x + kRadioRing * s * 0.5f + 1.0f * s, lineMid);
        const ImVec4 ring = !item.enabled ? T::TextDisabled : (on || hovered) ? T::TextPrimary : T::TextSecondary;
        draw->AddCircle(centre, kRadioRing * s * 0.5f - 0.75f * s, formColour(ring), 0, 1.5f * s);
        if (on) draw->AddCircleFilled(centre, 3.0f * s, formColour(item.enabled ? T::ControlOn : T::TextDisabled));
        const float textX = min.x + kRadioTextX * s;
        float right = max.x - 8.0f * s;
        if (!item.enabled && item.reason) {
            const float w = TextWidth(TextRole::Caption, item.reason);
            right -= w;
            TextAt(ImVec2(right, lineMid - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, item.reason, 0.0f,
                   T::TextDisabled);
            right -= 16.0f * s;
        }
        const char* label = item.label ? item.label : "";
        const float bodyY = lineMid - LineHeight(TextRole::Body) * 0.5f;
        TextAt(ImVec2(textX, bodyY), TextRole::Body, label, std::max(right - textX, 1.0f),
               item.enabled ? T::TextPrimary : T::TextDisabled);
        if (item.detail && item.detail[0]) {
            const ImVec4 detailColour = item.enabled ? T::TextMuted : T::TextDisabled;
            if (radioDetailUnder(item, width)) {
                TextAt(ImVec2(textX, min.y + kRadioRowTall * s - 8.0f * s - LineHeight(TextRole::Body)),
                       TextRole::Body, item.detail, std::max(max.x - 8.0f * s - textX, 1.0f), detailColour);
            } else {
                const float x = textX + TextWidth(TextRole::Body, label) + 10.0f * s;
                TextAt(ImVec2(x, bodyY), TextRole::Body, item.detail, std::max(right - x, 1.0f), detailColour);
            }
        }
        if (detail::ItemShowsFocus()) detail::FocusRing(min, max, 4.0f * s);
        ImGui::PopID();
        y += h;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, y - start.y));
    return *chosen != before;
}

// --- Tag lists -----------------------------------------------------------------

TagListResult TagList(const char* id, const char* const labels[], int count, char* buf, size_t size,
                      const char* hint, const char* addLabel, float width, const char* emptyText) {
    const float s = Scale();
    TagListResult result;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float chipH = 24.0f * s;
    const float gap = 6.0f * s;
    const float cross = 12.0f * s;
    float x = start.x;
    float y = start.y;
    for (int i = 0; i < count; ++i) {
        const char* label = labels[i] ? labels[i] : "";
        const float w = 10.0f * s + TextWidth(TextRole::Body, label) + 6.0f * s + cross + 8.0f * s;
        if (x > start.x && x + w > start.x + width) {
            x = start.x;
            y += chipH + gap;
        }
        const ImVec2 min(x, y);
        const ImVec2 max(x + w, y + chipH);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(min);
        const bool clicked = ImGui::InvisibleButton("##chip", ImVec2(w, chipH), ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(label);
#endif
        static const ImGuiKey kKeys[] = {ImGuiKey_Delete, ImGuiKey_Backspace};
        detail::ClaimKeys(kKeys, 2);
        const bool focused = ImGui::IsItemFocused();
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 crossMin(max.x - 8.0f * s - cross, (min.y + max.y - cross) * 0.5f);
        const bool overCross = hovered && ImGui::IsMouseHoveringRect(ImVec2(crossMin.x - 4.0f * s, min.y), max);
        if (clicked && overCross) result.removed = i;
        if (focused && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
            result.removed = i;
        }
        draw->AddRectFilled(min, max, formColour(hovered ? T::Surface3 : T::Surface2), chipH * 0.5f);
        TextAt(ImVec2(min.x + 10.0f * s, (min.y + max.y - LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, label);
        icons::Close(draw, crossMin, cross, formColour(overCross ? T::TextPrimary : T::TextMuted));
        if (detail::ItemShowsFocus()) detail::FocusRing(min, max, chipH * 0.5f);
        ImGui::PopID();
        x += w + gap;
    }
    if (count == 0 && emptyText) {
        TextAt(ImVec2(start.x, y + (chipH - LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, emptyText, width,
               T::TextMuted);
    }
    // The field to add one, on its own line under the chips
    y += chipH + T::SpaceS * s;
    const float fieldW = std::min(160.0f * s, width);
    const float fieldH = 26.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(start.x, y));
    const bool entered = InlineField("##add", buf, size, hint, fieldW);
    const float buttonH = 22.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(start.x + fieldW + T::SpaceS * s, y + (fieldH - buttonH) * 0.5f));
    const bool pressed = Button(addLabel ? addLabel : "+", ButtonVariant::Secondary, ButtonSize::Sm);
    if ((entered || pressed) && buf && buf[0]) result.added = true;
    ImGui::PopID();
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, y + fieldH - start.y));
    return result;
}

}  // namespace awlui

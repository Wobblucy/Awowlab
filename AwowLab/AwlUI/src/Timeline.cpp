#include "AwlUI/Timeline.h"

#include "AwlUI/Format.h"
#include "AwlUI/Components.h"
#include "AwlUI/Text.h"

#include <algorithm>
#include <string>
#include <cstdio>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace awlui {

namespace T = theme;

namespace {

// Below this content width the time gets no track
constexpr float kNarrowestTrackContent = 1036.0f;
constexpr float kWideContent = 1336.0f;

ImU32 U32(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

ImVec4 alpha(ImVec4 colour, float a) {
    colour.w *= a;
    return colour;
}

int32_t labelStepMs(int32_t lengthMs) {
    if (lengthMs <= 5 * 60000) return 30000;
    if (lengthMs <= 12 * 60000) return 60000;
    return 120000;
}

// A window of a pull (a minute or less) gets a label every 10 s
int32_t windowLabelStepMs(int32_t lengthMs) {
    if (lengthMs <= 60000) return 10000;
    if (lengthMs <= 2 * 60000) return 20000;
    return labelStepMs(lengthMs);
}

}  // namespace

float PullAxis::xAt(int32_t ms) const {
    if (lengthMs <= 0) return x0;
    const float t =
        std::clamp(static_cast<float>(ms - startMs) / static_cast<float>(lengthMs), 0.0f, 1.0f);
    return x0 + (x1 - x0) * t;
}

int32_t PullAxis::msAt(float x) const {
    if (x1 <= x0) return startMs;
    const float t = std::clamp((x - x0) / (x1 - x0), 0.0f, 1.0f);
    return startMs + static_cast<int32_t>(std::lround(t * static_cast<float>(lengthMs)));
}

float PullAxisLeftBlock(float contentWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return (contentWidth >= kWideContent * s ? 640.0f : 520.0f) * s;
}

bool MakePullAxis(float left, float right, int32_t lengthMs, float rightColumn, PullAxis* out) {
    const float s = ImGui::GetIO().FontGlobalScale;
    if (!out || right - left < kNarrowestTrackContent * s || lengthMs <= 0) return false;
    out->x0 = left + PullAxisLeftBlock(right - left);
    out->x1 = right - std::max(rightColumn, 120.0f * s);
    out->lengthMs = lengthMs;
    return out->x1 - out->x0 > 120.0f * s;
}

namespace {

// The axis's labels and ticks: times of the pull, or times from `zeroMs`
// with their sign when `relative`
void drawTimeAxis(const PullAxis& axis, float y, float height, int32_t cursorMs, bool relative, int32_t zeroMs) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const auto label = [&](int32_t ms) {
        return relative ? format::formatClock(ms - zeroMs) : format::formatDuration(ms);
    };
    const int32_t endMs = axis.startMs + axis.lengthMs;
    const float labelY = y + (height - LineHeight(TextRole::NumberSmall)) * 0.5f - 1.0f * s;
    const std::string endText = label(endMs);
    const float endW = TextWidth(TextRole::NumberSmall, endText.c_str());
    const float lastLabelEnd = axis.x1 - endW - 44.0f * s;
    const bool window = relative || axis.startMs != 0;
    const int32_t step = std::max(window ? windowLabelStepMs(axis.lengthMs) : labelStepMs(axis.lengthMs), 1);
    // Ticks on whole steps: of the pull's clock, or of the time from zero
    const int32_t origin = relative ? zeroMs : 0;
    int32_t first = axis.startMs - origin;
    first = (first >= 0 ? (first + step - 1) / step : -((-first) / step)) * step + origin;
    // On a window the playhead's pill sits among the labels; a label it
    // would cover is left out
    float pillLeft = 0.0f;
    float pillRight = -1.0f;
    if (window && cursorMs >= 0) {
        const float w = TextWidth(TextRole::NumberSmall, label(cursorMs).c_str()) + 10.0f * s;
        pillLeft = std::clamp(axis.xAt(cursorMs) - w * 0.5f, axis.x0, axis.x1 - w) - 6.0f * s;
        pillRight = pillLeft + w + 12.0f * s;
    }
    const auto clear = [&](float from, float to) { return to < pillLeft || from > pillRight; };
    for (int32_t ms = first; ms < endMs; ms += step) {
        const float x = axis.xAt(ms);
        draw->AddRectFilled(ImVec2(x, y + height - 4.0f * s), ImVec2(x + 1.0f, y + height), U32(T::BorderStrong));
        const std::string text = label(ms);
        const float textW = TextWidth(TextRole::NumberSmall, text.c_str());
        if (x + textW <= lastLabelEnd + endW && clear(x, x + 3.0f * s + textW)) {
            TextAt(ImVec2(x + 3.0f * s, labelY), TextRole::NumberSmall, text.c_str());
        }
    }
    if (clear(axis.x1 - endW, axis.x1)) {
        TextAt(ImVec2(axis.x1 - endW, labelY), TextRole::NumberSmall, endText.c_str());
    }
    draw->AddRectFilled(ImVec2(axis.x1 - 1.0f, y + height - 4.0f * s), ImVec2(axis.x1, y + height), U32(T::BorderStrong));
    draw->AddLine(ImVec2(axis.x0, y + height - 0.5f), ImVec2(axis.x1, y + height - 0.5f), U32(T::BorderSubtle));

    if (cursorMs >= 0) {
        const std::string now = label(cursorMs);
        const float w = TextWidth(TextRole::NumberSmall, now.c_str()) + 10.0f * s;
        const float x = std::clamp(axis.xAt(cursorMs) - w * 0.5f, axis.x0, axis.x1 - w);
        const float pillH = LineHeight(TextRole::NumberSmall) + 4.0f * s;
        const float pillY = y + (height - pillH) * 0.5f;
        draw->AddRectFilled(ImVec2(x, pillY), ImVec2(x + w, pillY + pillH), U32(T::Surface3), 3.0f * s);
        TextAt(ImVec2(x + 5.0f * s, pillY + 2.0f * s), TextRole::NumberSmall, now.c_str(), 0.0f, T::TextPrimary);
    }
}

}  // namespace

void TimeAxis(const PullAxis& axis, float y, float height, int32_t cursorMs) {
    drawTimeAxis(axis, y, height, cursorMs, false, 0);
}

void TimeAxis(const PullAxis& axis, float y, float height, int32_t cursorMs, int32_t zeroMs) {
    drawTimeAxis(axis, y, height, cursorMs, true, zeroMs);
}

void PhaseBands(const PullAxis& axis, float top, float bottom, const int32_t* startsMs, int count) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // Fills first, so no fill covers a boundary's line
    int32_t from = 0;
    for (int i = 0; i <= count; ++i) {
        const int32_t to = i < count ? startsMs[i] : axis.startMs + axis.lengthMs;
        if (i % 2 == 1) {
            draw->AddRectFilled(ImVec2(axis.xAt(from), top), ImVec2(axis.xAt(to), bottom), U32(T::PhaseBand));
        }
        from = to;
    }
    for (int i = 0; i < count; ++i) {
        const float x = std::floor(axis.xAt(startsMs[i])) + 0.5f;
        draw->AddLine(ImVec2(x, top), ImVec2(x, bottom), U32(T::PhaseLine));
    }
}

int TrackTicks(const PullAxis& axis, float rowTop, float height, const int32_t* timesMs, int count,
               bool firstStrong) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool rowHovered = mouse.y >= rowTop && mouse.y < rowTop + height;
    const float midY = rowTop + height * 0.5f;
    int hovered = -1;
    float nearest = 4.0f * s;
    // Later ticks first, so the first one draws on top where they meet
    for (int i = count - 1; i >= 0; --i) {
        const float x = std::floor(axis.xAt(timesMs[i]));
        const bool strong = firstStrong && i == 0;
        const float w = (strong ? 3.0f : 2.0f) * s;
        const float h = (strong ? 14.0f : 8.0f) * s;
        draw->AddRectFilled(ImVec2(x, midY - h * 0.5f), ImVec2(x + w, midY + h * 0.5f),
                            U32(strong ? T::TextPrimary : T::TextMuted));
        if (rowHovered && std::abs(mouse.x - x) <= nearest) {
            nearest = std::abs(mouse.x - x);
            hovered = i;
        }
    }
    return hovered;
}

int TrackSpans(const PullAxis& axis, float rowTop, float height, const TrackSpan* spans, int count, float barHeight) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float top = rowTop + (height - barHeight) * 0.5f;
    int hovered = -1;
    for (int i = 0; i < count; ++i) {
        const float a = axis.xAt(spans[i].startMs);
        const float b = std::max(axis.xAt(spans[i].endMs), a + 2.0f * s);
        draw->AddRectFilled(ImVec2(a, top), ImVec2(b, top + barHeight), U32(spans[i].colour), 2.0f * s);
        if (spans[i].label && b - a >= 40.0f * s) {
            const float labelH = LineHeight(TextRole::Caption);
            TextAt(ImVec2(a + 4.0f * s, top + (barHeight - labelH) * 0.5f), TextRole::Caption, spans[i].label,
                   b - a - 8.0f * s, spans[i].labelColour);
        }
        if (mouse.x >= a && mouse.x < b && mouse.y >= rowTop && mouse.y < rowTop + height) hovered = i;
    }
    return hovered;
}

void TrackArea(const PullAxis& axis, float rowTop, float height, const float* values, int count, int32_t stepMs,
               float peak, ImVec4 colour, float fillAlpha) {
    if (count <= 0 || peak <= 0.0f) return;
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float floorY = rowTop + height - 2.0f * s;
    const float usable = height - 6.0f * s;
    std::vector<ImVec2> points;
    points.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        // Each value is its step's middle
        const int32_t ms = std::min(static_cast<int32_t>(i * stepMs + stepMs / 2), axis.lengthMs);
        const float y = floorY - usable * std::clamp(values[i] / peak, 0.0f, 1.0f);
        points.emplace_back(axis.xAt(ms), y);
    }
    const ImU32 fill = U32(alpha(colour, fillAlpha));
    for (size_t i = 1; i < points.size(); ++i) {
        const ImVec2 a = points[i - 1];
        const ImVec2 b = points[i];
        draw->AddQuadFilled(ImVec2(a.x, floorY), a, b, ImVec2(b.x, floorY), fill);
    }
    draw->AddPolyline(points.data(), static_cast<int>(points.size()), U32(colour), ImDrawFlags_None, 1.5f * s);
}

void TrackArea(const PullAxis& axis, float rowTop, float height, const int32_t* timesMs, const float* values,
               int count, float peak, ImVec4 colour, float fillAlpha, const ImVec4* lowColour, float lowBelow) {
    if (!timesMs || !values || count <= 0 || peak <= 0.0f) return;
    // Times out of order would fold the line back on itself: draw nothing
    for (int i = 1; i < count; ++i) {
        if (timesMs[i] < timesMs[i - 1]) return;
    }
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float floorY = rowTop + height - 2.0f * s;
    const float usable = height - 6.0f * s;
    const float share = std::clamp(lowBelow, 0.0f, 1.0f);
    const auto pointAt = [&](int32_t ms, float value) {
        return ImVec2(axis.xAt(ms), floorY - usable * std::clamp(value / peak, 0.0f, 1.0f));
    };
    const ImU32 line = U32(colour);
    const ImU32 fill = U32(alpha(colour, fillAlpha));
    const ImU32 lowLine = lowColour ? U32(*lowColour) : line;
    const ImU32 lowFill = lowColour ? U32(alpha(*lowColour, fillAlpha)) : fill;
    const auto isLow = [&](float value) { return lowColour && value / peak < share; };
    const auto piece = [&](ImVec2 a, ImVec2 b, bool low) {
        draw->AddQuadFilled(ImVec2(a.x, floorY), a, b, ImVec2(b.x, floorY), low ? lowFill : fill);
        draw->AddLine(a, b, low ? lowLine : line, 1.5f * s);
    };
    // Readings less than a pixel apart share one point, the lowest of them,
    // so a dip still shows: drawn one by one, their fills would pile up
    // into solid stripes where readings are dense
    std::vector<int32_t> keptMs;
    std::vector<float> keptValues;
    keptMs.reserve(static_cast<size_t>(count));
    keptValues.reserve(static_cast<size_t>(count));
    float lastX = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float x = axis.xAt(timesMs[i]);
        if (!keptMs.empty() && x - lastX < 1.0f) {
            keptValues.back() = std::min(keptValues.back(), values[i]);
            continue;
        }
        keptMs.push_back(timesMs[i]);
        keptValues.push_back(values[i]);
        lastX = x;
    }
    const int kept = static_cast<int>(keptMs.size());
    if (kept == 1) {
        const ImVec2 p = pointAt(keptMs[0], keptValues[0]);
        draw->AddCircleFilled(p, 1.5f * s, isLow(keptValues[0]) ? lowLine : line);
        return;
    }
    for (int i = 1; i < kept; ++i) {
        const ImVec2 a = pointAt(keptMs[i - 1], keptValues[i - 1]);
        const ImVec2 b = pointAt(keptMs[i], keptValues[i]);
        const bool lowA = isLow(keptValues[i - 1]);
        const bool lowB = isLow(keptValues[i]);
        if (lowA == lowB) {
            piece(a, b, lowA);
            continue;
        }
        // Split where the line crosses the threshold, so each side has its colour
        const float threshold = share * peak;
        const float t =
            std::clamp((threshold - keptValues[i - 1]) / (keptValues[i] - keptValues[i - 1]), 0.0f, 1.0f);
        const ImVec2 cross(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
        piece(a, cross, lowA);
        piece(cross, b, lowB);
    }
}

void TrackScrim(const PullAxis& axis, int32_t fromMs, float top, float bottom, ImVec4 colour) {
    const float x = axis.xAt(fromMs);
    if (x >= axis.x1) return;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, top), ImVec2(axis.x1, bottom), U32(colour));
}

void TrackRange(const PullAxis& axis, int32_t fromMs, int32_t toMs, float top, float bottom) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float a = std::floor(axis.xAt(std::min(fromMs, toMs)));
    const float b = std::floor(axis.xAt(std::max(fromMs, toMs)));
    draw->AddRectFilled(ImVec2(a, top), ImVec2(b, bottom), U32(ImVec4(1.0f, 1.0f, 1.0f, 0.08f)));
    draw->AddLine(ImVec2(a + 0.5f, top), ImVec2(a + 0.5f, bottom), U32(T::TextSecondary));
    draw->AddLine(ImVec2(b + 0.5f, top), ImVec2(b + 0.5f, bottom), U32(T::TextSecondary));
}

RangePick RangeSelect(const char* id, const PullAxis& axis, float top, float bottom, int32_t minSpanMs) {
    const float s = ImGui::GetIO().FontGlobalScale;
    RangePick pick;
    ImGui::SetCursorScreenPos(ImVec2(axis.x0, top));
    ImGui::InvisibleButton(id, ImVec2(std::max(axis.x1 - axis.x0, 1.0f), std::max(bottom - top, 1.0f)));
    pick.hovered = ImGui::IsItemHovered();
    const ImGuiID key = ImGui::GetItemID();
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int32_t mouseMs = axis.msAt(mouse.x);
    if (ImGui::IsItemActivated()) storage->SetInt(key, mouseMs);
    const int32_t startMs = storage->GetInt(key, mouseMs);
    const bool moved = ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * s);
    if (ImGui::IsItemActive() && moved) {
        pick.dragging = true;
        pick.fromMs = std::min(startMs, mouseMs);
        pick.toMs = std::max(startMs, mouseMs);
        TrackRange(axis, pick.fromMs, pick.toMs, top, bottom);
        // The span over the part being picked
        const std::string text =
            format::formatDuration(pick.fromMs) + "\xE2\x80\x93" + format::formatDuration(pick.toMs);
        const float w = TextWidth(TextRole::NumberSmall, text.c_str()) + 12.0f * s;
        const float h = LineHeight(TextRole::NumberSmall) + 6.0f * s;
        const float mid = (axis.xAt(pick.fromMs) + axis.xAt(pick.toMs)) * 0.5f;
        const float x = std::clamp(mid - w * 0.5f, axis.x0, axis.x1 - w);
        const float y = top + 4.0f * s;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), U32(T::Surface3), 3.0f * s);
        draw->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), U32(T::BorderStrong), 3.0f * s);
        TextAt(ImVec2(x + 6.0f * s, y + 3.0f * s), TextRole::NumberSmall, text.c_str(), 0.0f, T::TextPrimary);
        KeepAnimating();
    }
    if (ImGui::IsItemDeactivated()) {
        const int32_t from = std::min(startMs, mouseMs);
        const int32_t to = std::max(startMs, mouseMs);
        if (moved && to - from >= minSpanMs) {
            pick.picked = true;
            pick.fromMs = from;
            pick.toMs = to;
        } else if (!moved || to - from < minSpanMs) {
            pick.clicked = !moved;
            pick.clickMs = startMs;
        }
    }
    return pick;
}

void TrackLane(const char* label, const char* summary, const PullAxis& axis, float left, float right, float y,
               float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float textY = y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    TextAt(ImVec2(left + 12.0f * s, textY), TextRole::Caption, label, 0.0f, T::TextSecondary);
    if (summary && *summary) {
        const float w = TextWidth(TextRole::NumberSmall, summary);
        TextAt(ImVec2(axis.x0 - 16.0f * s - w, y + (height - LineHeight(TextRole::NumberSmall)) * 0.5f),
               TextRole::NumberSmall, summary);
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(left, y + height - 0.5f), ImVec2(right, y + height - 0.5f),
                                        U32(T::Divider));
}

void TrackLinks(const PullAxis& axis, float yFrom, float yTo, const TrackLink* links, int count) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; ++i) {
        draw->AddLine(ImVec2(axis.xAt(links[i].fromMs), yFrom), ImVec2(axis.xAt(links[i].toMs), yTo),
                      U32(links[i].colour), 1.2f * s);
    }
}

double GapGridStep(double low, double high) {
    const double range = std::max(high - low, 1.0);
    // 1, 2 or 5 times a power of ten, so 3 to 5 lines show
    const double raw = range / 4.0;
    const double power = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 5.0, 10.0}) {
        if (power * m >= raw) return power * m;
    }
    return power * 10.0;
}

void TrackGap(const PullAxis& axis, float top, float height, const GapSeries& series) {
    if (series.count <= 0) return;
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    double low = 0.0;
    double high = 0.0;
    for (int i = 0; i < series.count; ++i) {
        low = std::min(low, series.values[i]);
        high = std::max(high, series.values[i]);
    }
    // A gap that never moved is one line at zero, in the middle
    const bool flat = high - low <= 0.0;
    if (flat) {
        low = -1.0;
        high = 1.0;
    }
    const double step = flat ? 1.0 : series.gridStep > 0.0 ? series.gridStep : GapGridStep(low, high);
    low = std::floor(low / step) * step;
    high = std::ceil(high / step) * step;
    if (high - low < step) high = low + step;
    const float pad = 6.0f * s;
    const auto yAt = [&](double v) {
        return top + pad + static_cast<float>((high - v) / (high - low)) * (height - pad * 2.0f);
    };

    if (series.bandFromMs >= 0 && series.bandToMs > series.bandFromMs) {
        draw->AddRectFilled(ImVec2(axis.xAt(series.bandFromMs), top), ImVec2(axis.xAt(series.bandToMs), top + height),
                            U32(T::Surface1));
    }
    // Gridlines and their amounts, at the left of the track
    for (double v = flat ? 0.0 : low; v <= (flat ? 0.0 : high) + step * 0.5; v += step) {
        const float y = std::floor(yAt(v)) + 0.5f;
        draw->AddLine(ImVec2(axis.x0, y), ImVec2(axis.x1, y), U32(std::abs(v) < step * 0.01 ? T::BorderStrong : T::Divider));
        const std::string text = std::abs(v) < step * 0.01 ? std::string("0") : format::formatSignedAmount(v);
        const float w = TextWidth(TextRole::NumberSmall, text.c_str());
        TextAt(ImVec2(axis.x0 - 10.0f * s - w, y - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
               text.c_str());
    }

    // The area to zero, by sign, then the line over it. Faint fills read far
    // brighter than their alpha once blended in linear light, so the fills are
    // mixed with the page here instead.
    const auto mix = [](ImVec4 c, float t) {
        const ImVec4 page = T::Surface0;
        return ImVec4(page.x + (c.x - page.x) * t, page.y + (c.y - page.y) * t, page.z + (c.z - page.z) * t, 1.0f);
    };
    const ImU32 worse = U32(mix(T::DeltaWorse, 0.22f));
    const ImU32 better = U32(mix(T::DeltaBetter, 0.22f));
    const float zeroY = yAt(0.0);
    std::vector<ImVec2> points;
    points.reserve(static_cast<size_t>(series.count) + 1);
    points.emplace_back(axis.xAt(0), zeroY);
    for (int i = 0; i < series.count; ++i) points.emplace_back(axis.xAt(series.timesMs[i]), yAt(series.values[i]));
    for (size_t i = 1; i < points.size(); ++i) {
        ImVec2 a = points[i - 1];
        ImVec2 b = points[i];
        // Split a segment that crosses zero so each part fills its own side
        if ((a.y - zeroY) * (b.y - zeroY) < 0.0f) {
            const float t = (zeroY - a.y) / (b.y - a.y);
            const ImVec2 cross(a.x + (b.x - a.x) * t, zeroY);
            draw->AddQuadFilled(ImVec2(a.x, zeroY), a, cross, cross, a.y > zeroY ? worse : better);
            draw->AddQuadFilled(cross, cross, b, ImVec2(b.x, zeroY), b.y > zeroY ? worse : better);
            continue;
        }
        const bool below = a.y > zeroY || b.y > zeroY;
        draw->AddQuadFilled(ImVec2(a.x, zeroY), a, b, ImVec2(b.x, zeroY), below ? worse : better);
    }
    draw->AddPolyline(points.data(), static_cast<int>(points.size()), U32(T::TextSecondary), ImDrawFlags_None, 1.5f * s);
}

int32_t TrackHoverMs(const PullAxis& axis, float top, float bottom) {
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) return -1;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (mouse.x < axis.x0 || mouse.x > axis.x1 || mouse.y < top || mouse.y >= bottom) return -1;
    return axis.msAt(mouse.x);
}

void TrackCursor(const PullAxis& axis, float top, float bottom, int32_t ms) {
    if (ms < 0) return;
    const float x = std::floor(axis.xAt(ms)) + 0.5f;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, top), ImVec2(x, bottom), U32(T::CursorLine));
}

void PracticeLane(ImVec2 min, ImVec2 max, int32_t nowMs, int32_t backMs, int32_t aheadMs, const PracticeCast* casts,
                  int castCount, const PracticePress* presses, int pressCount, int32_t windowBeforeMs,
                  int32_t windowAfterMs, const char* castsLabel, const char* pressesLabel) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float labelW = std::max(TextWidth(TextRole::Caption, castsLabel), TextWidth(TextRole::Caption, pressesLabel)) +
                         12.0f * s;
    const float x0 = min.x + labelW;
    const float x1 = max.x;
    const int32_t span = std::max(1, backMs + aheadMs);
    const int32_t startMs = nowMs - backMs;
    const auto xAt = [&](int32_t ms) { return x0 + (x1 - x0) * static_cast<float>(ms - startMs) / span; };
    const float nowX = xAt(nowMs);

    const float pressRowH = 24.0f * s;
    const float pressTop = max.y - pressRowH;
    const float castTop = min.y;
    const float castBottom = pressTop - 4.0f * s;
    const float icon = std::min(32.0f * s, castBottom - castTop - 4.0f * s);
    const float castMid = (castTop + castBottom) * 0.5f;

    // The past, the labels and the second ticks
    draw->AddRectFilled(ImVec2(x0, min.y), ImVec2(nowX, max.y), U32(T::Surface1));
    draw->AddLine(ImVec2(x0, max.y - 0.5f), ImVec2(x1, max.y - 0.5f), U32(T::BorderSubtle));
    TextAt(ImVec2(x0 - 8.0f * s - TextWidth(TextRole::Caption, castsLabel), castMid - LineHeight(TextRole::Caption) * 0.5f),
           TextRole::Caption, castsLabel, 0.0f, T::TextMuted);
    TextAt(ImVec2(x0 - 8.0f * s - TextWidth(TextRole::Caption, pressesLabel),
                  pressTop + (pressRowH - LineHeight(TextRole::Caption)) * 0.5f),
           TextRole::Caption, pressesLabel, 0.0f, T::TextMuted);
    for (int32_t t = ((startMs + 999) / 1000) * 1000; t <= nowMs + aheadMs; t += 1000) {
        const float x = xAt(t);
        draw->AddLine(ImVec2(x, max.y - 4.0f * s), ImVec2(x, max.y), U32(T::BorderStrong));
    }

    ImGui::PushClipRect(ImVec2(x0, min.y), ImVec2(x1, max.y), true);

    // The on-time windows of the casts still to come, on the presses row
    for (int i = 0; i < castCount; ++i) {
        const PracticeCast& cast = casts[i];
        if (cast.state != PracticeCastState::Coming && cast.state != PracticeCastState::Next) continue;
        draw->AddRectFilled(ImVec2(xAt(cast.ms - windowBeforeMs), pressTop + 2.0f * s),
                            ImVec2(xAt(cast.ms + windowAfterMs), max.y - 2.0f * s),
                            U32(cast.state == PracticeCastState::Next ? T::Surface3 : T::Surface2), 2.0f * s);
    }

    // The casts. One closer than an icon to the cast before it drops a step,
    // so neither hides the other.
    const float step = std::min(12.0f * s, std::max(0.0f, (castBottom - castTop - icon) * 0.5f));
    float previousX = -1.0e9f;
    bool previousLowered = false;
    for (int i = 0; i < castCount; ++i) {
        const PracticeCast& cast = casts[i];
        const float cx = xAt(cast.ms);
        const bool lowered = cx - previousX < icon + 2.0f * s && !previousLowered;
        previousLowered = lowered;
        previousX = cx;
        const float cy = castMid + (lowered ? step : (step > 0.0f ? -step * 0.5f : 0.0f));
        const ImVec2 a(cx - icon * 0.5f, cy - icon * 0.5f);
        const ImVec2 b(cx + icon * 0.5f, cy + icon * 0.5f);
        if (b.x < x0 || a.x > x1) continue;
        const bool missed = cast.state == PracticeCastState::Missed;
        const float alpha = missed ? 0.35f : (cast.ms < nowMs ? 0.75f : 1.0f);
        if (cast.icon) {
            draw->AddImageRounded(cast.icon, a, b, ImVec2(0, 0), ImVec2(1, 1),
                                  IM_COL32(255, 255, 255, static_cast<int>(alpha * 255)), 3.0f * s);
        } else {
            draw->AddRectFilled(a, b, U32(T::Surface3), 3.0f * s);
        }
        if (missed) draw->AddRect(a, b, U32(T::DeltaWorse), 3.0f * s, 0, 2.0f * s);
        if (cast.state == PracticeCastState::Matched) {
            draw->AddRectFilled(ImVec2(a.x, b.y + 2.0f * s), ImVec2(b.x, b.y + 4.0f * s), U32(T::DeltaBetter));
        }
        if (cast.state == PracticeCastState::Next) {
            draw->AddRect(ImVec2(a.x - 3.0f * s, a.y - 3.0f * s), ImVec2(b.x + 3.0f * s, b.y + 3.0f * s), U32(T::Accent),
                          5.0f * s, 0, 2.0f * s);
        }
        if (cast.key && cast.key[0]) {
            const float kw = TextWidth(TextRole::NumberSmall, cast.key) + 6.0f * s;
            const float kh = LineHeight(TextRole::NumberSmall);
            const ImVec2 ka(b.x - kw + 2.0f * s, a.y - 2.0f * s);
            ImVec4 backing = T::Surface0;
            backing.w = 0.8f;
            draw->AddRectFilled(ka, ImVec2(ka.x + kw, ka.y + kh), U32(backing), 2.0f * s);
            TextAt(ImVec2(ka.x + 3.0f * s, ka.y), TextRole::NumberSmall, cast.key, 0.0f, T::TextPrimary);
        }
    }

    // The presses, joined to the cast each matched
    for (int i = 0; i < pressCount; ++i) {
        const PracticePress& press = presses[i];
        const float px = xAt(press.ms);
        const char* key = press.key && press.key[0] ? press.key : "?";
        const float w = TextWidth(TextRole::NumberSmall, key) + 10.0f * s;
        const ImVec2 a(px - w * 0.5f, pressTop + 2.0f * s);
        const ImVec2 b(px + w * 0.5f, max.y - 2.0f * s);
        if (press.castMs >= 0) {
            ImVec4 link = T::DeltaBetter;
            link.w = 0.55f;
            draw->AddLine(ImVec2(px, a.y), ImVec2(xAt(press.castMs), castMid + icon * 0.5f), U32(link), 1.0f);
        }
        ImVec4 fill = press.colour;
        fill.w = 0.18f;
        draw->AddRectFilled(a, b, U32(fill), 3.0f * s);
        draw->AddRect(a, b, U32(press.colour), 3.0f * s);
        TextAt(ImVec2(a.x + 5.0f * s, a.y + (b.y - a.y - LineHeight(TextRole::NumberSmall)) * 0.5f), TextRole::NumberSmall,
               key, 0.0f, T::TextPrimary);
    }
    ImGui::PopClipRect();

    // Now
    draw->AddLine(ImVec2(nowX, min.y - 2.0f * s), ImVec2(nowX, max.y + 2.0f * s), U32(T::TextPrimary), 2.0f * s);
}

void TrackDimOutside(const PullAxis& axis, int32_t fromMs, int32_t toMs, float top, float bottom) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float a = std::floor(axis.xAt(std::min(fromMs, toMs)));
    const float b = std::floor(axis.xAt(std::max(fromMs, toMs)));
    // Blending happens in linear light, where a dark scrim at 0.65 hardly
    // shows; 0.85 dims the icons outside about as far as the design means
    const ImU32 dim = U32(T::scrim(0.85f));
    if (a > axis.x0) draw->AddRectFilled(ImVec2(axis.x0, top), ImVec2(a, bottom), dim);
    if (b < axis.x1) draw->AddRectFilled(ImVec2(b, top), ImVec2(axis.x1, bottom), dim);
}

void TrackFill(const PullAxis& axis, int32_t fromMs, int32_t toMs, float top, float bottom, ImVec4 colour) {
    const float a = std::floor(axis.xAt(std::min(fromMs, toMs)));
    const float b = std::floor(axis.xAt(std::max(fromMs, toMs)));
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a, top), ImVec2(b, bottom), U32(colour));
}

namespace {

enum class RangeDrag { None = 0, Start, End, Draw, Scrub };

// A time pill over the band, its bottom at `pillBottom`
void rangeTimePill(const PullAxis& axis, float x, int32_t ms, float pillBottom) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const std::string text = format::formatDuration(ms);
    const float w = TextWidth(TextRole::NumberSmall, text.c_str()) + 14.0f * s;
    const float h = 22.0f * s;
    const float px = std::clamp(x - w * 0.5f, axis.x0, axis.x1 - w);
    ImDrawList* front = ImGui::GetForegroundDrawList();
    front->AddRectFilled(ImVec2(px, pillBottom - h), ImVec2(px + w, pillBottom), U32(T::Surface3), 4.0f * s);
    front->AddRect(ImVec2(px, pillBottom - h), ImVec2(px + w, pillBottom), U32(T::BorderStrong), 4.0f * s);
    front->AddText(ImVec2(px + 7.0f * s, pillBottom - h + (h - ImGui::GetFontSize()) * 0.5f), U32(T::TextPrimary),
                   text.c_str());
}

// The grab handle of an edge, on the rail
void rangeHandle(float x, float railMid, bool big) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float w = (big ? 10.0f : 8.0f) * s;
    const float h = (big ? 22.0f : 18.0f) * s;
    const ImVec2 a(x - w * 0.5f, railMid - h * 0.5f);
    const ImVec2 b(x + w * 0.5f, railMid + h * 0.5f);
    draw->AddRectFilled(a, b, U32(T::TextPrimary), 3.0f * s);
    for (int i = -1; i <= 1; ++i) {
        const float y = railMid + static_cast<float>(i) * 3.0f * s;
        draw->AddLine(ImVec2(x - 2.0f * s, y), ImVec2(x + 2.0f * s, y), U32(T::Surface3), 1.0f * s);
    }
}

}  // namespace

RangeEditResult RangeEdit(const char* id, const PullAxis& axis, float top, float railY, int32_t* fromMs, int32_t* toMs,
                          int32_t minSpanMs, const int32_t* snapMs, int snapCount, int32_t nowMs, float pillBottom) {
    const float s = ImGui::GetIO().FontGlobalScale;
    RangeEditResult result;
    ImGui::PushID(id);
    const float railH = 4.0f * s;
    const float railMid = railY + railH * 0.5f;
    const float bottom = railY + railH + 8.0f * s;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID dragKey = ImGui::GetID("##drag");
    const ImGuiID anchorKey = ImGui::GetID("##anchor");
    const ImGuiID growKey = ImGui::GetID("##grow");
    RangeDrag drag = static_cast<RangeDrag>(storage->GetInt(dragKey, 0));

    // A time near a snap point (a boss cast, a death, the playhead) jumps to it
    const auto snapped = [&](int32_t ms) {
        const float x = axis.xAt(ms);
        int32_t best = ms;
        float bestDist = 6.0f * s;
        const auto consider = [&](int32_t candidate) {
            const float d = std::fabs(axis.xAt(candidate) - x);
            if (d <= bestDist) {
                bestDist = d;
                best = candidate;
            }
        };
        for (int i = 0; i < snapCount; ++i) consider(snapMs[i]);
        consider(nowMs);
        return std::clamp(best, 0, axis.lengthMs);
    };

    // The edges first, so they win over the area under them
    bool edgeHovered[2] = {false, false};
    for (int edge = 0; edge < 2; ++edge) {
        const float x = axis.xAt(edge == 0 ? *fromMs : *toMs);
        ImGui::SetCursorScreenPos(ImVec2(x - 6.0f * s, top));
        ImGui::InvisibleButton(edge == 0 ? "##start" : "##end", ImVec2(12.0f * s, bottom - top));
        edgeHovered[edge] = ImGui::IsItemHovered();
        if (ImGui::IsItemActivated()) drag = edge == 0 ? RangeDrag::Start : RangeDrag::End;
        if (edgeHovered[edge] || (ImGui::IsItemActive() && drag != RangeDrag::None)) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(axis.x0 - 6.0f * s, top));
    ImGui::InvisibleButton("##area", ImVec2(axis.x1 - axis.x0 + 12.0f * s, bottom - top));
    const bool areaActive = ImGui::IsItemActive();
    if (ImGui::IsItemActivated()) {
        const bool onKnob = std::fabs(mouse.x - axis.xAt(nowMs)) <= 8.0f * s && mouse.y >= railY - 10.0f * s;
        drag = onKnob ? RangeDrag::Scrub : RangeDrag::Draw;
        storage->SetInt(anchorKey, axis.msAt(mouse.x));
    }
    const bool anyActive = areaActive || ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool moved = ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * s);
    const int32_t mouseMs = axis.msAt(mouse.x);

    if (drag != RangeDrag::None && anyActive) {
        result.dragging = moved;
        switch (drag) {
            case RangeDrag::Start:
                if (moved) {
                    *fromMs = std::clamp(snapped(mouseMs), 0, std::max(*toMs - minSpanMs, 0));
                    result.changed = true;
                }
                break;
            case RangeDrag::End:
                if (moved) {
                    *toMs = std::clamp(snapped(mouseMs), std::min(*fromMs + minSpanMs, axis.lengthMs), axis.lengthMs);
                    result.changed = true;
                }
                break;
            case RangeDrag::Draw:
                if (moved) {
                    const int32_t anchor = storage->GetInt(anchorKey, mouseMs);
                    const int32_t at = snapped(mouseMs);
                    if (std::abs(at - anchor) >= minSpanMs) {
                        *fromMs = std::min(anchor, at);
                        *toMs = std::max(anchor, at);
                        result.changed = true;
                    }
                }
                break;
            case RangeDrag::Scrub:
                result.scrubbing = true;
                result.scrubMs = std::clamp(mouseMs, 0, axis.lengthMs);
                break;
            case RangeDrag::None:
                break;
        }
    } else if (drag != RangeDrag::None) {
        // Released: a press that didn't move is a click, which seeks
        if ((drag == RangeDrag::Draw || drag == RangeDrag::Scrub) && !result.changed &&
            ImGui::GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 9.0f * s * s) {
            result.clicked = true;
            result.clickMs = std::clamp(mouseMs, 0, axis.lengthMs);
        }
        drag = RangeDrag::None;
    }
    storage->SetInt(dragKey, static_cast<int>(drag));

    // The edges: a line through the lanes and a handle on the rail that
    // grows while it is hovered or dragged
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int edge = 0; edge < 2; ++edge) {
        const int32_t ms = edge == 0 ? *fromMs : *toMs;
        const float x = std::floor(axis.xAt(ms)) + 0.5f;
        const bool active = drag == (edge == 0 ? RangeDrag::Start : RangeDrag::End);
        const ImGuiID key = growKey + static_cast<ImGuiID>(edge);
        const float grow = Animate(key, active || edgeHovered[edge] ? 1.0f : 0.0f, 20.0f);
        draw->AddLine(ImVec2(x, top), ImVec2(x, railY + railH), U32(T::TextPrimary), 2.0f * s);
        rangeHandle(x, railMid, grow > 0.5f);
        if (active || edgeHovered[edge]) rangeTimePill(axis, x, ms, pillBottom);
    }
    ImGui::PopID();
    return result;
}

// --- Scrubbing ---------------------------------------------------------------------------

ScrubResult ScrubTrack(const char* id, const PullAxis& axis, float laneTop, float railY, int32_t nowMs, float pillBottom,
                       bool overMark) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ScrubResult result;
    const float railH = 4.0f * s;
    const float bottom = railY + railH + 8.0f * s;

    // The press area: the lanes and the rail
    ImGui::SetCursorScreenPos(ImVec2(axis.x0 - 6.0f * s, laneTop));
    ImGui::InvisibleButton(id, ImVec2(axis.x1 - axis.x0 + 12.0f * s, bottom - laneTop));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int32_t mouseMs = axis.msAt(mouse.x);
    const ImGuiID key = ImGui::GetItemID();
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const bool wasDragging = storage->GetBool(key, false);
    const bool farEnough = ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * s);
    const bool dragging = active && (!overMark || farEnough || wasDragging);
    if (dragging) {
        result.dragging = true;
        result.seek = true;
        result.ms = mouseMs;
        if (!wasDragging) result.started = true;
    } else if (wasDragging) {
        result.ended = true;
    }
    if (ImGui::IsItemDeactivated() && overMark && !wasDragging && !dragging) result.clicked = true;
    storage->SetBool(key, dragging);

    // The rail and the part played
    const float nowX = axis.xAt(nowMs);
    draw->AddRectFilled(ImVec2(axis.x0, railY), ImVec2(axis.x1, railY + railH), U32(T::Surface3), 2.0f * s);
    draw->AddRectFilled(ImVec2(axis.x0, railY), ImVec2(nowX, railY + railH), U32(T::TextSecondary), 2.0f * s);

    // Hovered: a line at the mouse and its time above
    if ((hovered && !ImGui::IsAnyItemActive()) || dragging) {
        const float x = dragging ? nowX : std::clamp(mouse.x, axis.x0, axis.x1);
        if (!dragging) draw->AddLine(ImVec2(x, laneTop), ImVec2(x, railY + railH), U32(T::CursorLine));
        const std::string text = format::formatDuration(dragging ? nowMs : mouseMs);
        const float w = TextWidth(TextRole::NumberSmall, text.c_str()) + 14.0f * s;
        const float h = 22.0f * s;
        const float px = std::clamp(x - w * 0.5f, axis.x0, axis.x1 - w);
        ImDrawList* front = ImGui::GetForegroundDrawList();
        front->AddRectFilled(ImVec2(px, pillBottom - h), ImVec2(px + w, pillBottom), U32(T::Surface3), 4.0f * s);
        front->AddRect(ImVec2(px, pillBottom - h), ImVec2(px + w, pillBottom), U32(T::BorderStrong), 4.0f * s);
        front->AddText(ImVec2(px + 7.0f * s, pillBottom - h + (h - ImGui::GetFontSize()) * 0.5f), U32(T::TextPrimary),
                       text.c_str());
    }

    // The playhead, and its knob; ringed while dragged
    draw->AddLine(ImVec2(nowX, laneTop), ImVec2(nowX, railY + railH), U32(T::TextPrimary), 2.0f * s);
    const float knob = (dragging ? 7.0f : 6.0f) * s;
    draw->AddCircleFilled(ImVec2(nowX, railY + railH * 0.5f), knob, U32(T::TextPrimary));
    if (dragging) draw->AddCircle(ImVec2(nowX, railY + railH * 0.5f), knob + 3.0f * s, U32(T::Accent), 0, 2.0f * s);
    return result;
}

std::vector<LaneRun> LaneRuns(const PullAxis& axis, const int32_t* timesMs, const uint64_t* kinds, int count,
                              float gapPx) {
    std::vector<LaneRun> runs;
    // The run each kind has open, and where its last time sits
    struct Open {
        size_t run = 0;
        float lastX = 0.0f;
    };
    std::unordered_map<uint64_t, Open> open;
    for (int i = 0; i < count; ++i) {
        const float x = axis.xAt(timesMs[i]);
        auto it = open.find(kinds[i]);
        if (it != open.end() && x - it->second.lastX <= gapPx) {
            runs[it->second.run].members.push_back(i);
            it->second.lastX = x;
            continue;
        }
        LaneRun run;
        run.firstMs = timesMs[i];
        run.members.push_back(i);
        open[kinds[i]] = Open{runs.size(), x};
        runs.push_back(std::move(run));
    }
    return runs;
}

int LaneRows(const PullAxis& axis, LaneIcon* icons, int count, float iconSize, float overlap, int maxRows) {
    std::vector<float> rowEnds;
    for (int i = 0; i < count; ++i) {
        const float x = axis.xAt(icons[i].ms) - iconSize * 0.5f;
        int row = 0;
        while (row < static_cast<int>(rowEnds.size()) && x < rowEnds[row] - overlap) ++row;
        if (row == static_cast<int>(rowEnds.size()) && maxRows > 0 && row >= maxRows) {
            // Every row is taken here: its ticks stand for it
            icons[i].row = -1;
            continue;
        }
        if (row == static_cast<int>(rowEnds.size())) rowEnds.push_back(0.0f);
        rowEnds[row] = x + iconSize;
        icons[i].row = row;
    }
    return std::max(1, static_cast<int>(rowEnds.size()));
}

int LaneOverflow(const LaneIcon* icons, int count) {
    int left = 0;
    for (int i = 0; i < count; ++i) left += icons[i].row < 0 ? 1 : 0;
    return left;
}

int IconLane(const PullAxis& axis, float top, float rowHeight, int rows, float iconSize, const LaneIcon* icons, int count,
             int32_t nowMs, ImVec2* hoveredMin, ImVec2* hoveredMax) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float foot = top + rowHeight * static_cast<float>(rows);
    int hovered = -1;
    int tickHovered = -1;
    ImVec2 tickMin;
    ImVec2 tickMax;
    const auto drawIcon = [&](int i) {
        const LaneIcon& icon = icons[i];
        const bool placed = icon.row >= 0;
        // An icon with no row: its ticks, taller, are what is left of it
        const float tickH = (placed ? 4.0f : 8.0f) * s;
        for (int t = 0; t < icon.tickCount; ++t) {
            const float tx = axis.xAt(icon.ticksMs[t]);
            ImVec4 tick = icon.ticksMs[t] < nowMs ? T::TextMuted : T::TextSecondary;
            if (icon.ringed) tick = T::TextSecondary;
            if (icon.faded) {
                tick = T::TextMuted;
                tick.w *= 0.5f;
            }
            draw->AddRectFilled(ImVec2(tx, foot - tickH), ImVec2(tx + 1.0f, foot), U32(tick));
            if (!placed && tickHovered < 0 && std::fabs(mouse.x - tx) <= 2.0f * s && mouse.y >= foot - tickH &&
                mouse.y < foot) {
                tickHovered = i;
                tickMin = ImVec2(tx - 2.0f * s, foot - tickH);
                tickMax = ImVec2(tx + 3.0f * s, foot);
            }
        }
        if (!placed) return;
        const float cx = axis.xAt(icon.ms);
        const float y = top + rowHeight * static_cast<float>(icon.row) + (rowHeight - iconSize) * 0.5f;
        const ImVec2 a(cx - iconSize * 0.5f, y);
        const ImVec2 b(cx + iconSize * 0.5f, y + iconSize);
        const bool past = icon.ms < nowMs;
        int alpha = past ? 128 : 255;
        if (icon.faded) alpha = 71;   // 28%
        if (icon.icon) {
            draw->AddImageRounded(icon.icon, a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, alpha),
                                  2.0f * s);
        } else {
            ImVec4 fill = T::Surface3;
            if (icon.faded) fill.w *= 0.28f;
            draw->AddRectFilled(a, b, U32(fill), 2.0f * s);
        }
        draw->AddRect(a, b, IM_COL32(0, 0, 0, icon.faded ? 40 : 120), 2.0f * s);
        if (icon.ringed) {
            const float out = 2.0f * s;
            draw->AddRect(ImVec2(a.x - out, a.y - out), ImVec2(b.x + out, b.y + out), U32(T::TextPrimary), 3.0f * s,
                          0, 1.5f * s);
        }
        if (icon.tickCount > 1 && !icon.faded) {
            char text[8];
            std::snprintf(text, sizeof(text), "%d", icon.tickCount);
            const float w = TextWidth(TextRole::NumberSmall, text) + 3.0f * s;
            const float h = LineHeight(TextRole::NumberSmall);
            draw->AddRectFilled(ImVec2(b.x - w + 3.0f * s, a.y - 3.0f * s), ImVec2(b.x + 3.0f * s, a.y - 3.0f * s + h),
                                U32(T::Surface0), 2.0f * s);
            TextAt(ImVec2(b.x - w + 4.5f * s, a.y - 3.0f * s), TextRole::NumberSmall, text, 0.0f, T::TextPrimary);
        }
        if (mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
            hovered = i;
            draw->AddRect(a, b, U32(T::TextPrimary), 2.0f * s, 0, 1.5f * s);
            if (hoveredMin) *hoveredMin = a;
            if (hoveredMax) *hoveredMax = b;
        }
    };
    // Ringed icons last, so a busy stretch never hides them
    for (int i = 0; i < count; ++i) {
        if (!icons[i].ringed) drawIcon(i);
    }
    for (int i = 0; i < count; ++i) {
        if (icons[i].ringed) drawIcon(i);
    }
    if (hovered < 0 && tickHovered >= 0) {
        hovered = tickHovered;
        draw->AddRect(tickMin, tickMax, U32(T::TextPrimary), 0.0f, 0, 1.0f * s);
        if (hoveredMin) *hoveredMin = tickMin;
        if (hoveredMax) *hoveredMax = tickMax;
    }
    return hovered;
}

int MarkLane(const PullAxis& axis, float top, float railY, const int32_t* timesMs, int count, ImVec4 colour) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hovered = -1;
    float previousX = -1.0e9f;
    int step = 0;
    ImVec4 line = colour;
    line.w *= 0.7f;
    for (int i = 0; i < count; ++i) {
        const float x = axis.xAt(timesMs[i]);
        step = x - previousX < 6.0f * s ? step + 1 : 0;
        previousX = x;
        const float y = top + 8.0f * s * static_cast<float>(step);
        draw->AddLine(ImVec2(x, y + 7.0f * s), ImVec2(x, railY), U32(line));
        draw->AddTriangleFilled(ImVec2(x - 5.0f * s, y), ImVec2(x + 5.0f * s, y), ImVec2(x, y + 7.0f * s), U32(colour));
        if (std::fabs(mouse.x - x) <= 6.0f * s && mouse.y >= y - 2.0f * s && mouse.y <= railY) hovered = i;
    }
    return hovered;
}

// --- The band's Next line --------------------------------------------------------

namespace {

constexpr float kNextIcon = 20.0f;
constexpr float kNextItemGap = 20.0f;
// The first item's name may shrink to this to fit at all
constexpr float kNextShortestName = 60.0f;

float nextLabelWidth(const char* label) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return label && label[0] ? TextWidth(TextRole::Caption, label) + 12.0f * s : 0.0f;
}

float nextItemWidth(const NextCast& item, float nameRoom) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float nameW = std::min(TextWidth(TextRole::Body, item.name ? item.name : ""), nameRoom);
    return (kNextIcon + 6.0f + 8.0f) * s + nameW + TextWidth(TextRole::NumberSmall, item.countdown ? item.countdown : "");
}

// How many items fit; the first may have its name cut shorter than the rest
int layoutNext(const char* label, const NextCast* items, int count, float width, float maxName, float* firstName) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float x = nextLabelWidth(label);
    int shown = 0;
    *firstName = maxName * s;
    for (int i = 0; i < count; ++i) {
        float w = nextItemWidth(items[i], maxName * s);
        if (i == 0 && x + w > width) {
            *firstName = kNextShortestName * s;
            w = nextItemWidth(items[i], *firstName);
        }
        if (x + w > width) break;
        x += w + kNextItemGap * s;
        ++shown;
    }
    return shown;
}

}  // namespace

int NextCastsFit(const char* label, const NextCast* items, int count, float width, float maxName) {
    float firstName = 0.0f;
    return layoutNext(label, items, count, width, maxName, &firstName);
}

NextCastsResult NextCasts(const char* id, const char* label, const NextCast* items, int count, ImVec2 min, ImVec2 max,
                          float maxName, int32_t soonMs, const char* emptyText) {
    const float s = ImGui::GetIO().FontGlobalScale;
    NextCastsResult result;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float midY = (min.y + max.y) * 0.5f;
    float x = min.x;
    if (label && label[0]) {
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, label, 0.0f, T::TextMuted);
        x += nextLabelWidth(label);
    }
    if (count == 0) {
        if (emptyText) {
            TextAt(ImVec2(x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, emptyText,
                   std::max(max.x - x, 1.0f), T::TextMuted);
        }
        return result;
    }
    float firstName = 0.0f;
    const int shown = layoutNext(label, items, count, max.x - min.x, maxName, &firstName);
    result.shown = shown;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    for (int i = 0; i < shown; ++i) {
        const NextCast& item = items[i];
        const float nameRoom = i == 0 ? firstName : maxName * s;
        const float w = nextItemWidth(item, nameRoom);
        const ImVec2 a(x - 4.0f * s, midY - 13.0f * s);
        const ImVec2 b(x + w + 4.0f * s, midY + 13.0f * s);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        const bool pressed = ImGui::InvisibleButton("##next", ImVec2(b.x - a.x, b.y - a.y));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered) {
            draw->AddRectFilled(a, b, U32(T::Surface2), 4.0f * s);
            result.hovered = i;
            result.clicked = pressed;
            result.min = a;
            result.max = b;
        }
        const bool soon = item.inMs <= soonMs;
        const float icon = kNextIcon * s;
        const ImVec2 iconMin(x, midY - icon * 0.5f);
        const ImVec2 iconMax(x + icon, midY + icon * 0.5f);
        if (item.icon) {
            draw->AddImageRounded(item.icon, iconMin, iconMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 2.0f * s);
        } else {
            draw->AddRectFilled(iconMin, iconMax, U32(T::Surface3), 2.0f * s);
        }
        if (soon) draw->AddRect(iconMin, iconMax, U32(T::TextPrimary), 2.0f * s, 0, 1.5f * s);
        float tx = x + icon + 6.0f * s;
        const char* name = item.name ? item.name : "";
        TextAt(ImVec2(tx, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, name, nameRoom,
               soon ? T::TextPrimary : T::TextSecondary);
        tx += std::min(TextWidth(TextRole::Body, name), nameRoom) + 8.0f * s;
        TextAt(ImVec2(tx, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
               item.countdown ? item.countdown : "", 0.0f, soon ? T::TextPrimary : T::TextMuted);
        x += w + kNextItemGap * s;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(back);
    return result;
}

}  // namespace awlui

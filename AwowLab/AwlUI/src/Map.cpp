#include "AwlUI/Map.h"

#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace awlui {

namespace T = theme;

namespace {

ImU32 U32(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

// A colour laid over `under` at `share`, worked out rather than blended
ImVec4 over(ImVec4 under, ImVec4 colour, float share) {
    return ImVec4(under.x + (colour.x - under.x) * share, under.y + (colour.y - under.y) * share,
                  under.z + (colour.z - under.z) * share, 1.0f);
}

// 1, 2 or 5 times a power of ten, giving 4 to 10 gridlines across `range`
float gridStep(float range) {
    const float raw = std::max(range, 1.0f) / 6.0f;
    const float power = std::pow(10.0f, std::floor(std::log10(raw)));
    for (float m : {1.0f, 2.0f, 5.0f, 10.0f}) {
        if (power * m >= raw) return power * m;
    }
    return power * 10.0f;
}

}  // namespace

void PathMap(ImVec2 min, ImVec2 max, const MapPath* paths, int count, bool bossAtOrigin, int32_t playheadMs,
             int32_t trailMs) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(T::Surface1), 4.0f * s);

    // The extent of everything drawn, the boss included
    float x0 = FLT_MAX, x1 = -FLT_MAX, y0 = FLT_MAX, y1 = -FLT_MAX;
    const auto take = [&](float x, float y) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    };
    if (bossAtOrigin) take(0.0f, 0.0f);
    for (int p = 0; p < count; ++p) {
        for (int i = 0; i < paths[p].count; ++i) take(paths[p].x[i], paths[p].y[i]);
    }
    if (x0 > x1) return;

    // One scale for both axes, so shapes aren't stretched; north up
    const float pad = 36.0f * s;
    const float spanX = std::max(x1 - x0, 1.0f);
    const float spanY = std::max(y1 - y0, 1.0f);
    const float scale = std::min((max.x - min.x - pad * 2.0f) / spanX, (max.y - min.y - pad * 2.0f) / spanY);
    const float cx = (min.x + max.x) * 0.5f;
    const float cy = (min.y + max.y) * 0.5f;
    const float midX = (x0 + x1) * 0.5f;
    const float midY = (y0 + y1) * 0.5f;
    const auto at = [&](float x, float y) { return ImVec2(cx + (x - midX) * scale, cy - (y - midY) * scale); };

    // Gridlines every few yards, labelled along the left and bottom
    const float step = gridStep(std::max(spanX, spanY));
    draw->PushClipRect(min, max, true);
    const float left = midX - (cx - min.x) / scale;
    const float right = midX + (max.x - cx) / scale;
    const float bottom = midY - (max.y - cy) / scale;
    const float top = midY + (cy - min.y) / scale;
    char label[16];
    for (float gx = std::ceil(left / step) * step; gx <= right; gx += step) {
        const float x = at(gx, 0.0f).x;
        draw->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), U32(T::Divider));
        std::snprintf(label, sizeof(label), "%.0f", gx + 0.0f);   // never "-0"
        TextAt(ImVec2(x + 3.0f * s, max.y - LineHeight(TextRole::NumberSmall) - 4.0f * s), TextRole::NumberSmall, label);
    }
    for (float gy = std::ceil(bottom / step) * step; gy <= top; gy += step) {
        const float y = at(0.0f, gy).y;
        draw->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), U32(T::Divider));
        std::snprintf(label, sizeof(label), "%.0f", gy + 0.0f);
        TextAt(ImVec2(min.x + 6.0f * s, y - LineHeight(TextRole::NumberSmall) - 1.0f * s), TextRole::NumberSmall, label);
    }
    if (bossAtOrigin) {
        const ImVec2 o = at(0.0f, 0.0f);
        const float r = 6.0f * s;
        draw->AddLine(ImVec2(o.x - r, o.y - r), ImVec2(o.x + r, o.y + r), U32(T::TextMuted), 1.5f * s);
        draw->AddLine(ImVec2(o.x - r, o.y + r), ImVec2(o.x + r, o.y - r), U32(T::TextMuted), 1.5f * s);
    }

    ImVector<ImVec2> points;
    for (int p = 0; p < count; ++p) {
        const MapPath& path = paths[p];
        if (path.count <= 0) continue;
        // During playback the whole path lies faintly underneath
        int first = 0;
        int last = path.count - 1;
        if (playheadMs >= 0 && path.timesMs) {
            points.resize(0);
            for (int i = 0; i < path.count; ++i) points.push_back(at(path.x[i], path.y[i]));
            draw->AddPolyline(points.Data, points.Size, U32(over(T::Surface1, path.colour, 0.22f)), ImDrawFlags_None,
                              1.0f * s);
            last = 0;
            while (last + 1 < path.count && path.timesMs[last + 1] <= playheadMs) ++last;
            if (trailMs > 0) {
                while (first < last && path.timesMs[first] < playheadMs - trailMs) ++first;
            }
        }
        points.resize(0);
        for (int i = first; i <= last; ++i) points.push_back(at(path.x[i], path.y[i]));
        draw->AddPolyline(points.Data, points.Size, U32(path.colour), ImDrawFlags_None, (p == 0 ? 2.0f : 1.6f) * s);
        // Where the player is now, or where they started
        const int now = playheadMs >= 0 ? last : 0;
        draw->AddCircleFilled(at(path.x[now], path.y[now]), 4.0f * s, U32(path.colour));
    }
    draw->PopClipRect();

    // The key, top right
    float y = min.y + 10.0f * s;
    for (int p = 0; p < count; ++p) {
        if (!paths[p].label) continue;
        const float w = TextWidth(TextRole::Secondary, paths[p].label);
        const float x = max.x - 12.0f * s - w;
        draw->AddRectFilled(ImVec2(x - 14.0f * s, y + 5.0f * s), ImVec2(x - 6.0f * s, y + 13.0f * s), U32(paths[p].colour));
        TextAt(ImVec2(x, y), TextRole::Secondary, paths[p].label);
        y += LineHeight(TextRole::Secondary) + 4.0f * s;
    }
}

}  // namespace awlui

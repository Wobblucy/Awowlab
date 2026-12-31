#include "Planner/FloorPen.h"
#include "AwlUI/Layout.h"

#include <algorithm>
#include <cmath>

namespace planner {

namespace {

constexpr double kApart = 0.25;          // yards between two points of a line
constexpr double kShortest = 0.6;        // yards: less is a click

double between(fight_plan::Spot a, fight_plan::Spot b) { return std::hypot(a.east - b.east, a.north - b.north); }

}  // namespace

ImVec4 FloorPen::colour(int index) {
    constexpr ImVec4 kAll[kColours] = {ImVec4(1.0f, 0.86f, 0.20f, 1.0f), ImVec4(1.0f, 0.33f, 0.33f, 1.0f), ImVec4(0.36f, 0.84f, 1.0f, 1.0f)};
    return kAll[std::clamp(index, 0, kColours - 1)];
}

void FloorPen::begin(Spot at, int colour, bool arrow) {
    strokes_.push_back({{at}, colour, arrow});
    drawing_ = true;
}

void FloorPen::go(Spot to) {
    if (!drawing_) return;
    std::vector<Spot>& points = strokes_.back().points;
    if (strokes_.back().arrow) {
        points.resize(1);
        points.push_back(to);
    } else if (between(points.back(), to) >= kApart) {
        points.push_back(to);
    }
}

void FloorPen::finish() {
    if (!drawing_) return;
    drawing_ = false;
    const std::vector<Spot>& points = strokes_.back().points;
    double furthest = 0;
    for (const Spot& point : points) furthest = (std::max)(furthest, between(points.front(), point));
    if (furthest < kShortest) strokes_.pop_back();
}

void FloorPen::takeBack() {
    drawing_ = false;
    if (!strokes_.empty()) strokes_.pop_back();
}

void FloorPen::clear() {
    drawing_ = false;
    strokes_.clear();
}

void FloorPen::draw(ImDrawList* draw, float scale, const std::function<std::optional<ImVec2>(Spot)>& seen) const {
    const float width = 4.5f * scale, head = 17.0f * scale;
    for (const Stroke& stroke : strokes_) {
        std::vector<ImVec2> line;
        for (const Spot& point : stroke.points) {
            if (const auto at = seen(point)) line.push_back(*at);
        }
        if (line.size() < 2) continue;
        const ImVec2 tip = line.back();
        ImVec2 left, right;
        bool pointed = false;
        if (stroke.arrow) {
            const float x = tip.x - line.front().x, y = tip.y - line.front().y, length = std::hypot(x, y);
            if (length > 1.0f) {
                const float size = (std::min)(head, length * 0.6f);
                const ImVec2 way(x / length, y / length), foot(tip.x - way.x * size, tip.y - way.y * size);
                left = ImVec2(foot.x - way.y * size * 0.55f, foot.y + way.x * size * 0.55f);
                right = ImVec2(foot.x + way.y * size * 0.55f, foot.y - way.x * size * 0.55f);
                line.back() = foot;      // the shaft would show beside the tip
                pointed = true;
            }
        }
        // Dark around it, for a bright floor
        for (const bool under : {true, false}) {
            const ImU32 colour = under ? IM_COL32(0, 0, 0, 150) : awlui::ToU32(FloorPen::colour(stroke.colour));
            const float thick = under ? width + 3.0f * scale : width;
            draw->AddPolyline(line.data(), static_cast<int>(line.size()), colour, ImDrawFlags_None, thick);
            if (!stroke.arrow) {
                for (const ImVec2& end : {line.front(), line.back()}) draw->AddCircleFilled(end, thick * 0.5f, colour);
            }
            if (!pointed) continue;
            if (under) draw->AddTriangle(tip, left, right, colour, 3.0f * scale);
            else draw->AddTriangleFilled(tip, left, right, colour);
        }
    }
}

}  // namespace planner

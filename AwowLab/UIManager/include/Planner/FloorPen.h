#pragma once
#include "Core/Plan/FightPlan.h"

#include <imgui.h>

#include <functional>
#include <optional>
#include <vector>

namespace planner {

// What somebody draws on the floor while they talk about a plan. It lies in the room, so it stays where it is when the
// camera moves. None of it is kept.
class FloorPen {
public:
    using Spot = fight_plan::Spot;
    static constexpr int kColours = 3;
    static ImVec4 colour(int index);

    void begin(Spot at, int colour, bool arrow);
    void go(Spot to);                    // while the button is held
    void finish();                       // a click that went nowhere leaves nothing
    bool drawing() const { return drawing_; }
    void takeBack();
    void clear();
    bool empty() const { return strokes_.empty(); }
    size_t count() const { return strokes_.size(); }

    void draw(ImDrawList* draw, float scale, const std::function<std::optional<ImVec2>(Spot)>& seen) const;

private:
    struct Stroke {
        std::vector<Spot> points;
        int colour = 0;
        bool arrow = false;              // from the first point to the last, with a head
    };
    std::vector<Stroke> strokes_;
    bool drawing_ = false;
};

}  // namespace planner

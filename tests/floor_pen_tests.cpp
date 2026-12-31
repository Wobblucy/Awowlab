#include <catch2/catch_test_macros.hpp>

#include "Planner/FloorPen.h"

using planner::FloorPen;

TEST_CASE("the floor pen keeps lines and arrows, and nothing of a click", "[floor-pen]") {
    FloorPen pen;
    pen.go({5, 5});                      // no button is held
    pen.finish();
    CHECK(pen.empty());

    pen.begin({0, 0}, 0, false);
    CHECK(pen.drawing());
    pen.go({0.1, 0.1});
    pen.finish();
    CHECK(pen.empty());
    CHECK_FALSE(pen.drawing());

    // A circle ends where it began
    pen.begin({0, 0}, 1, false);
    for (const fight_plan::Spot at : {fight_plan::Spot{3, 0}, {3, 3}, {0, 3}, {0, 0}}) pen.go(at);
    pen.finish();
    CHECK(pen.count() == 1);

    // An arrow is only where it ends up, and brought back it is a click
    pen.begin({0, 0}, 2, true);
    pen.go({20, 0});
    pen.go({0.2, 0});
    pen.finish();
    CHECK(pen.count() == 1);
    pen.begin({0, 0}, 2, true);
    pen.go({20, 0});
    pen.finish();
    CHECK(pen.count() == 2);

    // Taken back while it is drawn, the button may still be down
    pen.begin({1, 1}, 0, false);
    pen.go({9, 9});
    pen.takeBack();
    pen.go({12, 9});
    pen.finish();
    CHECK(pen.count() == 2);
    pen.takeBack();
    CHECK(pen.count() == 1);
    pen.clear();
    CHECK(pen.empty());
    pen.takeBack();
    CHECK(pen.empty());
}

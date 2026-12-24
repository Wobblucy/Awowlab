#include "Core/ReplayLayout.h"

#include <catch2/catch_all.hpp>

using replay::ColumnEntry;
using replay::stackColumn;

namespace {
constexpr float kTop = 84.0f;
constexpr float kBottom = 642.0f;
constexpr float kGap = 12.0f;
constexpr float kTitle = 48.0f;

std::vector<replay::PlacedPanel> stack(const std::vector<ColumnEntry>& entries) {
    return stackColumn(0.0f, 450.0f, kTop, kBottom, kGap, kTitle, entries);
}

float heightOf(const replay::PlacedPanel& panel) {
    return panel.max.y - panel.min.y;
}
}  // namespace

TEST_CASE("panels that fit keep their height", "[layout]") {
    const auto placed = stack({{"a", 200.0f, 100.0f}, {"b", 250.0f, 100.0f}});
    CHECK(heightOf(placed[0]) == Catch::Approx(200.0f));
    CHECK(heightOf(placed[1]) == Catch::Approx(250.0f));
}

TEST_CASE("panels shrink to their minimum before going under it", "[layout]") {
    const auto placed = stack({{"a", 400.0f, 246.0f}, {"b", 500.0f, 300.0f}});
    CHECK(heightOf(placed[0]) == Catch::Approx(246.0f));
    CHECK(heightOf(placed[1]) == Catch::Approx(300.0f));
    CHECK(placed[1].max.y == Catch::Approx(kBottom));
}

TEST_CASE("more panels than fit stay above the playback bar", "[layout]") {
    // Meter, Deaths, Raid cooldowns and Minimap at 150% text in a 1600x900
    // window: the Minimap used to fall off the bottom of it
    const std::vector<ColumnEntry> four{{"meter1", 450.0f, 240.0f},
                                        {"deaths", 330.0f, 180.0f},
                                        {"raidcds", 612.0f, 300.0f},
                                        {"minimap", 588.0f, 300.0f}};
    const auto placed = stack(four);
    REQUIRE(placed.size() == four.size());
    CHECK(placed.back().max.y == Catch::Approx(kBottom));
    for (size_t i = 0; i < placed.size(); ++i) {
        INFO(placed[i].key);
        CHECK(heightOf(placed[i]) > kTitle);
        if (i > 0) CHECK(placed[i].min.y == Catch::Approx(placed[i - 1].max.y + kGap));
    }

    // Folding two gives their room to the others
    auto folded = four;
    folded[0].collapsed = folded[1].collapsed = true;
    const auto after = stack(folded);
    CHECK(heightOf(after[0]) == Catch::Approx(kTitle));
    CHECK(heightOf(after[2]) > heightOf(placed[2]));
}

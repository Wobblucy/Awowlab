#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "AwlUI/Format.h"
#include "AwlUI/Theme.h"
#include "imgui.h"

// awlui is the UI kit every panel draws through. These pin the shared
// formatting so moving a panel onto it can't quietly change what it shows.

TEST_CASE("formatAmount uses K/M/B with one decimal, truncated", "[awlui][format]") {
    using awlui::format::formatAmount;
    CHECK(formatAmount(0) == "0");
    CHECK(formatAmount(999) == "999");
    CHECK(formatAmount(1000) == "1.0K");
    CHECK(formatAmount(1599) == "1.5K");
    CHECK(formatAmount(250000) == "250.0K");
    CHECK(formatAmount(1500000) == "1.5M");
    CHECK(formatAmount(2750000000) == "2.7B");
}

TEST_CASE("formatPerSecond uses K/M with one decimal, rounded", "[awlui][format]") {
    using awlui::format::formatPerSecond;
    CHECK(formatPerSecond(950.0f) == "950");
    CHECK(formatPerSecond(950.6f) == "951");
    CHECK(formatPerSecond(999.6f) == "1.0K");
    CHECK(formatPerSecond(12345.0f) == "12.3K");
    CHECK(formatPerSecond(78960.0f) == "79.0K");
    CHECK(formatPerSecond(999960.0f) == "1.0M");
    CHECK(formatPerSecond(1240000.0f) == "1.2M");
    CHECK(formatPerSecond(1260000.0f) == "1.3M");
}

TEST_CASE("formatTimestamp is MM:SS.mmm and keeps the sign", "[awlui][format]") {
    using awlui::format::formatTimestamp;
    CHECK(formatTimestamp(0) == "00:00.000");
    CHECK(formatTimestamp(65432) == "01:05.432");
    CHECK(formatTimestamp(-1500) == "-00:01.500");
    CHECK(formatTimestamp(3600000) == "60:00.000");
}

TEST_CASE("formatClock is m:ss and keeps the sign before the pull", "[awlui][format]") {
    using awlui::format::formatClock;
    CHECK(formatClock(0) == "0:00");
    CHECK(formatClock(59999) == "0:59");
    CHECK(formatClock(65432) == "1:05");
    CHECK(formatClock(600000) == "10:00");
    CHECK(formatClock(-1500) == "-0:01");
    CHECK(formatClock(-65000) == "-1:05");
}

TEST_CASE("formatDuration is m:ss and never negative", "[awlui][format]") {
    using awlui::format::formatDuration;
    CHECK(formatDuration(95000) == "1:35");
    CHECK(formatDuration(-4000) == "0:00");
}

// --- Game names ----------------------------------------------------------------

#include "AwlUI/Names.h"

TEST_CASE("signed figures carry their sign", "[awlui][format]") {
    using namespace awlui::format;
    const std::string minus = "-";
    CHECK(formatSignedAmount(1500000.0) == "+1.5M");
    CHECK(formatSignedAmount(-3400.0) == minus + "3.4K");
    CHECK(formatSigned(2.25, "s") == "+2.2s");
    CHECK(formatSigned(-0.5) == minus + "0.5");
    CHECK(formatSigned(-0.04, "s") == "0.0s");
    CHECK(formatSigned(0.0) == "0.0");
    CHECK(formatSignedWhole(-0.2) == "0");
    CHECK(formatSignedWhole(3.0) == "+3");
    CHECK(formatSignedWhole(-2.0) == minus + "2");
    CHECK(formatSignedPercent(25.0, 200.0) == "+12.5%");
    CHECK(formatSignedPercent(5.0, 0.0).empty());
}

TEST_CASE("formatAbout is seconds under a minute, m:ss over", "[awlui][format]") {
    using awlui::format::formatAbout;
    CHECK(formatAbout(6700) == "~6.7s");
    CHECK(formatAbout(154000) == "~2:34");
}

TEST_CASE("text helpers: file names, trimming, lower case", "[awlui][format]") {
    using namespace awlui::format;
    CHECK(fileName(R"(D:\Games\AwowLab\review.zip)") == "review.zip");
    CHECK(fileName("logs/WoWCombatLog.txt") == "WoWCombatLog.txt");
    CHECK(fileName("plain") == "plain");
    CHECK(trimmed("  https://www.warcraftlogs.com/reports/abc \r\n") == "https://www.warcraftlogs.com/reports/abc");
    CHECK(trimmed(" \t ").empty());
    CHECK(lower("Eye Beam") == "eye beam");
}

TEST_CASE("player names split into name and realm", "[awlui][format]") {
    using namespace awlui::format;
    CHECK(playerName("Kirrow-Zul'jin-US") == "Kirrow");
    CHECK(playerRealm("Kirrow-Zul'jin-US") == "Zul'jin");
    CHECK(playerRealm("Kirrow-Area52") == "Area52");
    CHECK(playerName("Kirrow") == "Kirrow");
    CHECK(playerRealm("Kirrow").empty());
}

TEST_CASE("difficulty keys depend on which numbering the id is in", "[awlui][names]") {
    using awlui::names::difficultyKey;
    using awlui::names::DifficultyIds;
    // 5 is Mythic to WarcraftLogs but 10-player heroic to the game
    CHECK(std::string(difficultyKey(5, DifficultyIds::WarcraftLogs)) == "difficulty.mythic");
    CHECK(std::string(difficultyKey(5, DifficultyIds::Game)) == "difficulty.10_heroic");
    CHECK(std::string(difficultyKey(10, DifficultyIds::WarcraftLogs)) == "difficulty.mythic_keystone");
    CHECK(std::string(difficultyKey(8, DifficultyIds::Game)) == "difficulty.mythic_keystone");
    CHECK(std::string(difficultyKey(16, DifficultyIds::Game)) == "difficulty.mythic");
    CHECK(std::string(difficultyKey(999, DifficultyIds::Game)) == "difficulty.unknown");
    CHECK(std::string(difficultyKey(2, DifficultyIds::WarcraftLogs)) == "difficulty.unknown");
}

// --- Components, drawn without a window ------------------------------------------

#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Map.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"

#include <functional>

namespace {

// Runs `draw` inside one ImGui frame on a context with no renderer. ImGui
// asserts on mismatched Begin/End and push/pop, which this catches.
void drawFrames(const std::function<void(int)>& draw, int frames = 3) {
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    for (int frame = 0; frame < frames; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(800, 600));
        ImGui::Begin("host");
        draw(frame);
        ImGui::End();
        ImGui::Render();
    }
    ImGui::DestroyContext(context);
}

}  // namespace

TEST_CASE("text roles, tooltips and layout draw cleanly", "[awlui][components]") {
    drawFrames([](int) {
        awlui::Text(awlui::TextRole::Display, "Display %d", 1);
        awlui::Heading("Heading");
        awlui::Subheading("Subheading");
        awlui::Label("Label");
        awlui::Muted("Muted");
        awlui::TextWrapped(awlui::TextRole::Body, "Wrapped %s", "text");
        awlui::TextStatus(awlui::Status::Error, "Error %d", 2);
        awlui::ItemTooltip("tooltip");
        awlui::HelpMarker("help");
        awlui::Gap();
        awlui::SectionHeading("Section");
        if (awlui::BeginCard("card")) {
            awlui::Muted("inside");
        }
        awlui::EndCard();
        awlui::SameLineGap();
        awlui::Muted("after");
    });
}

TEST_CASE("text roles fall back to the current font when none are loaded", "[awlui][components]") {
    awlui::theme::setFonts({});
    drawFrames([](int) {
        awlui::Heading("No fonts loaded");
    });
}

TEST_CASE("dialogs open, draw and close", "[awlui][components]") {
    bool confirmShown = false;
    bool dialogShown = false;
    drawFrames([&](int frame) {
        if (frame == 0) awlui::OpenModal("confirm");
        const awlui::ConfirmResult result =
            awlui::Confirm("confirm", "Delete?", "This removes it.", "Delete", "Cancel", true);
        CHECK(result == awlui::ConfirmResult::None);
        confirmShown = confirmShown || ImGui::IsPopupOpen("###confirm");

        if (frame == 0) awlui::OpenModal("dialog");
        if (awlui::BeginModal("dialog", "Settings", ImVec2(5000, 5000))) {
            dialogShown = true;
            // Never larger than the window allows
            CHECK(ImGui::GetWindowSize().x <= 1280.0f * 0.9f + 1.0f);
            awlui::Muted("body");
            awlui::EndModal();
        }
    });
    CHECK(confirmShown);
    CHECK(dialogShown);
}

TEST_CASE("progress, banners and tables draw cleanly", "[awlui][components]") {
    drawFrames([](int) {
        CHECK_FALSE(awlui::ProgressCard("Loading", "Fetching events", 0.4f, "Cancel"));
        CHECK_FALSE(awlui::ProgressCard("Scanning", "Reading the log", -1.0f));
        CHECK_FALSE(awlui::Banner(awlui::Status::Warning, "Points are low", "Dismiss"));
        CHECK_FALSE(awlui::Banner(awlui::Status::Info, "Plain"));

        const awlui::Column columns[] = {
            {"Fight", 0.0f, true, true},
            {"Duration", 80.0f, true, false, true},
            {"Cached", 60.0f, false},
        };
        if (awlui::BeginDataTable("fights", columns, 3, ImVec2(600, 200))) {
            int column = -1;
            bool ascending = false;
            if (awlui::DataTableSortChanged(&column, &ascending)) {
                CHECK(column == 0);
            }
            awlui::DataTableEmptyRow("No fights");
            awlui::EndDataTable();
        }
    });
}

TEST_CASE("layout wrappers, split and pair bars draw cleanly", "[awlui][components]") {
    drawFrames([](int frame) {
        const float s = awlui::Scale();
        CHECK(s > 0.0f);
        const ImVec2 at = awlui::Cursor();
        awlui::MoveTo(ImVec2(at.x + 10.0f, at.y));
        CHECK(awlui::Cursor().x == at.x + 10.0f);
        awlui::PushId("ids");
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        awlui::BeginDisabled(true);
        CHECK_FALSE(awlui::HitArea("##hit", ImVec2(40.0f, 20.0f)));
        awlui::EndDisabled();
        awlui::PopSpacing();
        awlui::PopId();

        const char* tabs[] = {"One", "Two"};
        int active = 0;
        awlui::CountTabs("##tabs", tabs, nullptr, 2, &active, nullptr, 400.0f);
        CHECK(awlui::CountTabsHeight() > 0.0f);

        const awlui::SplitPart parts[] = {{"Burst 1.0M", 1000000.0, awlui::theme::DeltaWorse},
                                          {"Filler 0.5M", 500000.0, awlui::theme::TextMuted}};
        const float width = awlui::SplitBarWidth("Missing 1.5M", parts, 2, 200.0f);
        CHECK(width > 200.0f);
        awlui::SplitBar(awlui::Cursor(), "Missing 1.5M", parts, 2, 200.0f);
        awlui::PairBar("DPS", 120.0, 100.0, "120", "100", awlui::theme::Accent, true, 500.0f);

        awlui::BeginArea("##area", ImVec2(300.0f, 80.0f), ImVec2(8.0f, 8.0f), true);
        for (int i = 0; i < 10; ++i) awlui::Hint("A hint long enough to wrap inside the area");
        awlui::Bullet("one entry");
        awlui::TextIn(awlui::TextRole::Body, awlui::theme::Warn, "warned", true);
        awlui::FadeAreaBottom(20.0f, awlui::theme::Surface0);
        awlui::EndArea();

        if (frame == 0) awlui::OpenMenu("##panel");
        if (awlui::BeginPanelPopup("##panel", 200.0f, 8.0f)) awlui::EndPanelPopup();
        // Asked from the page, the way pages ask
        CHECK(awlui::AnyMenuOpen());
        CHECK_FALSE(awlui::KeysFree());
        CHECK(awlui::DeltaColour(1.0, true).x == awlui::theme::DeltaBetter.x);
        CHECK(awlui::DeltaColour(1.0, false).x == awlui::theme::DeltaWorse.x);
    });
}

TEST_CASE("a pull axis maps time to x and back, clamped", "[awlui][timeline]") {
    awlui::PullAxis axis;
    axis.x0 = 100.0f;
    axis.x1 = 1100.0f;
    axis.lengthMs = 200000;
    CHECK(axis.xAt(0) == 100.0f);
    CHECK(axis.xAt(100000) == 600.0f);
    CHECK(axis.xAt(400000) == 1100.0f);   // past the end
    CHECK(axis.xAt(-5000) == 100.0f);
    CHECK(axis.msAt(600.0f) == 100000);
    CHECK(axis.msAt(50.0f) == 0);
}

TEST_CASE("time rows, lanes and ledgers draw cleanly", "[awlui][timeline][components]") {
    drawFrames([](int) {
        awlui::PullAxis axis;
        // The host window is 800 wide: too narrow for a track
        CHECK_FALSE(awlui::MakePullAxis(0.0f, 800.0f, 96000, 120.0f, &axis));
        REQUIRE(awlui::MakePullAxis(0.0f, 1500.0f, 96000, 120.0f, &axis));
        CHECK(axis.x0 == 640.0f);
        CHECK(axis.x1 == 1380.0f);

        awlui::TimeAxis(axis, 10.0f, 24.0f, 30000);
        const int32_t starts[] = {40000, 70000};
        awlui::PhaseBands(axis, 34.0f, 200.0f, starts, 2);
        const int32_t ticks[] = {2000, 22000, 42000};
        CHECK(awlui::TrackTicks(axis, 40.0f, 28.0f, ticks, 3, true) == -1);
        awlui::TrackSpan spans[2];
        spans[0].startMs = 0;
        spans[0].endMs = 40000;
        spans[0].label = "P1";
        spans[1].startMs = 40000;
        spans[1].endMs = 96000;
        awlui::TrackSpans(axis, 70.0f, 22.0f, spans, 2, 14.0f);
        const float damage[] = {1.0f, 3.0f, 2.0f, 5.0f};
        awlui::TrackArea(axis, 92.0f, 44.0f, damage, 4, 5000, 5.0f, awlui::theme::RefSeries);
        awlui::TrackLane("Phases", "2 of 2 fired", axis, 0.0f, 1500.0f, 140.0f, 22.0f);
        CHECK(awlui::TrackHoverMs(axis, 34.0f, 200.0f) == -1);
        awlui::TrackCursor(axis, 34.0f, 200.0f, 30000);

        const awlui::ColumnLabel labels[] = {{"Spell", 32.0f, false}, {"Casts", 400.0f, true}};
        // Ledgers are drawn with no gap between items
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        awlui::ColumnLabels(labels, 2, 500.0f, 24.0f);
        const awlui::RowState row = awlui::BeginRow("##row", 500.0f, 28.0f, true);
        CHECK_FALSE(row.clicked);
        awlui::CellText(row, 32.0f, 200.0f, awlui::TextRole::Body, "Final Verdict");
        awlui::CellFigure(row, 400.0f, "18");
        const ImTextureID none[] = {ImTextureID{}, ImTextureID{}, ImTextureID{}};
        awlui::IconRun(ImVec2(row.min.x + 250.0f, row.min.y + 14.0f), none, 3, 20.0f, 16.0f);
        awlui::EndRow();
        CHECK(awlui::Cursor().y == row.max.y);
        const auto check = awlui::CheckLine("##check", false, "Globals per minute", "Over 60", "94.0", "Step 1",
                                            true, 500.0f, 44.0f);
        CHECK_FALSE(check.fixClicked);
        awlui::PopSpacing();
    });
}

TEST_CASE("a grid step gives three to five lines", "[awlui][timeline]") {
    CHECK(awlui::GapGridStep(-8000000.0, 0.0) == 2000000.0);
    CHECK(awlui::GapGridStep(0.0, 450.0) == 200.0);
    CHECK(awlui::GapGridStep(-3.0, 3.0) == 2.0);
}

TEST_CASE("the gap chart, links, bars, insets and the path map draw cleanly", "[awlui][timeline][components]") {
    drawFrames([](int) {
        awlui::PullAxis axis;
        axis.x0 = 100.0f;
        axis.x1 = 700.0f;
        axis.lengthMs = 60000;
        // A gap that crosses zero twice, and one that never moves
        const int32_t times[] = {10000, 20000, 30000, 40000, 50000, 60000};
        const double crossing[] = {-200.0, 300.0, -500.0, -900.0, 100.0, 50.0};
        awlui::GapSeries series;
        series.timesMs = times;
        series.values = crossing;
        series.count = 6;
        series.bandFromMs = 20000;
        series.bandToMs = 40000;
        awlui::TrackGap(axis, 10.0f, 150.0f, series);
        const double flat[] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        series.values = flat;
        awlui::TrackGap(axis, 170.0f, 150.0f, series);
        awlui::TrackLink links[1];
        links[0].fromMs = 10000;
        links[0].toMs = 15000;
        awlui::TrackLinks(axis, 330.0f, 350.0f, links, 1);

        awlui::DeltaBar(ImVec2(0.0f, 360.0f), ImVec2(200.0f, 380.0f), -5.0, 10.0, true);
        awlui::DeltaBar(ImVec2(0.0f, 380.0f), ImVec2(200.0f, 400.0f), 5.0, 10.0, false);
        awlui::DeltaBar(ImVec2(0.0f, 400.0f), ImVec2(200.0f, 420.0f), 0.0, 0.0, true);

        awlui::BeginInset("##inset", 400.0f);
        awlui::Muted("inside");
        awlui::EndInset();

        const float xs[] = {0.0f, 5.0f, 9.0f};
        const float ys[] = {0.0f, -4.0f, 6.0f};
        const int32_t when[] = {0, 1000, 2000};
        const awlui::MapPath paths[] = {{xs, ys, when, 3, awlui::theme::RefSeries, "Aurelith"},
                                        {ys, xs, when, 3, awlui::theme::Accent, "You"}};
        awlui::PathMap(ImVec2(0.0f, 430.0f), ImVec2(400.0f, 590.0f), paths, 2, true, -1, 0);
        awlui::PathMap(ImVec2(400.0f, 430.0f), ImVec2(800.0f, 590.0f), paths, 2, false, 1500, 1000);
    });
}

TEST_CASE("Animate approaches its target and settles", "[awlui][motion]") {
    float last = 0.0f;
    drawFrames([&](int frame) {
        last = awlui::Animate(ImGui::GetID("fade"), frame == 0 ? 0.0f : 1.0f);
    }, 120);
    CHECK(last == 1.0f);
    CHECK(awlui::easeOutCubic(0.0f) == 0.0f);
    CHECK(awlui::easeOutCubic(1.0f) == 1.0f);
}

TEST_CASE("BeginCentered centres its contents from the second frame", "[awlui][components]") {
    float left = 0.0f;
    drawFrames([&](int) {
        awlui::BeginCentered("row");
        ImGui::Dummy(ImVec2(200.0f, 10.0f));
        left = ImGui::GetItemRectMin().x;
        awlui::EndCentered();
        awlui::ShowTooltip("tip");
    });
    // Host window is 800 wide with default padding, so the 200 wide item
    // lands near the middle once the width is known
    CHECK(left > 250.0f);
    CHECK(left < 350.0f);
}

// --- Colour ---------------------------------------------------------------------

#include "AwlUI/Colour.h"

// Windows paints the title bar in this, right above the app's own bar. The
// figures are read off a screenshot of that bar.
TEST_CASE("The top bar's colour as the screen shows it", "[awlui][colour]") {
    CHECK(awlui::ColourOnScreen(awlui::theme::Surface1) == IM_COL32(0x16, 0x16, 0x1c, 255));
    CHECK(awlui::ColourOnScreen(ImVec4(0.0f, 0.0f, 0.0f, 1.0f)) == IM_COL32(0, 0, 0, 255));
    CHECK(awlui::ColourOnScreen(ImVec4(1.0f, 1.0f, 1.0f, 1.0f)) == IM_COL32(255, 255, 255, 255));
}

TEST_CASE("draw data colours are converted to linear, alpha untouched", "[awlui][colour]") {
    drawFrames([](int) {
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(10, 10),
                                                  IM_COL32(128, 0, 255, 77));
    }, 1);

    // One more frame by hand, so the draw data can be inspected before Render
    // is followed by anything else
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(64.0f, 64.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    ImGui::NewFrame();
    ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(10, 10),
                                                  IM_COL32(128, 0, 255, 77));
    ImGui::Render();
    ImDrawData* data = ImGui::GetDrawData();
    awlui::ConvertDrawDataToLinear(data);

    bool found = false;
    for (int n = 0; n < data->CmdListsCount; ++n) {
        for (const ImDrawVert& v : data->CmdLists[n]->VtxBuffer) {
            const int r = (v.col >> IM_COL32_R_SHIFT) & 0xFF;
            const int g = (v.col >> IM_COL32_G_SHIFT) & 0xFF;
            const int b = (v.col >> IM_COL32_B_SHIFT) & 0xFF;
            const int a = (v.col >> IM_COL32_A_SHIFT) & 0xFF;
            if (a == 77) {
                found = true;
                CHECK(r == 55);   // sRGB 128 is linear 0.216
                CHECK(g == 0);
                CHECK(b == 255);
            }
        }
    }
    CHECK(found);
    ImGui::DestroyContext(context);
}

TEST_CASE("lane runs join a spell's casts closer than the reach", "[awlui][timeline]") {
    awlui::PullAxis axis;
    axis.x0 = 0.0f;
    axis.x1 = 1000.0f;
    axis.lengthMs = 1000000;   // 1 px a second
    // Spell 1 every 10 s, then a 100 s pause; spell 2 in between
    const int32_t times[] = {0, 5000, 10000, 20000, 120000, 125000};
    const uint64_t kinds[] = {1, 2, 1, 1, 1, 2};
    const auto runs = awlui::LaneRuns(axis, times, kinds, 6, 24.0f);
    REQUIRE(runs.size() == 4);
    CHECK(runs[0].firstMs == 0);
    CHECK(runs[0].members == std::vector<int>{0, 2, 3});
    CHECK(runs[1].members == std::vector<int>{1});
    CHECK(runs[2].members == std::vector<int>{4});
    CHECK(runs[3].members == std::vector<int>{5});
    // A reach past the pause folds spell 1 into one run
    CHECK(awlui::LaneRuns(axis, times, kinds, 6, 200.0f).size() == 2);
}

TEST_CASE("lane rows leave an icon without room off the rows", "[awlui][timeline]") {
    awlui::PullAxis axis;
    axis.x0 = 0.0f;
    axis.x1 = 1000.0f;
    axis.lengthMs = 1000000;
    std::vector<awlui::LaneIcon> icons(3);
    for (auto& icon : icons) icon.ms = 100000;   // all at one moment
    CHECK(awlui::LaneRows(axis, icons.data(), 3, 20.0f, -4.0f, 2) == 2);
    CHECK(icons[0].row == 0);
    CHECK(icons[1].row == 1);
    CHECK(icons[2].row == -1);
    CHECK(awlui::LaneOverflow(icons.data(), 3) == 1);
}

// --- Pieces for the forms, lists and frames still to move -------------------------

#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwluiTestInput.h"

#include <cmath>
#include <cstring>

using awlui_test::clickAt;
using awlui_test::runFrames;
using awlui_test::tapKey;
using awlui_test::typeText;

TEST_CASE("countdowns, typed times and colour codes", "[awlui][format]") {
    using namespace awlui::format;
    CHECK(formatCountdown(65000) == "1:05");
    CHECK(formatCountdown(12400) == "12");
    CHECK(formatCountdown(4200) == "4.2");
    CHECK(formatCountdown(300) == "0.3");
    CHECK(formatCountdown(-500) == "0.0");

    int32_t ms = -1;
    CHECK(parseClock("1:05", &ms));
    CHECK(ms == 65000);
    CHECK(parseClock("65", &ms));
    CHECK(ms == 65000);
    CHECK(parseClock("0:05.5", &ms));
    CHECK(ms == 5500);
    CHECK(parseClock("-0:30", &ms));
    CHECK(ms == -30000);
    ms = 7;
    CHECK_FALSE(parseClock("1:5x", &ms));
    CHECK_FALSE(parseClock("1:75", &ms));
    CHECK_FALSE(parseClock("", &ms));
    CHECK(ms == 7);

    const ImVec4 colour(0.2f, 0.55f, 0.9f, 0.5f);
    CHECK(colourHex(colour) == "#338ce6");
    ImVec4 back(0.0f, 0.0f, 0.0f, 0.5f);
    REQUIRE(parseColourHex(colourHex(colour).c_str(), &back));
    CHECK(std::fabs(back.x - colour.x) <= 1.0f / 255.0f);
    CHECK(std::fabs(back.y - colour.y) <= 1.0f / 255.0f);
    CHECK(std::fabs(back.z - colour.z) <= 1.0f / 255.0f);
    CHECK(back.w == 0.5f);
    CHECK(parseColourHex("FF8800", &back));
    CHECK_FALSE(parseColourHex("#ff88", &back));
    CHECK_FALSE(parseColourHex("#ff880z", &back));
}

TEST_CASE("a pull axis over a window starts at its own time", "[awlui][timeline]") {
    awlui::PullAxis axis;
    axis.x0 = 100.0f;
    axis.x1 = 1100.0f;
    axis.lengthMs = 10000;
    axis.startMs = 30000;
    CHECK(axis.xAt(30000) == 100.0f);
    CHECK(axis.xAt(35000) == 600.0f);
    CHECK(axis.xAt(0) == 100.0f);   // before the window
    CHECK(axis.msAt(1100.0f) == 40000);
    CHECK(axis.msAt(600.0f) == 35000);
    // A whole pull starts at 0, as before
    axis.startMs = 0;
    CHECK(axis.xAt(5000) == 600.0f);
    CHECK(axis.msAt(600.0f) == 5000);
}

TEST_CASE("time areas at their own times draw, and refuse times out of order", "[awlui][timeline]") {
    runFrames(nullptr, [](int) {
        awlui::PullAxis axis;
        axis.x0 = 100.0f;
        axis.x1 = 700.0f;
        axis.lengthMs = 30000;
        axis.startMs = 50000;
        awlui::TimeAxis(axis, 10.0f, 24.0f, 60000, 80000);
        ImDrawList* draw = ImGui::GetWindowDrawList();

        const int before = draw->VtxBuffer.Size;
        awlui::TrackArea(axis, 40.0f, 60.0f, nullptr, nullptr, 0, 1.0f, awlui::theme::Success);
        CHECK(draw->VtxBuffer.Size == before);

        const int32_t one[] = {60000};
        const float oneValue[] = {0.5f};
        awlui::TrackArea(axis, 40.0f, 60.0f, one, oneValue, 1, 1.0f, awlui::theme::Success);
        CHECK(draw->VtxBuffer.Size > before);

        int32_t times[300];
        float health[300];
        for (int i = 0; i < 300; ++i) {
            times[i] = 50000 + i * 100;
            health[i] = 0.5f + 0.5f * std::sin(static_cast<float>(i) * 0.05f);
        }
        const ImVec4 low = awlui::theme::Danger;
        awlui::TrackArea(axis, 40.0f, 60.0f, times, health, 300, 1.0f, awlui::theme::Success, 0.16f, &low, 0.35f);
        awlui::TrackArea(axis, 40.0f, 60.0f, times, health, 300, 1.0f, awlui::theme::Success);

        const int32_t backwards[] = {60000, 55000, 70000};
        const float values[] = {0.2f, 0.5f, 0.9f};
        const int drawn = draw->VtxBuffer.Size;
        awlui::TrackArea(axis, 40.0f, 60.0f, backwards, values, 3, 1.0f, awlui::theme::Success);
        CHECK(draw->VtxBuffer.Size == drawn);
    }, 2);
}

TEST_CASE("readings closer than a pixel share one point of a time area", "[awlui][timeline]") {
    // Ten thousand health readings over 100 px: drawn one by one they would
    // pile their fills into solid stripes
    std::vector<int32_t> times(10000);
    std::vector<float> health(10000);
    for (int i = 0; i < 10000; ++i) {
        times[static_cast<size_t>(i)] = i * 3;
        health[static_cast<size_t>(i)] = (i % 7 == 0) ? 0.2f : 0.9f;
    }
    int dense = 0;
    int sparse = 0;
    runFrames(nullptr, [&](int) {
        awlui::PullAxis axis;
        axis.x0 = 100.0f;
        axis.x1 = 200.0f;
        axis.lengthMs = 30000;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        int before = draw->VtxBuffer.Size;
        awlui::TrackArea(axis, 40.0f, 60.0f, times.data(), health.data(), 10000, 1.0f, awlui::theme::Success);
        dense = draw->VtxBuffer.Size - before;

        // One reading a pixel: the same number of pieces
        std::vector<int32_t> spaced;
        std::vector<float> values;
        for (int x = 0; x <= 100; ++x) {
            spaced.push_back(x * 300);
            values.push_back(0.2f);
        }
        before = draw->VtxBuffer.Size;
        awlui::TrackArea(axis, 40.0f, 60.0f, spaced.data(), values.data(), static_cast<int>(spaced.size()), 1.0f,
                         awlui::theme::Success);
        sparse = draw->VtxBuffer.Size - before;
    }, 2);
    CHECK(dense > 0);
    CHECK(dense <= sparse + 64);
}

TEST_CASE("a form slider steps with the arrows and clamps", "[awlui][forms]") {
    float value = 1.0f;
    const float reset = 1.5f;
    awlui::SliderSpec spec;
    spec.lo = 0.0f;
    spec.hi = 3.0f;
    spec.step = 0.5f;
    spec.fmt = "%.1f yd";
    spec.width = 300.0f;
    spec.resetTo = &reset;
    float afterSteps = -1.0f;
    float afterShift = -1.0f;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2 || frame == 4 || frame == 6) tapKey(io, ImGuiKey_RightArrow);
        if (frame == 10 || frame == 12) tapKey(io, ImGuiKey_RightArrow, true);
        if (frame == 16) tapKey(io, ImGuiKey_Delete);
    }, [&](int frame) {
        if (frame == 0) awlui::FocusNext();
        awlui::SliderFloat("##size", &value, spec);
        if (frame == 8) afterSteps = value;
        if (frame == 14) afterShift = value;
    }, 19);
    CHECK(afterSteps == 2.5f);
    CHECK(afterShift == 3.0f);
    CHECK(value == reset);

    runFrames(nullptr, [&](int) {
        // The value column fits the wider end, so it is the same whatever the value
        const float w = awlui::SliderValueWidth(spec);
        CHECK(w >= awlui::TextWidth(awlui::TextRole::NumberSmall, "3.0 yd"));
        CHECK(w >= awlui::TextWidth(awlui::TextRole::NumberSmall, "0.0 yd"));
        int whole = 7;
        awlui::SliderSpec ints;
        ints.lo = 0.0f;
        ints.hi = 10.0f;
        ints.fmt = "%.0f";
        awlui::SliderInt("##count", &whole, ints);
        CHECK(whole == 7);
    }, 2);
}

TEST_CASE("a form row reports its value column and grows for a hint", "[awlui][forms]") {
    runFrames(nullptr, [](int) {
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        awlui::FormRowSpec plain;
        plain.label = "Size";
        plain.labelWidth = 168.0f;
        plain.indent = 1;
        const ImVec2 start = awlui::Cursor();
        const awlui::FormRowFrame row = awlui::FormRow(plain, 600.0f);
        CHECK(row.value.x == start.x + 168.0f + 24.0f);
        CHECK(row.max.y - row.min.y == awlui::theme::FormRowHeight);
        CHECK(awlui::Cursor().y == row.max.y);

        awlui::BeginRowValue(row);
        awlui::Button("Pick");
        awlui::EndRowValue();
        CHECK(awlui::Cursor().x == start.x);
        CHECK(awlui::Cursor().y == row.max.y);

        awlui::FormRowSpec hinted = plain;
        hinted.label = "Radius";
        hinted.indent = 0;
        hinted.hint = "How far from the target the circle reaches, in yards.";
        const awlui::FormRowFrame tall = awlui::FormRow(hinted, 600.0f);
        const float noteW = 600.0f - 168.0f;
        const float grown = awlui::theme::SpaceXS +
                            awlui::WrappedHeight(awlui::TextRole::Caption, hinted.hint, noteW,
                                                 awlui::LineHeight(awlui::TextRole::Caption));
        CHECK(std::fabs((tall.max.y - tall.min.y) - (awlui::theme::FormRowHeight + grown)) < 0.01f);
        CHECK_FALSE(tall.reverted);
        awlui::PopSpacing();
    }, 2);
}

#if AWOWLAB_UI_CAPTURE
TEST_CASE("a form row's revert link only works for the user's own value", "[awlui][forms]") {
    bool userReverted = false;
    bool defaultReverted = false;
    ImVec2 rowMiddle(0.0f, 0.0f);
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) io.AddMousePosEvent(rowMiddle.x, rowMiddle.y);
        if (frame == 3) awlui_test::clickItem(io, "Use the role");
    }, [&](int) {
        awlui::FormRowSpec mine;
        mine.label = "Colour";
        mine.source = "Yours";
        mine.sourceIsUser = true;
        mine.revertLabel = "Use the role";
        const awlui::FormRowFrame row = awlui::FormRow(mine, 600.0f);
        rowMiddle = ImVec2((row.min.x + row.max.x) * 0.5f, (row.min.y + row.max.y) * 0.5f);
        awlui::BeginRowValue(row);
        awlui::Button("Value");
        awlui::EndRowValue();
        userReverted = userReverted || row.reverted;

        awlui::FormRowSpec inherited = mine;
        inherited.label = "Shape";
        inherited.source = "Default";
        inherited.sourceIsUser = false;
        const awlui::FormRowFrame other = awlui::FormRow(inherited, 600.0f);
        awlui::BeginRowValue(other);
        awlui::Button("Other");
        awlui::EndRowValue();
        defaultReverted = defaultReverted || other.reverted;
    }, 7);
    CHECK(userReverted);
    CHECK_FALSE(defaultReverted);
}

TEST_CASE("a combo skips captions and disabled items", "[awlui][forms]") {
    const awlui::ComboItem items[] = {
        {"Built in", nullptr, true, nullptr, nullptr, true},
        {"Sphere", "Taken by tanks", false, "Taken", nullptr, false},
        {"Cube", "A box", true, nullptr, nullptr, false},
        {"Cone", nullptr, true, nullptr, nullptr, false},
    };
    int current = -1;
    runFrames([&](int frame, ImGuiIO& io) {
        // Tab to it, as the keys reach it
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) tapKey(io, ImGuiKey_Enter);
        if (frame == 7) tapKey(io, ImGuiKey_DownArrow);
        if (frame == 9) tapKey(io, ImGuiKey_UpArrow);
        if (frame == 11) tapKey(io, ImGuiKey_Enter);
    }, [&](int) {
        awlui::Combo("Shape", &current, items, 4);
    }, 15);
    CHECK(current == 2);

    int picked = 3;
    bool opened = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) awlui_test::pointItem(io, "Shape");
        if (frame == 2) awlui_test::clickItem(io, "Shape");
        if (frame == 5) awlui_test::pointItem(io, "Sphere");
        if (frame == 6) awlui_test::clickItem(io, "Sphere");
    }, [&](int) {
        awlui::Combo("Shape", &picked, items, 4);
        opened = opened || awlui::AnyMenuOpen();
    }, 10);
    CHECK(opened);
    CHECK(picked == 3);
}

TEST_CASE("Esc closes a menu without reaching the page behind it", "[awlui][forms]") {
    const awlui::ComboItem items[] = {{"One", nullptr, true, nullptr, nullptr, false},
                                      {"Two", nullptr, true, nullptr, nullptr, false}};
    int current = 0;
    int left = 0;
    std::vector<bool> open;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) awlui_test::pointItem(io, "Shape");
        if (frame == 2) awlui_test::clickItem(io, "Shape");
        if (frame == 6) tapKey(io, ImGuiKey_Escape);
        if (frame == 12) tapKey(io, ImGuiKey_Escape);
    }, [&](int frame) {
        // Pages ask before their controls draw and after
        if (awlui::KeyPressed(ImGuiKey_Escape)) left = left ? left : frame;
        awlui::Combo("Shape", &current, items, 2);
        if (awlui::KeyPressed(ImGuiKey_Escape)) left = left ? left : frame;
        open.push_back(awlui::AnyMenuOpen());
    }, 16);
    CHECK(open[5]);
    CHECK_FALSE(open[8]);
    CHECK(left >= 12);  // the second press is the page's
}

TEST_CASE("a key a row takes doesn't reach the scene", "[awlui][layout]") {
    int row = 0;
    int scene = 0;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1 || frame == 5) tapKey(io, ImGuiKey_Space);
    }, [&](int frame) {
        const bool cursor = frame < 4;
        if (cursor && awlui::RowKeyPressed(ImGuiKey_Space)) ++row;
        if (awlui::SceneKeyPressed(ImGuiKey_Space)) ++scene;
    }, 9);
    CHECK(row == 1);
    CHECK(scene == 1);  // the press with no row under the cursor
}

TEST_CASE("buttons grow with the text size", "[awlui][components]") {
    ImVec2 size[2];
    float width[2] = {};
    drawFrames([&](int frame) {
        ImGui::GetIO().FontGlobalScale = frame == 0 ? 1.0f : 1.5f;
        awlui::Button("Open", awlui::ButtonVariant::Primary);
        size[frame] = ImGui::GetItemRectSize();
        width[frame] = awlui::ButtonWidth("Open");
        ImGui::GetIO().FontGlobalScale = 1.0f;
    }, 2);
    CHECK(size[0].y == 28.0f);
    CHECK(size[1].y == 42.0f);
    CHECK(size[1].x == width[1]);
}

TEST_CASE("a check on a ledger line toggles without clicking the line", "[awlui][ledger]") {
    bool checked = false;
    bool toggled = false;
    bool lineClicked = false;
    bool laterClicked = false;
    ImVec2 min(0.0f, 0.0f);
    ImVec2 max(0.0f, 0.0f);
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) clickAt(io, ImVec2(min.x + 14.0f, (min.y + max.y) * 0.5f));
        if (frame == 5) clickAt(io, ImVec2(min.x + 200.0f, (min.y + max.y) * 0.5f));
    }, [&](int frame) {
        awlui::LedgerLineSpec line;
        line.text = "Arcane Orbs";
        line.checked = &checked;
        line.source = "Yours";
        line.sourceIsUser = true;
        line.revertLabel = "Use the role";
        const awlui::LedgerLineResult result = awlui::LedgerLine("##line", line, nullptr, 0, 500.0f, 28.0f);
        min = result.min;
        max = result.max;
        if (result.checkToggled) {
            toggled = true;
            checked = !checked;
        }
        if (frame < 5) lineClicked = lineClicked || result.clicked;
        else laterClicked = laterClicked || result.clicked;
    }, 8);
    CHECK(toggled);
    CHECK(checked);
    CHECK_FALSE(lineClicked);
    CHECK(laterClicked);
}

TEST_CASE("a ledger line draws each figure in its own colour when given", "[awlui][ledger]") {
    // Magenta, which nothing else in the line uses
    const ImU32 marked = IM_COL32(255, 0, 255, 255);
    auto countMarked = [marked](bool coloured) {
        int found = 0;
        drawFrames([&](int frame) {
            const char* figures[] = {"-157.3K", "45%"};
            const ImVec4 colours[] = {ImVec4(1.0f, 0.0f, 1.0f, 1.0f), awlui::theme::TextSecondary};
            awlui::FigureColumn columns[] = {{"Amount", 70.0f}, {"HP", 40.0f}};
            awlui::LedgerLineSpec line;
            line.text = "Noxious Ground";
            line.figures = figures;
            line.figureColours = coloured ? colours : nullptr;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const int before = draw->VtxBuffer.Size;
            awlui::LedgerLine("##hit", line, columns, 2, 400.0f, 24.0f);
            if (frame != 2) return;
            for (int i = before; i < draw->VtxBuffer.Size; ++i) {
                if (draw->VtxBuffer[i].col == marked) ++found;
            }
        });
        return found;
    };
    CHECK(countMarked(true) > 0);
    CHECK(countMarked(false) == 0);
}

TEST_CASE("a click on empty space inside an area counts as the background", "[awlui][layout]") {
    bool onBackground = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) clickAt(io, ImVec2(150.0f, 150.0f));
    }, [&](int) {
        awlui::MoveTo(ImVec2(100.0f, 100.0f));
        awlui::BeginArea("##inside", ImVec2(200.0f, 200.0f));
        awlui::Muted("text");
        awlui::EndArea();
        if (awlui::BackgroundClicked()) onBackground = true;
    }, 6);
    CHECK(onBackground);
}

TEST_CASE("a glyph row moves its choice with the keys and skips disabled cells", "[awlui][forms]") {
    const char* names[] = {"Circle", "Square", "Cone", "Line", "Star", "Ring"};
    const bool enabled[] = {true, true, false, true, true, true};
    int current = 4;
    int afterTwo = -1;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2 || frame == 4) tapKey(io, ImGuiKey_RightArrow);
        if (frame == 8) tapKey(io, ImGuiKey_End);
    }, [&](int frame) {
        if (frame == 0) awlui::FocusNext();
        awlui::GlyphRow("##shapes", awlui::ShapeGlyphFn, 6, names, &current, 0.0f, enabled);
        if (frame == 6) afterTwo = current;
        CHECK(awlui::GlyphRowWidth(6, 28.0f) == 6.0f * 28.0f + 5.0f * 4.0f);
    }, 11);
    CHECK(afterTwo == 3);   // from the first cell: Square, then past Cone to Line
    CHECK(current == 5);

    // In a menu the row still returns the cell clicked
    int clicked = -1;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 3) awlui_test::clickItem(io, "Line");
    }, [&](int frame) {
        if (frame == 0) awlui::OpenMenu("##glyph_menu");
        if (awlui::BeginMenuPopup("##glyph_menu")) {
            const int hit = awlui::MenuGlyphRow("##menu_shapes", awlui::ShapeGlyphFn, 4, names, 1);
            if (hit >= 0) clicked = hit;
            awlui::EndMenuPopup();
        }
    }, 7);
    CHECK(clicked == 3);
}

TEST_CASE("a done label shows after a click and goes after two seconds", "[awlui][components]") {
    bool shownAfterClick = false;
    bool shownLater = true;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) awlui_test::clickItem(io, "Save");
        if (frame == 6) io.DeltaTime = 1.0f;
        if (frame == 4) shownAfterClick = awlui_test::findItem("Saved", nullptr);
        if (frame == 9) shownLater = awlui_test::findItem("Saved", nullptr);
    }, [&](int) {
        awlui::StripButton buttons[2];
        buttons[0].label = "Cancel";
        buttons[1].label = "Save";
        buttons[1].doneLabel = "Saved";
        awlui::ButtonRow("##footer", buttons, 2, 500.0f, 1);
    }, 10);
    CHECK(shownAfterClick);
    CHECK_FALSE(shownLater);
}

TEST_CASE("a row of buttons: Enter presses the Primary, Cancel at the left", "[awlui][components]") {
    int pressed = -1;
    float cancelX = -1.0f;
    float rowLeft = 0.0f;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) {
            ImVec2 min;
            if (awlui_test::findItem("Cancel", nullptr, &min)) cancelX = min.x;
            tapKey(io, ImGuiKey_Enter);
        }
    }, [&](int) {
        awlui::StripButton buttons[3];
        buttons[0].label = "Cancel";
        buttons[0].shortcut = "Esc";
        buttons[1].label = "Back";
        buttons[2].label = "Next";
        buttons[2].variant = awlui::ButtonVariant::Primary;
        rowLeft = awlui::Cursor().x;
        const int hit = awlui::ButtonRow("##wizard", buttons, 3, 600.0f, 1);
        if (hit >= 0) pressed = hit;
        CHECK(awlui::ButtonRowWidth(buttons, 3) > 0.0f);
    }, 5);
    CHECK(pressed == 2);
    CHECK(cancelX == rowLeft);
}

TEST_CASE("a colour swatch opens its panel and puts the colour back on Esc", "[awlui][forms]") {
    const ImVec4 start(0.2f, 0.4f, 0.6f, 1.0f);
    const ImVec4 fallback(1.0f, 1.0f, 1.0f, 1.0f);
    ImVec4 colour = start;
    bool turnedRed = false;
    bool reset = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) awlui_test::pointItem(io, "Body colour");
        if (frame == 2) awlui_test::clickItem(io, "Body colour");
        if (frame == 5) awlui_test::pointItem(io, "#rrggbb");
        if (frame == 6) awlui_test::clickItem(io, "#rrggbb");
        if (frame == 8) tapKey(io, ImGuiKey_A, false, true);
        if (frame == 10) typeText(io, "#ff0000");
        if (frame == 13) tapKey(io, ImGuiKey_Escape);
        if (frame == 16) awlui_test::pointItem(io, "Body colour");
        if (frame == 17) awlui_test::clickItem(io, "Body colour");
        if (frame == 20) awlui_test::pointItem(io, "Use default");
        if (frame == 21) awlui_test::clickItem(io, "Use default");
    }, [&](int frame) {
        awlui::ColourSwatchSpec spec;
        spec.tooltip = "Body colour";
        spec.defaultColour = &fallback;
        spec.defaultLabel = "Use default";
        const awlui::ColourSwatchResult result = awlui::ColourSwatch("##body", &colour, spec);
        if (frame == 12) turnedRed = colour.x == 1.0f && colour.y == 0.0f && colour.z == 0.0f;
        if (frame == 15) CHECK(colour.x == start.x);
        reset = reset || result.reset;
    }, 25);
    CHECK(turnedRed);
    CHECK(reset);
    CHECK(colour.x == fallback.x);
}

TEST_CASE("a number field keeps typed values in range", "[awlui][forms]") {
    int32_t value = 5;
    awlui::NumberSpec spec;
    spec.lo = 0;
    spec.hi = 20;
    spec.step = 2;
    int32_t afterUp = -1;
    int32_t afterShiftUp = -1;
    int32_t refused = -1;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) tapKey(io, ImGuiKey_UpArrow);
        if (frame == 5) tapKey(io, ImGuiKey_UpArrow, true);
        if (frame == 7) tapKey(io, ImGuiKey_DownArrow, true);
        if (frame == 9) tapKey(io, ImGuiKey_DownArrow);
        if (frame == 11) tapKey(io, ImGuiKey_Enter);
        if (frame == 15) typeText(io, "25");
        if (frame == 17) tapKey(io, ImGuiKey_Enter);
        if (frame == 20) tapKey(io, ImGuiKey_Enter);
        if (frame == 24) typeText(io, "12");
        if (frame == 26) tapKey(io, ImGuiKey_Enter);
    }, [&](int frame) {
        awlui::NumberField("##stacks", &value, spec, 120.0f);
        if (frame == 4) afterUp = value;
        if (frame == 6) afterShiftUp = value;
        if (frame == 19) refused = value;
    }, 29);
    CHECK(afterUp == 7);
    CHECK(afterShiftUp == 20);   // 7 + 20 clamped to the top
    CHECK(refused == 0);         // 20 - 20, then 0 at the bottom; "25" refused
    CHECK(value == 12);

    int32_t clock = 65000;
    awlui::NumberSpec clockSpec;
    clockSpec.hi = 600000;
    clockSpec.clock = true;
    bool shownAsClock = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) shownAsClock = awlui_test::findItem("1:05", nullptr);
        if (frame == 3) tapKey(io, ImGuiKey_Enter);
        if (frame == 7) typeText(io, "1:20");
        if (frame == 9) tapKey(io, ImGuiKey_Enter);
    }, [&](int) {
        awlui::NumberField("##after", &clock, clockSpec, 120.0f);
    }, 12);
    CHECK(shownAsClock);
    CHECK(clock == 80000);
}

TEST_CASE("a number field takes tenths, of a number or of a time", "[awlui][forms]") {
    int32_t yards = 35;
    awlui::NumberSpec spec;
    spec.lo = -50;
    spec.hi = 600;
    spec.step = 5;
    spec.tenths = true;
    bool shown = false;
    int32_t up = 0, typed = 0, refused = 0;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) shown = awlui_test::findItem("3.5", nullptr);
        if (frame == 3) tapKey(io, ImGuiKey_UpArrow);
        if (frame == 5) tapKey(io, ImGuiKey_Enter);
        if (frame == 9) typeText(io, "12,5");
        if (frame == 11) tapKey(io, ImGuiKey_Enter);
        if (frame == 14) tapKey(io, ImGuiKey_Enter);
        if (frame == 18) typeText(io, "1:30");
        if (frame == 20) tapKey(io, ImGuiKey_Enter);
        if (frame == 24) tapKey(io, ImGuiKey_Enter);
        if (frame == 28) typeText(io, "-2.5");
        if (frame == 30) tapKey(io, ImGuiKey_Enter);
    }, [&](int frame) {
        awlui::NumberField("##yards", &yards, spec, 120.0f);
        if (frame == 4) up = yards;
        if (frame == 13) typed = yards;
        if (frame == 23) refused = yards;
    }, 33);
    CHECK(shown);
    CHECK(up == 40);
    CHECK(typed == 125);
    CHECK(refused == 125);
    CHECK(yards == -25);

    int32_t clock = 64500;
    awlui::NumberSpec clockSpec;
    clockSpec.hi = 3600000;
    clockSpec.clock = true;
    clockSpec.tenths = true;
    bool shownAsClock = false;
    int32_t stepped = 0, plain = 0;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) shownAsClock = awlui_test::findItem("1:04.5", nullptr);
        if (frame == 3) tapKey(io, ImGuiKey_DownArrow);
        if (frame == 5) tapKey(io, ImGuiKey_Enter);
        if (frame == 9) typeText(io, "33.2");
        if (frame == 11) tapKey(io, ImGuiKey_Enter);
        if (frame == 14) tapKey(io, ImGuiKey_Enter);
        if (frame == 18) typeText(io, "2:07.3");
        if (frame == 20) tapKey(io, ImGuiKey_Enter);
    }, [&](int frame) {
        awlui::NumberField("##moment", &clock, clockSpec, 120.0f);
        if (frame == 4) stepped = clock;
        if (frame == 13) plain = clock;
    }, 23);
    CHECK(shownAsClock);
    CHECK(stepped == 64000);
    CHECK(plain == 33200);
    CHECK(clock == 127300);
}

TEST_CASE("a radio list walks with the arrows past disabled rows", "[awlui][forms]") {
    const awlui::RadioItem items[] = {
        {"This one", "Only the spell you clicked", true, nullptr},
        {"All 4", nullptr, false, "None other"},
        {"Every cast", "Each time the boss casts it", true, nullptr},
        {"First cast", nullptr, true, nullptr},
    };
    int chosen = 0;
    int afterDown = -1;
    int afterHome = -1;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) tapKey(io, ImGuiKey_DownArrow);
        if (frame == 6) tapKey(io, ImGuiKey_Home);
        if (frame == 10) tapKey(io, ImGuiKey_End);
    }, [&](int frame) {
        if (frame == 0) awlui::FocusNext();
        awlui::RadioList("##scope", items, 4, &chosen, 500.0f);
        if (frame == 4) afterDown = chosen;
        if (frame == 8) afterHome = chosen;
    }, 13);
    CHECK(afterDown == 2);
    CHECK(afterHome == 0);
    CHECK(chosen == 3);
    runFrames(nullptr, [&](int) {
        CHECK(awlui::RadioListHeight(items, 4, 160.0f) > awlui::RadioListHeight(items, 4, 700.0f));
    }, 1);
}

TEST_CASE("a cell check takes clicks on its box only", "[awlui][ledger]") {
    int boxClicks = 0;
    int disabledClicks = 0;
    bool rowClickedOnBox = false;
    awlui::RowState lastRow;
    runFrames([&](int frame, ImGuiIO& io) {
        const float midY = (lastRow.min.y + lastRow.max.y) * 0.5f;
        if (frame == 1) io.AddMousePosEvent(lastRow.min.x + 100.0f, midY);
        if (frame == 2) clickAt(io, ImVec2(lastRow.min.x + 100.0f, midY));
        if (frame == 6) io.AddMousePosEvent(lastRow.min.x + 200.0f, midY);
        if (frame == 7) clickAt(io, ImVec2(lastRow.min.x + 200.0f, midY));
    }, [&](int frame) {
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        lastRow = awlui::BeginRow("##spell", 500.0f, 28.0f);
        if (awlui::CellCheck(lastRow, "##raid", 100.0f, false)) ++boxClicks;
        if (awlui::CellCheck(lastRow, "##party", 200.0f, false, "Not in this place", false)) ++disabledClicks;
        if (frame < 4 && lastRow.clicked) rowClickedOnBox = true;
        awlui::EndRow();
        awlui::PopSpacing();
    }, 10);
    CHECK(boxClicks == 1);
    CHECK(disabledClicks == 0);
    CHECK_FALSE(rowClickedOnBox);
}

TEST_CASE("a split pane stacks when narrow and keeps its sides on a drag", "[awlui][layout]") {
    float stackedList = 0.0f;
    runFrames(nullptr, [&](int) {
        awlui::BeginArea("##narrow", ImVec2(400.0f, 300.0f));
        awlui::BeginSplitPane("##pane");
        awlui::Muted("list");
        awlui::SplitPaneRight();
        awlui::Muted("body");
        awlui::EndSplitPane();
        stackedList = awlui::SplitPaneLeftSize("##pane");
        awlui::EndArea();
    }, 3);
    CHECK(stackedList == 120.0f);   // 40% of the height

    float smallest = 0.0f;
    float largest = 0.0f;
    ImVec2 grip(0.0f, 0.0f);
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) {
            awlui_test::findItem("##split_rule", &grip);
            io.AddMousePosEvent(grip.x, grip.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        }
        if (frame == 3) io.AddMousePosEvent(-50.0f, grip.y);
        if (frame == 5) io.AddMousePosEvent(2000.0f, grip.y);
        if (frame == 7) io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    }, [&](int frame) {
        awlui::BeginSplitPane("##resizable", 0.0f, true, 140.0f, 240.0f);
        awlui::Muted("list");
        awlui::SplitPaneRight();
        awlui::Muted("body");
        awlui::EndSplitPane();
        if (frame == 4) smallest = awlui::SplitPaneLeftSize("##resizable");
        if (frame == 6) largest = awlui::SplitPaneLeftSize("##resizable");
    }, 9);
    CHECK(smallest == 140.0f);
    // The host's content is 784 wide: the body keeps its 240 and the rule's 17
    CHECK(largest == 784.0f - 240.0f - 17.0f);
}

TEST_CASE("a tag list adds on Enter and removes a focused chip on Delete", "[awlui][forms]") {
    char buf[32] = "";
    bool added = false;
    std::string addedText;
    int removed = -1;
    const char* chips[] = {"Shield Wall", "Divine Shield", "Ice Block"};
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) tapKey(io, ImGuiKey_Delete);
        if (frame == 4) awlui_test::clickItem(io, "Spell id");
        if (frame == 7) typeText(io, "642");
        if (frame == 9) tapKey(io, ImGuiKey_Enter);
    }, [&](int frame) {
        if (frame == 0) awlui::FocusNext();
        const awlui::TagListResult result =
            awlui::TagList("##spells", chips, 3, buf, sizeof(buf), "Spell id", "Add", 500.0f);
        if (result.removed >= 0) removed = result.removed;
        if (result.added) {
            added = true;
            addedText = buf;
        }
    }, 12);
    CHECK(removed == 0);
    CHECK(added);
    CHECK(addedText == "642");
}

TEST_CASE("unit cells click, and show their tooltip after the delay", "[awlui][components]") {
    bool clicked = false;
    bool tooltip = false;
    awlui::UnitCellResult last;
    runFrames([&](int frame, ImGuiIO& io) {
        // Over the cell a frame before the press: the cell lets icons drawn on it take the mouse
        const ImVec2 middle((last.min.x + last.max.x) * 0.5f, (last.min.y + last.max.y) * 0.5f);
        if (frame == 1) io.AddMousePosEvent(middle.x, middle.y);
        if (frame == 2) clickAt(io, middle);
        if (frame == 4) io.DeltaTime = 0.5f;
    }, [&](int) {
        awlui::SpellIconSpec auras[2];
        auras[0].size = 14.0f;
        auras[0].stacks = 3;
        auras[1].size = 14.0f;
        auras[1].state = awlui::SpellIconState::Active;
        awlui::UnitCellSpec unit;
        unit.name = "Kirrow";
        unit.colour = ImVec4(0.96f, 0.55f, 0.73f, 1.0f);
        unit.health = 0.6f;
        unit.absorb = 0.2f;
        unit.power = 0.4f;
        unit.selected = true;
        last = awlui::UnitCell("##kirrow", ImVec2(120.0f, 48.0f), unit);
        clicked = clicked || last.clicked;
        tooltip = tooltip || last.tooltip;
        unit.dead = true;
        unit.faded = true;
        unit.selected = false;
        unit.held = true;
        unit.icons = auras;
        unit.iconCount = 2;
        awlui::UnitCell("##other", ImVec2(120.0f, 48.0f), unit);
    }, 8);
    CHECK(clicked);
    CHECK(tooltip);
}
#endif

TEST_CASE("spell icons draw in every state and wrap in a grid", "[awlui][components]") {
    int hovered = -2;
    float height = 0.0f;
    runFrames([&](int frame, ImGuiIO& io) {
        // Over the third icon of the second row (index 10)
        if (frame == 1) io.AddMousePosEvent(8.0f + 2.0f * 36.0f + 16.0f, 300.0f + 36.0f + 16.0f);
    }, [&](int frame) {
        const awlui::SpellIconState states[] = {awlui::SpellIconState::Plain, awlui::SpellIconState::Ready,
                                               awlui::SpellIconState::Cooling, awlui::SpellIconState::Active};
        const ImVec4 magic = awlui::theme::Info;
        for (int i = 0; i < 4; ++i) {
            awlui::SpellIconSpec icon;
            icon.state = states[i];
            icon.remainingMs = i == 2 ? 4200 : 0;
            icon.stacks = i == 3 ? 4 : 0;
            awlui::PushId(i);
            awlui::SpellIcon("##no_texture", icon);
            icon.texture = ImTextureID{1};
            icon.dimmed = i == 0;
            icon.edge = i == 1 ? &magic : nullptr;
            awlui::SpellIconAt("##texture", ImVec2(300.0f, 10.0f + 40.0f * static_cast<float>(i)), icon);
            awlui::PopId();
        }
        awlui::SpellIconSpec grid[30];
        awlui::MoveTo(ImVec2(8.0f, 300.0f));
        // Room for 8 icons of 32 with 4 between
        const int under = awlui::SpellIconGrid("##grid", grid, 30, 8.0f * 32.0f + 7.0f * 4.0f, 4.0f, &height);
        if (frame == 2) hovered = under;
    }, 3);
    CHECK(height == 4.0f * 32.0f + 3.0f * 4.0f);
    CHECK(hovered == 10);
}

TEST_CASE("sentences lay out word by word and wrap at slots", "[awlui][forms]") {
    using awlui::detail::LayoutSentence;
    using awlui::detail::SentencePlace;
    // "After [slot] move later notes by [slot]" in 400: all on one line
    const float widths[] = {40.0f, 60.0f, 40.0f, 40.0f, 40.0f, 20.0f, 50.0f};
    const bool slots[] = {false, true, false, false, false, false, true};
    SentencePlace places[7];
    CHECK(LayoutSentence(widths, slots, 7, 400.0f, 4.0f, 6.0f, places) == 1);
    CHECK(places[1].x == 46.0f);
    // In 280 the last slot would cross the edge: it starts the next line
    CHECK(LayoutSentence(widths, slots, 7, 280.0f, 4.0f, 6.0f, places) == 2);
    CHECK(places[6].line == 1);
    CHECK(places[6].x == 0.0f);
    CHECK(places[5].line == 0);

    float height = 0.0f;
    runFrames(nullptr, [&](int) {
        awlui::BeginSentence("##rule", 200.0f);
        awlui::SentenceText("When the boss casts its biggest spell of the fight,");
        awlui::SentenceSlot(80.0f);
        awlui::Button("circle");
        awlui::SentenceText("for");
        awlui::SentenceSlot(60.0f);
        awlui::Button("6 s");
        awlui::EndSentence();
        height = awlui::SentenceHeight("##rule");
    }, 2);
    CHECK(height >= 3.0f * 28.0f);
    CHECK(std::fmod(height, 28.0f) == 0.0f);
}

TEST_CASE("a path cut from the left keeps its end", "[awlui][forms]") {
    const char* path = R"(C:\Program Files (x86)\World of Warcraft\_retail_\Logs)";
    runFrames(nullptr, [&](int) {
        const std::string end = std::string(path).substr(std::strlen(path) - 20);
        const float room = awlui::TextWidth(awlui::TextRole::Number, end.c_str()) +
                           awlui::TextWidth(awlui::TextRole::Number, "\xE2\x80\xA6") + 1.0f;
        bool cut = false;
        const std::string tail = awlui::PathTail(path, room, &cut);
        CHECK(cut);
        CHECK(tail == end);
        bool whole = true;
        CHECK(std::string(awlui::PathTail(path, 5000.0f, &whole)) == path);
        CHECK_FALSE(whole);

        awlui::PathRowSpec row;
        row.label = "Logs folder";
        row.path = path;
        row.detail = "No combat logs in this folder yet";
        row.state = "Found";
        row.stateColour = awlui::theme::Success;
        row.buttonLabel = "Change";
        CHECK_FALSE(awlui::PathRow("##logs", row, 400.0f));
    }, 2);
}

#if AWOWLAB_UI_CAPTURE
TEST_CASE("a path row is true on its button only", "[awlui][forms]") {
    int pressed = 0;
    ImVec2 pathAt(0.0f, 0.0f);
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) clickAt(io, pathAt);
        if (frame == 4) awlui_test::clickItem(io, "Change");
    }, [&](int) {
        awlui::PathRowSpec row;
        row.label = "Logs folder";
        row.path = R"(C:\Logs)";
        row.buttonLabel = "Change";
        const ImVec2 start = awlui::Cursor();
        pathAt = ImVec2(start.x + awlui::theme::FormLabelWidth + 20.0f, start.y + awlui::theme::FormRowHeight * 0.5f);
        if (awlui::PathRow("##logs", row, 600.0f)) ++pressed;
    }, 7);
    CHECK(pressed == 1);
}
#endif

TEST_CASE("layout doors: a key once per press, and clicks on the window itself", "[awlui][layout]") {
    int once = 0;
    int repeated = 0;
    runFrames([&](int frame, ImGuiIO& io) {
        io.DeltaTime = 0.2f;   // long frames, so a held key would repeat
        if (frame == 1) io.AddKeyEvent(ImGuiKey_RightArrow, true);
        if (frame == 5) io.AddKeyEvent(ImGuiKey_RightArrow, false);
    }, [&](int) {
        if (awlui::KeyPressed(ImGuiKey_RightArrow, false)) ++once;
        if (awlui::KeyPressed(ImGuiKey_RightArrow, true)) ++repeated;
    }, 7);
    CHECK(once == 1);
    CHECK(repeated > 1);

    bool onButton = false;
    bool onBackground = false;
    ImVec2 buttonAt(0.0f, 0.0f);
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) clickAt(io, buttonAt);
        if (frame == 3) io.AddMousePosEvent(400.0f, 500.0f);
        if (frame == 4) clickAt(io, ImVec2(400.0f, 500.0f));
    }, [&](int frame) {
        awlui::Button("Press");
        buttonAt = ImVec2((awlui::LastItemMin().x + awlui::LastItemMax().x) * 0.5f,
                          (awlui::LastItemMin().y + awlui::LastItemMax().y) * 0.5f);
        awlui::PushIndent(20.0f);
        awlui::Muted("indented");
        awlui::PopIndent();
        awlui::StrokeRect(ImVec2(10, 10), ImVec2(40, 40), awlui::theme::BorderStrong, 2.0f);
        awlui::Line(ImVec2(10, 50), ImVec2(60, 50), awlui::theme::Divider);
        awlui::DrawImage(ImTextureID{1}, ImVec2(70, 10), ImVec2(90, 30));
        CHECK(awlui::ToU32(awlui::theme::TextPrimary) != 0u);
        if (awlui::BackgroundClicked()) {
            if (frame < 4) onButton = true;
            else onBackground = true;
        }
    }, 6);
    CHECK_FALSE(onButton);
    CHECK(onBackground);
}

TEST_CASE("the new icons and glyphs draw cleanly", "[awlui][icons]") {
    runFrames(nullptr, [](int) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const awlui::IconFn fns[] = {awlui::icons::Plus,  awlui::icons::Edit,  awlui::icons::Trash,
                                     awlui::icons::Star,  awlui::icons::StarFilled, awlui::icons::Grip,
                                     awlui::icons::Weights, awlui::icons::Phases, awlui::icons::Pin};
        float x = 10.0f;
        for (awlui::IconFn fn : fns) {
            fn(draw, ImVec2(x, 10.0f), 20.0f, IM_COL32_WHITE);
            x += 24.0f;
        }
        for (int i = 0; i < static_cast<int>(awlui::icons::ShapeKind::Count); ++i) {
            awlui::ShapeGlyphFn(draw, ImVec2(20.0f + 30.0f * static_cast<float>(i), 60.0f), 18.0f, i, IM_COL32_WHITE);
        }
        for (int i = 0; i < awlui::icons::ActorShapeCount; ++i) {
            awlui::ActorShapeGlyphFn(draw, ImVec2(20.0f + 30.0f * static_cast<float>(i), 100.0f), 18.0f, i,
                                     IM_COL32_WHITE);
        }
    }, 1);
}

#include <imgui_internal.h>  // GetFocusID

TEST_CASE("Tab reaches a button and Enter presses it", "[awlui][keyboard]") {
    int first = 0;
    int second = 0;
    bool secondFocused = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1 || frame == 3) tapKey(io, ImGuiKey_Tab);
        if (frame == 5) tapKey(io, ImGuiKey_Enter);
    }, [&](int) {
        if (awlui::Button("First")) ++first;
        if (awlui::Button("Second")) ++second;
        secondFocused = ImGui::IsItemFocused();
    }, 8);
    CHECK(first == 0);
    CHECK(second == 1);
    CHECK(secondFocused);
}

TEST_CASE("Space ticks a focused checkbox and flips a focused toggle", "[awlui][keyboard]") {
    bool ticked = false;
    bool flipped = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) tapKey(io, ImGuiKey_Space);
        if (frame == 5) tapKey(io, ImGuiKey_Tab);
        if (frame == 7) tapKey(io, ImGuiKey_Space);
    }, [&](int) {
        awlui::Checkbox("Show names", &ticked);
        awlui::Toggle("Follow", &flipped);
    }, 10);
    CHECK(ticked);
    CHECK(flipped);
}

TEST_CASE("the other controls take the keyboard focus", "[awlui][keyboard]") {
    // Each one in turn: Tab moves on, and the focus lands on every control
    constexpr int kControls = 7;
    bool focused[kControls] = {};
    int tab = 0;
    bool chip = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame % 2 == 1) tapKey(io, ImGuiKey_Tab);
    }, [&](int) {
        int at = 0;
        awlui::IconButton("##close", awlui::icons::Close, nullptr, false);
        focused[at++] |= ImGui::IsItemFocused();
        awlui::TransportButton("##play", awlui::Transport::Play, true, true, nullptr);
        focused[at++] |= ImGui::IsItemFocused();
        awlui::ChipToggle("Follow", "R", &chip, nullptr);
        // Its key cap is drawn after the button, so the chip is found by id
        ImGui::PushID("Follow");
        focused[at++] |= ImGui::GetFocusID() == ImGui::GetID("##chip");
        ImGui::PopID();
        awlui::MenuButton("##menu", "Menu", awlui::TextRole::Body, 200.0f);
        focused[at++] |= ImGui::IsItemFocused();
        // These two end on a spacer, so their pieces are found by id
        const auto pieceFocused = [](const char* group, const char* piece) {
            ImGui::PushID(group);
            ImGui::PushID(1);
            const ImGuiID id = ImGui::GetID(piece);
            ImGui::PopID();
            ImGui::PopID();
            return ImGui::GetFocusID() == id;
        };
        const char* labels[] = {"One", "Two"};
        awlui::SegmentedChoice("##segments", labels, 2, &tab);
        focused[at++] |= pieceFocused("##segments", "##segment");
        awlui::CountTabs("##tabs", labels, nullptr, 2, &tab);
        focused[at++] |= pieceFocused("##tabs", "##tab");
        awlui::Button("Link", awlui::ButtonVariant::Link);
        focused[at++] |= ImGui::IsItemFocused();
    }, 2 * 12 + 2);
    for (int i = 0; i < kControls; ++i) {
        INFO("control " << i);
        CHECK(focused[i]);
    }
}

TEST_CASE("a page's own arrow keys don't move the focus ring", "[awlui][keyboard]") {
    int downs = 0;
    bool firstFocused = false;
    bool ringShown = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3 || frame == 5) tapKey(io, ImGuiKey_DownArrow);
        if (frame == 7) ringShown = io.NavVisible;
    }, [&](int) {
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) ++downs;
        awlui::Button("Top");
        firstFocused = ImGui::IsItemFocused();
        awlui::Button("Below");
    }, 8);
    CHECK(downs == 2);
    CHECK(firstFocused);
    // A page that skips its own Enter and Space keys while the ring shows
    // reads this
    CHECK(ringShown);
}

TEST_CASE("keys typed in a text field stay in the field", "[awlui][keyboard]") {
    char buf[32] = "";
    int pressed = 0;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) tapKey(io, ImGuiKey_Tab);
        if (frame == 3) typeText(io, "a b");
        if (frame == 5) tapKey(io, ImGuiKey_Space);
        if (frame == 6) typeText(io, " ");
    }, [&](int) {
        awlui::SearchField("##find", buf, sizeof(buf), "Find", 200.0f);
        if (awlui::Button("Go")) ++pressed;
    }, 9);
    CHECK(std::string(buf) == "a b ");
    CHECK(pressed == 0);
}

TEST_CASE("checkbox and toggle grow with the text size", "[awlui][keyboard]") {
    float boxW = 0.0f;
    float toggleW = 0.0f;
    float toggleWant = 0.0f;
    bool v = false;
    runFrames([&](int, ImGuiIO& io) { io.FontGlobalScale = 1.5f; }, [&](int) {
        awlui::Checkbox("##only", &v);
        boxW = ImGui::GetItemRectSize().x;
        toggleWant = awlui::ToggleWidth("On");
        awlui::Toggle("On", &v);
        toggleW = ImGui::GetItemRectSize().x;
    }, 2);
    CHECK(boxW == awlui::theme::CheckboxBox * 1.5f);
    CHECK(std::fabs(toggleW - toggleWant) < 0.5f);
    CHECK(toggleW > (32.0f + awlui::theme::SpaceS) * 1.5f);
}

// --- Round 9 pieces ----------------------------------------------------------------

TEST_CASE("a countdown short enough for a small icon", "[awlui][format]") {
    using awlui::format::formatCountdownShort;
    CHECK(formatCountdownShort(65000) == "2m");
    CHECK(formatCountdownShort(60000) == "1m");
    CHECK(formatCountdownShort(48000) == "48");
    CHECK(formatCountdownShort(10000) == "10");
    CHECK(formatCountdownShort(9400) == "9.4");
    CHECK(formatCountdownShort(-5) == "0.0");
}

TEST_CASE("a source cell reverts only on its link, and only for the user's value", "[awlui][ledger]") {
    int reverted = 0;
    int defaultReverted = 0;
    awlui::RowState mine;
    awlui::RowState theirs;
    const float right = 480.0f;
    runFrames([&](int frame, ImGuiIO& io) {
        const float mineY = (mine.min.y + mine.max.y) * 0.5f;
        const float theirsY = (theirs.min.y + theirs.max.y) * 0.5f;
        // On the row away from the link: not a revert
        if (frame == 1) io.AddMousePosEvent(mine.min.x + 100.0f, mineY);
        if (frame == 2) clickAt(io, ImVec2(mine.min.x + 100.0f, mineY));
        // On the link
        if (frame == 4) io.AddMousePosEvent(mine.min.x + right - 4.0f, mineY);
        if (frame == 5) clickAt(io, ImVec2(mine.min.x + right - 4.0f, mineY));
        // On a row that is the roles'
        if (frame == 7) io.AddMousePosEvent(theirs.min.x + right - 4.0f, theirsY);
        if (frame == 8) clickAt(io, ImVec2(theirs.min.x + right - 4.0f, theirsY));
    }, [&](int) {
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        mine = awlui::BeginRow("##mine", 500.0f, 28.0f);
        if (awlui::CellSource(mine, right, "Yours", true, "Use the role")) ++reverted;
        awlui::EndRow();
        theirs = awlui::BeginRow("##theirs", 500.0f, 28.0f);
        if (awlui::CellSource(theirs, right, "From roles", false, "Use the role")) ++defaultReverted;
        awlui::EndRow();
        awlui::PopSpacing();
        CHECK(awlui::CellSourceWidth("Yours", "Use the role") > 0.0f);
    }, 11);
    CHECK(reverted == 1);
    CHECK(defaultReverted == 0);
}

TEST_CASE("name chips wrap, and a click picks one", "[awlui][components]") {
    std::vector<std::string> owned;
    for (int i = 0; i < 20; ++i) owned.push_back("Player" + std::to_string(i));
    std::vector<const char*> names;
    for (const std::string& name : owned) names.push_back(name.c_str());
    int picked = -1;
    float taken = 0.0f;
    float expected = 0.0f;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) awlui_test::clickAt(io, ImVec2(20.0f, 300.0f + 13.0f));
    }, [&](int) {
        awlui::MoveTo(ImVec2(8.0f, 300.0f));
        const float top = awlui::Cursor().y;
        const int clicked = awlui::NameChips("##chips", names.data(), nullptr, 20, 256.0f);
        if (clicked >= 0) picked = clicked;
        taken = awlui::Cursor().y - top;
        expected = awlui::NameChipsHeight(names.data(), 20, 256.0f);
    }, 5);
    CHECK(picked == 0);
    CHECK(expected > 26.0f * 3.0f);
    CHECK(taken >= expected);
}

TEST_CASE("the Next line shows as many casts as fit and never part of one", "[awlui][timeline]") {
    const char* names[] = {"Arcane Orbs", "Mana Bombs", "Arcane Fissure", "Energy Surge", "Arcane Expulsion",
                           "Shattered Wards"};
    awlui::NextCast items[6];
    for (int i = 0; i < 6; ++i) {
        items[i].name = names[i];
        items[i].countdown = "14s";
        items[i].inMs = 1000 * (i + 1);
    }
    int shown = -1;
    int fit = -1;
    int none = -1;
    runFrames(nullptr, [&](int) {
        const awlui::NextCastsResult result =
            awlui::NextCasts("##next", "Next", items, 6, ImVec2(10, 100), ImVec2(410, 128), 150.0f, 3000, "None");
        shown = result.shown;
        fit = awlui::NextCastsFit("Next", items, 6, 400.0f, 150.0f);
        none = awlui::NextCasts("##empty", "Next", nullptr, 0, ImVec2(10, 140), ImVec2(410, 168), 150.0f, 3000,
                                "No boss casts in the next 30 s").shown;
    }, 2);
    CHECK(shown > 0);
    CHECK(shown < 6);
    CHECK(shown == fit);
    CHECK(none == 0);
}

TEST_CASE("a panel popup on a rect near the bottom opens above it", "[awlui][components]") {
    bool opened = false;
    float bottom = 0.0f;
    const ImVec2 anchorMin(600.0f, 660.0f);
    const ImVec2 anchorMax(628.0f, 688.0f);
    runFrames(nullptr, [&](int frame) {
        if (frame == 0) awlui::OpenMenu("##casts_shown");
        if (awlui::BeginPanelPopup("##casts_shown", anchorMin, anchorMax, 440.0f, 12.0f, 500.0f)) {
            opened = true;
            awlui::Muted("Boss casts shown");
            bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
            CHECK(ImGui::GetWindowSize().x == 440.0f);
            awlui::EndPanelPopup();
        }
    }, 4);
    CHECK(opened);
    CHECK(bottom <= anchorMin.y);
}

TEST_CASE("cooling wedges and partly-on checks draw cleanly", "[awlui][components]") {
    bool checked = true;
    runFrames(nullptr, [&](int) {
        for (int i = 0; i <= 4; ++i) {
            awlui::SpellIconSpec icon;
            icon.texture = ImTextureID{1};
            icon.state = awlui::SpellIconState::Cooling;
            icon.remainingMs = 65000;
            icon.coolFraction = 0.25f * static_cast<float>(i);
            icon.shortCountdown = true;
            icon.size = 22.0f;
            awlui::PushId(i);
            awlui::SpellIconAt("##cooling", ImVec2(10.0f + 30.0f * static_cast<float>(i), 10.0f), icon);
            awlui::PopId();
        }
        awlui::LedgerLineSpec line;
        line.text = "Vexamus";
        line.checked = &checked;
        line.checkMixed = true;
        line.disclosure = true;
        awlui::MoveTo(ImVec2(10.0f, 60.0f));
        awlui::LedgerLine("##group", line, nullptr, 0, 400.0f, 28.0f);
    }, 2);
}

// --- Round 10: names cut by character, glyph rows that name and wrap -----------

TEST_CASE("names are cut by character, never inside one", "[awlui][format]") {
    using awlui::format::firstCharacters;
    CHECK(firstCharacters("Wobblucie", 4) == "Wobb");
    // "C\xC3\xA4rlos": the a with dots is two bytes and one character
    CHECK(firstCharacters("C\xC3\xA4rlos", 2) == "C\xC3\xA4");
    CHECK(firstCharacters("C\xC3\xA4rlos", 4) == "C\xC3\xA4rl");
    // Three-byte characters stay whole too
    CHECK(firstCharacters("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", 2) == "\xE6\x97\xA5\xE6\x9C\xAC");
    CHECK(firstCharacters("Ardinn", 0) == "Ardinn");
    CHECK(firstCharacters("Ardinn", 20) == "Ardinn");
    CHECK(firstCharacters("", 4).empty());
}

TEST_CASE("a glyph row wraps in a narrow width and keeps every cell", "[awlui][forms]") {
    runFrames(nullptr, [&](int) {
        awlui::GlyphRowSpec spec;
        spec.cell = 24.0f;
        spec.wrapWidth = 200.0f;
        // 24 + 4 per cell: seven fit in 200, the other five go on a second line
        CHECK(awlui::GlyphRowPerLine(spec, 12) == 7);
        const float twoLines = 24.0f * 2.0f + 4.0f;
        CHECK(awlui::GlyphRowHeight(spec, 12) == twoLines + 4.0f + awlui::LineHeight(awlui::TextRole::Caption));
        spec.showNames = false;
        CHECK(awlui::GlyphRowHeight(spec, 12) == twoLines);
        spec.wrapWidth = 0.0f;
        CHECK(awlui::GlyphRowPerLine(spec, 12) == 12);
    }, 1);

    // The keys start on the first cell: two to the right, then down a line
    const char* names[] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l"};
    int current = 2;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) tapKey(io, ImGuiKey_RightArrow);
        if (frame == 4) tapKey(io, ImGuiKey_RightArrow);
        if (frame == 6) tapKey(io, ImGuiKey_DownArrow);
    }, [&](int frame) {
        if (frame == 0) awlui::FocusNext();
        awlui::GlyphRowSpec spec;
        spec.cell = 24.0f;
        spec.wrapWidth = 200.0f;
        awlui::GlyphRow("##wrapped", awlui::ShapeGlyphFn, 12, names, &current, spec);
    }, 9);
    CHECK(current == 9);
}

#if AWOWLAB_UI_CAPTURE
TEST_CASE("a glyph row names the chosen cell, and the hovered one while hovered", "[awlui][forms]") {
    const char* names[] = {"Circle", "Square", "Cone", "Line", "Star", "Ring"};
    int current = 1;
    int namedAtRest = -1;
    bool chosenAtRest = false;
    int namedHovered = -1;
    bool chosenHovered = true;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 3) awlui_test::pointItem(io, "Star");
    }, [&](int frame) {
        awlui::GlyphRowSpec spec;
        spec.nameCurrent = true;
        awlui::GlyphRow("##named", awlui::ShapeGlyphFn, 6, names, &current, spec);
        if (frame == 2) namedAtRest = awlui::detail::GlyphRowNamed(&chosenAtRest);
        if (frame == 6) namedHovered = awlui::detail::GlyphRowNamed(&chosenHovered);
    }, 7);
    CHECK(namedAtRest == 1);
    CHECK(chosenAtRest);
    CHECK(namedHovered == 4);
    CHECK_FALSE(chosenHovered);

    // Without nameCurrent the line stays empty until something is pointed at
    int named = 0;
    runFrames(nullptr, [&](int) {
        awlui::GlyphRow("##plain", awlui::ShapeGlyphFn, 6, names, &current, 0.0f, nullptr);
        named = awlui::detail::GlyphRowNamed();
    }, 3);
    CHECK(named == -1);
}

TEST_CASE("a colour panel opens above its swatch when there is no room below", "[awlui][forms]") {
    ImVec4 colour(0.2f, 0.4f, 0.8f, 1.0f);
    ImVec2 swatchMin;
    ImVec2 fieldMin(0.0f, 10000.0f);
    bool found = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) awlui_test::pointItem(io, "Low swatch");
        if (frame == 2) awlui_test::clickItem(io, "Low swatch");
        if (frame == 6) found = awlui_test::findItem("#rrggbb", nullptr, &fieldMin);
    }, [&](int) {
        // Near the bottom of the 720 tall display: the panel can't fit under it
        awlui::MoveTo(ImVec2(40.0f, 580.0f));
        swatchMin = awlui::Cursor();
        awlui::ColourSwatchSpec spec;
        spec.tooltip = "Low swatch";
        awlui::ColourSwatch("##low", &colour, spec);
    }, 7);
    REQUIRE(found);
    CHECK(fieldMin.y < swatchMin.y);
}
#endif

// --- Sentences from templates ------------------------------------------------------

namespace {

std::string_view ruleValue(std::string_view name, void*) {
    if (name == "who") return "Ssyrath";
    if (name == "spell") return "Coiling Quake";
    if (name == "time") return "6 s";
    return {};
}

std::string_view accentedValue(std::string_view, void*) {
    return "\xC3\xA9\xC3\xA9";
}

}  // namespace

TEST_CASE("template runs fill slots in the template's order", "[awlui][sentence]") {
    awlui::SentenceRun runs[16];
    char buf[256];
    // The order a translator might pick, not the English one
    const int count = awlui::format::TemplateRuns("Wenn {spell} von {who} kommt, {time} lang.", ruleValue, nullptr,
                                                  runs, 16, buf, sizeof(buf));
    REQUIRE(count == 7);
    CHECK(runs[1].value);
    CHECK(runs[1].text == "Coiling Quake");
    CHECK(runs[3].text == "Ssyrath");
    CHECK(runs[5].text == "6 s");
    CHECK_FALSE(runs[6].value);
    CHECK(runs[6].text == " lang.");
}

TEST_CASE("an unknown slot is kept as written", "[awlui][sentence]") {
    awlui::SentenceRun runs[8];
    char buf[64];
    const int count = awlui::format::TemplateRuns("draw {shape} for {time}", ruleValue, nullptr, runs, 8, buf,
                                                  sizeof(buf));
    REQUIRE(count == 4);
    CHECK(runs[1].text == "{shape}");
    CHECK_FALSE(runs[1].value);
    CHECK(runs[3].text == "6 s");
    // A brace with no end is text
    CHECK(awlui::format::TemplateRuns("a {b", ruleValue, nullptr, runs, 8, buf, sizeof(buf)) == 1);
    CHECK(runs[0].text == "a {b");
}

TEST_CASE("template runs never write past the buffer", "[awlui][sentence]") {
    awlui::SentenceRun runs[8];
    char buf[12];
    std::memset(buf, '#', sizeof(buf));
    // Values of 7 and 13 bytes into 10: the second is cut, nothing past 10
    const int count = awlui::format::TemplateRuns("{who} {spell}", ruleValue, nullptr, runs, 8, buf, 10);
    REQUIRE(count == 3);
    CHECK(runs[0].text == "Ssyrath");
    CHECK(runs[2].text.size() == 3);
    CHECK(buf[10] == '#');
    CHECK(buf[11] == '#');
    // A cut never splits a character: each letter here is two bytes
    CHECK(awlui::format::TemplateRuns("{x}", accentedValue, nullptr, runs, 8, buf, 3) == 1);
    CHECK(runs[0].text.size() == 2);
}

TEST_CASE("a slot holding another template is filled in place", "[awlui][sentence]") {
    CHECK(awlui::format::ReplaceSlot("draw {shape} {size} here", "size", "of {r}") == "draw {shape} of {r} here");
    CHECK(awlui::format::ReplaceSlot("no slot", "size", "x") == "no slot");
}

namespace {

std::vector<std::string> gSlotsCalled;

bool recordSlot(std::string_view name, void*) {
    gSlotsCalled.emplace_back(name);
    if (name == "unknown") return false;
    awlui::SentenceSlot(60.0f);
    awlui::Button(std::string(name).c_str());
    return true;
}

}  // namespace

TEST_CASE("a sentence of controls calls its slots in the template's order", "[awlui][sentence]") {
    runFrames(nullptr, [&](int) {
        gSlotsCalled.clear();
        awlui::SentenceTemplate("##german", "Wenn {spell} von {who}, zeichne {unknown}.", 300.0f, recordSlot, nullptr);
    }, 2);
    REQUIRE(gSlotsCalled.size() == 3);
    CHECK(gSlotsCalled[0] == "spell");
    CHECK(gSlotsCalled[1] == "who");
    CHECK(gSlotsCalled[2] == "unknown");
}

TEST_CASE("a read sentence wraps the same at every text size", "[awlui][sentence]") {
    const char* rest = " casts Coiling Quake, draw a circle of 8 yd on the target for 6 s, then keep it there until "
                       "the next one lands on the group";
    awlui::SentenceRun runs[3] = {{"When ", false}, {"Ssyrath", true}, {rest, false}};
    int linesAt1 = 0;
    int linesAt15 = 0;
    float heightAt1 = 0.0f;
    float heightAt15 = 0.0f;
    awlui::SentenceLayout cache;
    // The text size is set before a frame starts, as the app does
    runFrames([&](int frame, ImGuiIO& io) { io.FontGlobalScale = frame == 0 ? 1.0f : 1.5f; }, [&](int frame) {
        if (frame == 0) {
            heightAt1 = awlui::SentenceRunsHeight(runs, 3, 220.0f, awlui::TextRole::Body, cache);
            linesAt1 = cache.lines;
        } else {
            heightAt15 = awlui::SentenceRunsHeight(runs, 3, 330.0f, awlui::TextRole::Body, cache);
            linesAt15 = cache.lines;
        }
    }, 2);
    CHECK(linesAt1 >= 3);
    CHECK(linesAt1 == linesAt15);
    CHECK(heightAt15 > heightAt1);
}

TEST_CASE("a read sentence keeps punctuation with the value before it", "[awlui][sentence]") {
    awlui::SentenceRun runs[3] = {{"casts ", false}, {"Coiling Quake", true}, {", draw", false}};
    awlui::SentenceLayout cache;
    runFrames(nullptr, [&](int) {
        // Narrower than any word: every word would start a line of its own
        awlui::SentenceRunsHeight(runs, 3, 1.0f, awlui::TextRole::Body, cache);
    }, 1);
    REQUIRE(cache.words.size() == 5);
    // "Quake" and "," share a line; "draw" starts another
    CHECK(cache.words[2].line == cache.words[3].line);
    CHECK(cache.words[2].value);
    CHECK_FALSE(cache.words[3].value);
    CHECK(cache.words[4].line > cache.words[3].line);
}

TEST_CASE("a read sentence is laid out again only when it changes", "[awlui][sentence]") {
    awlui::SentenceRun runs[2] = {{"draw ", false}, {"a circle", true}};
    awlui::SentenceLayout cache;
    float marked = 0.0f;
    float redone = 1.0f;
    runFrames(nullptr, [&](int) {
        awlui::SentenceRunsHeight(runs, 2, 200.0f, awlui::TextRole::Body, cache);
        cache.words[0].x = 99.0f;   // marked, to see whether it is redone
        awlui::SentenceRunsHeight(runs, 2, 200.0f, awlui::TextRole::Body, cache);
        marked = cache.words[0].x;
        awlui::SentenceRunsHeight(runs, 2, 180.0f, awlui::TextRole::Body, cache);
        redone = cache.words[0].x;
    }, 1);
    CHECK(marked == 99.0f);
    CHECK(redone == 0.0f);
}

namespace {

int gGlyphCalls = 0;
int gGlyphKind = -1;
ImU32 gGlyphColour = 0;
void countingGlyph(ImDrawList*, ImVec2, float, int kind, ImU32 colour) {
    ++gGlyphCalls;
    gGlyphKind = kind;
    gGlyphColour = colour;
}

}  // namespace

TEST_CASE("a menu row draws its glyph", "[awlui][menu]") {
    gGlyphCalls = 0;
    runFrames(nullptr, [&](int) {
        awlui::MenuItemSpec row;
        row.label = "Soak";
        row.glyph = countingGlyph;
        row.glyphKind = 3;
        row.glyphColour = IM_COL32(70, 150, 255, 255);
        awlui::MenuItem(row);
    }, 1);
    CHECK(gGlyphCalls == 1);
    CHECK(gGlyphKind == 3);
    CHECK(gGlyphColour == IM_COL32(70, 150, 255, 255));
}

TEST_CASE("a combo shows the current item's glyph before its label", "[awlui][menu]") {
    gGlyphCalls = 0;
    gGlyphKind = -1;
    float plainWidth = 0.0f;
    float glyphWidth = 0.0f;
    runFrames(nullptr, [&](int) {
        awlui::ComboItem items[2];
        items[0].label = "a circle";
        items[0].glyph = countingGlyph;
        items[0].glyphKind = 0;
        items[1].label = "a cone";
        items[1].glyph = countingGlyph;
        items[1].glyphKind = 2;
        int current = 1;
        awlui::Combo("##shape", &current, items, 2);
        glyphWidth = awlui::ComboWidth(items, 2);
        items[0].glyph = nullptr;
        items[1].glyph = nullptr;
        plainWidth = awlui::ComboWidth(items, 2);
    }, 1);
    CHECK(gGlyphCalls == 1);
    CHECK(gGlyphKind == 2);
    CHECK(glyphWidth > plainWidth);
}

TEST_CASE("a ringed lane icon is drawn last and answers the mouse", "[awlui][timeline]") {
    int hovered = -1;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 0) io.AddMousePosEvent(110.0f, 110.0f);
    }, [&](int) {
        awlui::PullAxis axis;
        axis.x0 = 100.0f;
        axis.x1 = 300.0f;
        axis.lengthMs = 20000;
        // Two icons at the same spot: the ringed one comes first in the list
        awlui::LaneIcon icons[2];
        icons[0].ms = 1000;
        icons[0].ringed = true;
        icons[1].ms = 1000;
        icons[1].faded = true;
        hovered = awlui::IconLane(axis, 100.0f, 22.0f, 1, 20.0f, icons, 2, 0);
    }, 2);
    CHECK(hovered == 0);
}

TEST_CASE("scene input: buttons, wheel, movement and keys for the 3D view", "[awlui][layout][scene]") {
    bool rightClicked = false;
    bool rightReleased = false;
    bool middleHeld = false;
    float wheel = 0.0f;
    ImVec2 moved(0.0f, 0.0f);
    int lastFrame = -1;
    bool framesCount = true;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) io.AddMousePosEvent(900.0f, 650.0f);
        if (frame == 2) io.AddMousePosEvent(910.0f, 655.0f);
        if (frame == 3) io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        if (frame == 4) io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        if (frame == 5) io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
        if (frame == 6) io.AddMouseWheelEvent(0.0f, 1.0f);
    }, [&](int frame) {
        if (awlui::MouseClicked(awlui::MouseButton::Right)) rightClicked = frame == 3;
        if (awlui::MouseReleased(awlui::MouseButton::Right)) rightReleased = frame == 4;
        if (frame == 5) middleHeld = awlui::MouseDown(awlui::MouseButton::Middle);
        if (frame == 6) wheel = awlui::MouseWheel();
        if (frame == 2) moved = awlui::MouseMoved();
        const int number = awlui::FrameNumber();
        if (lastFrame >= 0 && number != lastFrame + 1) framesCount = false;
        lastFrame = number;
    }, 8);
    CHECK(rightClicked);
    CHECK(rightReleased);
    CHECK(middleHeld);
    CHECK(wheel == 1.0f);
    CHECK(moved.x == 10.0f);
    CHECK(moved.y == 5.0f);
    CHECK(framesCount);

    // The scene's keys still work with a menu open, where page keys don't
    int scenePresses = 0;
    int pagePresses = 0;
    bool held = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 2) io.AddKeyEvent(ImGuiKey_Q, true);
        if (frame == 3) io.AddKeyEvent(ImGuiKey_Q, false);
    }, [&](int frame) {
        if (frame == 1) awlui::OpenMenu("##scene_menu");
        if (awlui::BeginMenuPopup("##scene_menu")) {
            awlui::MenuItem("Item");
            awlui::EndMenuPopup();
        }
        if (awlui::SceneKeyPressed(ImGuiKey_Q)) ++scenePresses;
        if (awlui::KeyPressed(ImGuiKey_Q)) ++pagePresses;
        if (frame == 2) held = awlui::SceneKeyHeld(ImGuiKey_Q);
    }, 5);
    CHECK(scenePresses == 1);
    CHECK(pagePresses == 0);
    CHECK(held);
}

TEST_CASE("scene input: a dragged hit area, clicks on it, typing and pending input", "[awlui][layout][scene]") {
    bool clicked = false;
    bool dragged = false;
    bool quietSeen = false;
    runFrames([&](int frame, ImGuiIO& io) {
        if (frame == 1) io.AddMousePosEvent(50.0f, 50.0f);
        if (frame == 2) io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        if (frame == 3) io.AddMousePosEvent(80.0f, 60.0f);
        if (frame == 4) io.AddMousePosEvent(110.0f, 70.0f);
        if (frame == 5) io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    }, [&](int frame) {
        if (frame >= 1 && !awlui::InputPending()) quietSeen = true;
        awlui::MoveTo(ImVec2(20.0f, 20.0f));
        awlui::HitArea("##scene_canvas", ImVec2(200.0f, 200.0f));
        if (awlui::LastItemClicked()) clicked = true;
        if (awlui::LastItemDragged()) dragged = true;
        CHECK_FALSE(awlui::Typing());
    }, 7);
    CHECK(clicked);
    CHECK(dragged);
    CHECK(quietSeen);

    // Measuring, drawing by hand and forgetting a window's place
    runFrames(nullptr, [&](int) {
        const ImVec2 size = awlui::TextSize("Minimap");
        CHECK(size.x > 0.0f);
        CHECK(size.y == awlui::TextLineHeight());
        CHECK(awlui::CurrentFont() != nullptr);
        CHECK(awlui::DrawList() != nullptr);
        CHECK(awlui::SceneDrawList() != nullptr);
        CHECK(awlui::FontAtlasSize().x > 0.0f);
        awlui::ImageItem(ImTextureID{1}, ImVec2(16.0f, 16.0f));
        CHECK(awlui::LastItemMax().x - awlui::LastItemMin().x == 16.0f);
        awlui::ForgetWindowPlace("###awl.minimap");
    }, 2);
}

TEST_CASE("Every font draws the first one's Chinese and Korean glyphs at its own size", "[awlui][fonts]") {
    ImFontAtlas atlas;
    ImFontConfig config;
    config.SizePixels = 13.0f;
    ImFont* body = atlas.AddFontDefault(&config);
    config.SizePixels = 26.0f;
    ImFont* heading = atlas.AddFontDefault(&config);
    REQUIRE(atlas.Build());

    constexpr ImWchar kHan = 0x6843;
    body->AddGlyph(nullptr, kHan, 1.0f, 2.0f, 11.0f, 12.0f, 0.1f, 0.2f, 0.3f, 0.4f, 12.0f);
    body->BuildLookupTable();
    const int latin = heading->Glyphs.Size;
    CHECK(heading->FindGlyphNoFallback(kHan) == nullptr);

    awlui::theme::ShareCjkGlyphs(atlas);
    const ImFontGlyph* shared = heading->FindGlyphNoFallback(kHan);
    REQUIRE(shared);
    CHECK(shared->X1 == 22.0f);
    CHECK(shared->Y0 == 4.0f);
    CHECK(shared->AdvanceX == 24.0f);
    CHECK(shared->U0 == 0.1f);
    CHECK(heading->FindGlyphNoFallback('A'));

    // Once each, however often the atlas is gone over
    const int size = heading->Glyphs.Size;
    CHECK(size > latin);
    awlui::theme::ShareCjkGlyphs(atlas);
    CHECK(heading->Glyphs.Size == size);
}

TEST_CASE("Esc held down steps back once", "[awlui][keys]") {
    // A repeat would close the page behind too, and quit on the home page
    int escapes = 0;
    int downs = 0;
    awlui_test::runFrames(
        [](int frame, ImGuiIO& io) {
            if (frame != 2) return;
            io.AddKeyEvent(ImGuiKey_Escape, true);
            io.AddKeyEvent(ImGuiKey_PageDown, true);
        },
        [&](int) {
            if (awlui::KeyPressed(ImGuiKey_Escape)) ++escapes;
            if (awlui::KeyPressed(ImGuiKey_PageDown)) ++downs;
        },
        90);
    CHECK(escapes == 1);
    CHECK(downs > 1);
}

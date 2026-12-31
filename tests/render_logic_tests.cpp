// Logic from the replay view that runs without a GPU: playback timing,
// and whatever else in UIManager can be checked on plain data.

#include <catch2/catch_test_macros.hpp>
#include "Playback/PlaybackController.h"
#include "Core/FramePacing.h"
#include "Geometry/BakedModelPack.h"
#include "Animation/AngleMath.h"
#include "UI/Panels/IconTextOverlay.h"
#include "Rendering/FloorMode.h"
#include "Rendering/NameplateLayout.h"
#include <catch2/catch_approx.hpp>
#include <imgui.h>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// PlaybackController frame delta

TEST_CASE("playback advances by the frame delta", "[playback]") {
    PlaybackController playback;
    playback.loadTimeRange(0, 60000);
    playback.play();

    playback.update(0.016);
    REQUIRE(playback.getCurrentTime() == 16);
}

TEST_CASE("a stalled frame does not jump playback", "[playback]") {
    PlaybackController playback;
    playback.loadTimeRange(0, 60000);
    playback.play();

    // Coming back from a menu or a minimized window after 30 seconds
    playback.update(30.0);
    REQUIRE(playback.getCurrentTime() ==
            static_cast<int32_t>(PlaybackController::kMaxFrameDeltaSeconds * 1000.0));
}

TEST_CASE("a window in the background draws less, at the right replay speed", "[playback][pacing]") {
    using namespace frame_pacing;
    REQUIRE(frameSeconds(true, false) == 1.0 / kActiveFps);
    REQUIRE(frameSeconds(true, true) == 1.0 / kActiveFps);
    REQUIRE(frameSeconds(false, false) == 1.0 / kBackgroundFps);

    // A frame late enough to be clamped would play the replay in slow motion
    const double playing = frameSeconds(false, true);
    REQUIRE(playing < PlaybackController::kMaxFrameDeltaSeconds);

    PlaybackController playback;
    playback.loadTimeRange(0, 60000);
    playback.play();
    for (int i = 0; i < 150; ++i) playback.update(playing);
    REQUIRE(playback.getCurrentTime() >= 9999);
    REQUIRE(playback.getCurrentTime() <= 10000);
}

TEST_CASE("a pull that was changed plays on from where it is", "[playback]") {
    PlaybackController playback;
    playback.loadTimeRange(0, 60000);
    playback.setSpeed(2.0f);
    playback.setCurrentTime(40000);
    playback.play();

    playback.changeTimeRange(0, 90000);
    CHECK(playback.getCurrentTime() == 40000);
    CHECK(playback.isPlaying());
    CHECK(playback.getSpeed() == 2.0f);
    CHECK(playback.getMaxTime() == 90000);
    playback.update(0.05);
    CHECK(playback.getCurrentTime() == 40100);

    // It got shorter than where it was
    playback.changeTimeRange(0, 30000);
    CHECK(playback.getCurrentTime() == 30000);
}

TEST_CASE("loading the next fight starts it from 0:00, paused", "[playback]") {
    PlaybackController playback;
    playback.loadTimeRange(-5000, 60000);
    playback.setSpeed(2.0f);
    playback.setCurrentTime(40000);
    playback.play();
    playback.update(0.00045);  // 0.9 ms at double speed, held back as a fraction

    playback.loadTimeRange(-2000, 90000);
    REQUIRE(playback.getCurrentTime() == 0);
    REQUIRE_FALSE(playback.isPlaying());
    REQUIRE(playback.getSpeed() == 2.0f);

    // 0.6 ms: a whole millisecond only if the old fraction carried over
    playback.play();
    playback.update(0.0003);
    REQUIRE(playback.getCurrentTime() == 0);
}

TEST_CASE("a negative frame delta does not rewind playback", "[playback]") {
    PlaybackController playback;
    playback.loadTimeRange(0, 60000);
    playback.setCurrentTime(5000);
    playback.play();

    playback.update(-1.0);
    REQUIRE(playback.getCurrentTime() == 5000);
}

TEST_CASE("without looping, playback stops on the last moment, paused", "[playback]") {
    // How Play Along plays a pull: once through
    PlaybackController playback;
    playback.loadTimeRange(0, 1000);
    playback.setLoop(false);
    playback.setCurrentTime(950);
    playback.play();

    playback.update(0.1);
    REQUIRE(playback.getCurrentTime() == 1000);
    REQUIRE_FALSE(playback.isPlaying());
    playback.update(0.1);
    REQUIRE(playback.getCurrentTime() == 1000);
}

TEST_CASE("looping is the default: the end goes back to 0:00 and keeps playing", "[playback]") {
    PlaybackController playback;
    playback.loadTimeRange(-3000, 1000);
    playback.setCurrentTime(950);
    playback.play();

    playback.update(0.1);
    REQUIRE(playback.getCurrentTime() == 0);
    REQUIRE(playback.isPlaying());
}

TEST_CASE("the pre-pull plays through to the pull", "[playback]") {
    // Play Along kept time unsigned, so a log that starts before the pull
    // never got going
    PlaybackController playback;
    playback.loadTimeRange(-5000, 60000);
    playback.setCurrentTime(-50);
    playback.play();

    playback.update(0.1);
    REQUIRE(playback.getCurrentTime() == 50);
}

TEST_CASE("playback speed doesn't depend on the frame rate", "[playback]") {
    // The same second of play at 30, 144 and 500 frames a second
    for (const int fps : {30, 144, 500}) {
        PlaybackController playback;
        playback.loadTimeRange(0, 60000);
        playback.play();
        for (int frame = 0; frame < fps; ++frame) playback.update(1.0 / fps);
        REQUIRE(std::abs(playback.getCurrentTime() - 1000) <= 1);
    }
}

// Baked model pack validation

namespace {

struct PackModel {
    std::string name;
    uint32_t vertexCount;
    std::vector<uint32_t> indices;
};

template <typename T>
void put(std::vector<uint8_t>& out, const T& value) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

// Builds a version 2 .awmp in the layout BakedModelPack.h describes
std::vector<uint8_t> buildPack(const std::vector<PackModel>& models,
                               const std::vector<std::pair<uint32_t, std::string>>& assignments = {}) {
    size_t headerSize = 16;
    for (const auto& m : models) {
        headerSize += 2 + m.name.size() + 4 + 4 + 8 + 8;
    }
    for (const auto& [npcId, model] : assignments) headerSize += 4 + 2 + model.size();
    size_t blobStart = (headerSize + 3) & ~size_t{3};

    std::vector<uint8_t> out;
    out.insert(out.end(), {'A', 'W', 'M', 'P'});
    put(out, uint32_t{2});
    put(out, static_cast<uint32_t>(models.size()));
    put(out, static_cast<uint32_t>(assignments.size()));

    std::vector<uint8_t> blobs;
    for (const auto& m : models) {
        uint64_t vertOff = blobStart + blobs.size();
        blobs.resize(blobs.size() + m.vertexCount * sizeof(Vertex3D));
        uint64_t idxOff = blobStart + blobs.size();
        for (uint32_t index : m.indices) put(blobs, index);

        put(out, static_cast<uint16_t>(m.name.size()));
        out.insert(out.end(), m.name.begin(), m.name.end());
        put(out, m.vertexCount);
        put(out, static_cast<uint32_t>(m.indices.size()));
        put(out, vertOff);
        put(out, idxOff);
    }
    for (const auto& [npcId, model] : assignments) {
        put(out, npcId);
        put(out, static_cast<uint16_t>(model.size()));
        out.insert(out.end(), model.begin(), model.end());
    }
    out.resize(blobStart, 0);
    out.insert(out.end(), blobs.begin(), blobs.end());
    return out;
}

std::string writePack(const std::string& fileName, const std::vector<uint8_t>& bytes) {
    auto path = std::filesystem::temp_directory_path() / fileName;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path.string();
}

}  // namespace

TEST_CASE("a name never covers the marker under it", "[nameplates]") {
    // Small and large text, a far and a close camera
    for (const float nameHeight : {12.0f, 16.0f, 32.0f}) {
        for (const float radius : {4.0f, 15.0f, 80.0f}) {
            const NameplateLayout layout = NameplateLayout::above(500.0f, radius, nameHeight);
            CHECK(layout.nameTop + nameHeight < 500.0f - radius);
            CHECK(layout.barTop + NameplateLayout::kBarHeight < layout.nameTop);
            CHECK(layout.aurasBottom < layout.barTop);
        }
    }
}

TEST_CASE("baked pack loads models whose indices fit", "[models][awmp]") {
    auto path = writePack("render_logic_ok.awmp", buildPack({{"tri", 3, {0, 1, 2}}}));

    BakedModelPack pack;
    REQUIRE(pack.load(path));
    REQUIRE(pack.find("tri") != nullptr);
    REQUIRE(pack.find("tri")->indexCount == 3);

    std::filesystem::remove(path);
}

TEST_CASE("baked pack rejects a model with an index past its vertices", "[models][awmp]") {
    auto path = writePack("render_logic_bad_index.awmp",
                          buildPack({{"good", 3, {0, 1, 2}}, {"bad", 3, {0, 1, 3}}}));

    BakedModelPack pack;
    REQUIRE(pack.load(path));
    REQUIRE(pack.find("good") != nullptr);
    REQUIRE(pack.find("bad") == nullptr);

    std::filesystem::remove(path);
}

TEST_CASE("two seasons' packs load together, the later one counting where they differ", "[models][awmp]") {
    auto oldPath = writePack("render_logic_old.awmp",
                             buildPack({{"wolf", 3, {0, 1, 2}}, {"crab", 3, {0, 1, 2}}}, {{10, "wolf"}, {11, "crab"}}));
    auto newPath = writePack("render_logic_new.awmp",
                             buildPack({{"wolf", 3, {0, 1, 2, 2, 1, 0}}, {"owl", 3, {0, 1, 2}}}, {{11, "owl"}, {12, "wolf"}}));

    BakedModelPack pack;
    REQUIRE(pack.load(oldPath));
    REQUIRE(pack.load(newPath));
    CHECK(pack.modelCount() == 3);
    REQUIRE(pack.find("crab") != nullptr);   // still readable from the first file
    CHECK(pack.find("crab")->indexCount == 3);
    REQUIRE(pack.find("wolf") != nullptr);
    CHECK(pack.find("wolf")->indexCount == 6);
    using Assignments = std::vector<std::pair<uint32_t, std::string>>;
    CHECK(pack.assignments() == Assignments{{10, "wolf"}, {11, "owl"}, {12, "wolf"}});

    pack = BakedModelPack();   // lets go of the files
    std::filesystem::remove(oldPath);
    std::filesystem::remove(newPath);
}

TEST_CASE("a failed second pack keeps the first", "[models][awmp]") {
    auto goodPath = writePack("render_logic_first.awmp", buildPack({{"tri", 3, {0, 1, 2}}}));
    // Broken in its header; a bad model inside a sound pack is only found
    // when it is asked for (see the test above)
    auto badBytes = buildPack({{"tri", 3, {0, 1, 2}}});
    badBytes[0] = 'X';
    auto badPath = writePack("render_logic_second.awmp", badBytes);

    BakedModelPack pack;
    REQUIRE(pack.load(goodPath));
    REQUIRE_FALSE(pack.load(badPath));
    REQUIRE_FALSE(pack.load(goodPath + ".missing"));

    REQUIRE(pack.modelCount() == 1);
    REQUIRE(pack.find("tri") != nullptr);

    std::filesystem::remove(goodPath);
    std::filesystem::remove(badPath);
}

// Facing angle blending

namespace {

// Distance between two angles the short way round
float angleDistance(float a, float b) {
    float d = std::fabs(a - b);
    return d > angle_math::kPi ? angle_math::kTwoPi - d : d;
}

}  // namespace

TEST_CASE("averaging facings across the wrap stays near zero", "[angles]") {
    float mean = angle_math::addToAngleMean(0.0f, 6.2f, 1);
    mean = angle_math::addToAngleMean(mean, 0.1f, 2);

    // Midpoint of 6.2 and 0.1 the short way is about 0.0084, not 3.15
    REQUIRE(angleDistance(mean, 0.0084f) < 0.001f);
    REQUIRE(mean >= 0.0f);
    REQUIRE(mean < angle_math::kTwoPi);
}

TEST_CASE("averaging facings away from the wrap matches the plain mean", "[angles]") {
    float mean = angle_math::addToAngleMean(0.0f, 1.0f, 1);
    mean = angle_math::addToAngleMean(mean, 1.2f, 2);
    mean = angle_math::addToAngleMean(mean, 1.4f, 3);

    REQUIRE(mean == Catch::Approx(1.2f).margin(0.0001f));
}

TEST_CASE("interpolating facing takes the short way round", "[angles]") {
    REQUIRE(angleDistance(angle_math::lerpAngle(6.2f, 0.1f, 0.5f), 0.0084f) < 0.001f);
    REQUIRE(angle_math::lerpAngle(0.1f, 6.2f, 0.0f) == Catch::Approx(0.1f));
    REQUIRE(angle_math::lerpAngle(1.0f, 2.0f, 0.25f) == Catch::Approx(1.25f));
}

// Aura icon countdowns

TEST_CASE("an aura with no end in the log shows no countdown", "[aura-icons]") {
    // AuraInstance marks a still-active aura with INT32_MAX
    REQUIRE(icon_overlay::auraRemainingMs(INT32_MAX, 5000) == 0);
}

TEST_CASE("aura countdown is the time until removal", "[aura-icons]") {
    REQUIRE(icon_overlay::auraRemainingMs(12000, 5000) == 7000);
    REQUIRE(icon_overlay::auraRemainingMs(5000, 5000) == 0);
    REQUIRE(icon_overlay::auraRemainingMs(4000, 5000) == 0);
}

TEST_CASE("countdown text switches format by remaining time", "[aura-icons]") {
    char text[16];
    icon_overlay::formatCountdown(text, sizeof(text), 65000);
    REQUIRE(std::string(text) == "1:05");
    icon_overlay::formatCountdown(text, sizeof(text), 12400);
    REQUIRE(std::string(text) == "12");
    icon_overlay::formatCountdown(text, sizeof(text), 4300);
    REQUIRE(std::string(text) == "4.3");
}

// Floor shader mode

TEST_CASE("an encounter texture draws as a texture without a world map", "[floor]") {
    REQUIRE(floorDrawsTexture(false, true, false));
}

TEST_CASE("the floor draws the grid only when there is nothing to sample", "[floor]") {
    REQUIRE(floorDrawsTexture(false, false, true));
    REQUIRE_FALSE(floorDrawsTexture(false, false, false));
    REQUIRE_FALSE(floorDrawsTexture(true, false, true));
}

#include "UI/Panels/Frames/RaidFrameGrid.h"

TEST_CASE("raid frames keep groups of five while they fit across", "[raidframes]") {
    const RaidFrameGrid grid = layoutRaidFrameGrid(20, 400.0f, 4.0f, 2.0f, 70.0f, 120.0f);
    CHECK(grid.columns == 4);
    CHECK(grid.rows == 5);
}

TEST_CASE("raid frames reflow when the groups don't fit across", "[raidframes]") {
    // The left column at 1600x900: four groups of 70 px don't fit in 262
    const RaidFrameGrid grid = layoutRaidFrameGrid(20, 262.0f, 4.0f, 2.0f, 70.0f, 120.0f);
    CHECK(grid.columns == 3);
    CHECK(grid.rows == 7);
    CHECK(grid.columns * grid.rows >= 20);
    CHECK(grid.columns * grid.cellWidth + (grid.columns - 1) * 2.0f <= 262.0f - 8.0f + 0.01f);
}

TEST_CASE("raid frames give one column when nothing wider fits", "[raidframes]") {
    const RaidFrameGrid grid = layoutRaidFrameGrid(7, 60.0f, 4.0f, 2.0f, 70.0f, 120.0f);
    CHECK(grid.columns == 1);
    CHECK(grid.rows == 7);
}

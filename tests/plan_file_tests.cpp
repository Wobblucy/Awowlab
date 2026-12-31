// The file of a plan that is open: who writes to it, and how badly, mustn't take the plan off the screen.
#include <catch2/catch_test_macros.hpp>
#include "Core/Plan/PlanFile.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace fight_plan;

namespace {

std::string planOf(double seconds) {
    return R"({"format": 1, "encounter": 3541, "encounterName": "Test Boss", "seconds": )" + std::to_string(seconds) + R"(,
        "map": 2711, "middle": [0, 0], "players": [{"id": "tank", "spec": 73}],
        "enemies": [{"id": "boss", "name": "Test Boss", "npc": 266276, "boss": true, "at": [0, 20]}]})";
}

// A file of its own for each test, gone after it
struct PlanOnDisk {
    std::filesystem::path path;
    mutable int writes = 0;

    explicit PlanOnDisk(const char* name, const std::string& text)
        : path(std::filesystem::temp_directory_path() / (std::string("awowlab_") + name + ".awplan")) {
        write(text);
    }
    ~PlanOnDisk() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    void write(const std::string& text) const {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
        // The tests' seconds take no time at all, so two versions could have been written at the same moment
        std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(writes++));
    }
};

// Everything the follower has to say in the next `seconds`, looked at sixty times a second
struct Watch {
    PlanFollower follower;
    double now = 0;

    std::vector<PlanFollower::News> during(double seconds) {
        std::vector<PlanFollower::News> all;
        for (const double end = now + seconds; now < end; now += 1.0 / 60) {
            if (auto news = follower.look(now)) all.push_back(std::move(*news));
        }
        return all;
    }
};

}  // namespace

TEST_CASE("A plan's file that nobody touches is no news", "[fight-plan][plan-file]") {
    const PlanOnDisk file("untouched", planOf(60));
    Watch watch{PlanFollower(file.path, planOf(60))};
    CHECK(watch.during(5).empty());
    // Written again with the same in it
    file.write(planOf(60));
    CHECK(watch.during(5).empty());
}

TEST_CASE("What the app saves itself is no news, and what others write still is", "[fight-plan][plan-file]") {
    const PlanOnDisk file("saved", planOf(60));
    Watch watch{PlanFollower(file.path, planOf(60))};
    CHECK(watch.during(2).empty());
    for (int i = 1; i <= 5; ++i) {
        const auto kept = writePlanFile(file.path, planOf(60 + i), watch.follower.known());
        REQUIRE(kept);
        CHECK_FALSE(*kept);
        watch.follower.saved(planOf(60 + i));
        CHECK(watch.during(0.3).empty());
    }
    CHECK(readPlanFile(file.path).value() == planOf(65));
    CHECK(watch.during(3).empty());
    file.write(planOf(90));
    const auto news = watch.during(2);
    REQUIRE(news.size() == 1);
    REQUIRE(news[0].plan);
    CHECK(news[0].plan->seconds == 90);
}

TEST_CASE("Saving keeps what somebody else wrote in the file meanwhile", "[fight-plan][plan-file]") {
    const PlanOnDisk file("others", planOf(60));
    file.write("{ half a pl");
    const auto kept = writePlanFile(file.path, planOf(61), planOf(60));
    REQUIRE(kept);
    REQUIRE(*kept);
    CHECK(readPlanFile(**kept).value() == "{ half a pl");
    CHECK(readPlanFile(file.path).value() == planOf(61));
    std::error_code error;
    std::filesystem::remove(**kept, error);
    // Gone altogether: it is simply written again
    std::filesystem::remove(file.path, error);
    const auto again = writePlanFile(file.path, planOf(62), planOf(61));
    REQUIRE(again);
    CHECK_FALSE(*again);
    CHECK(readPlanFile(file.path).value() == planOf(62));
    CHECK_FALSE(writePlanFile(file.path / "not a folder" / "x.awplan", planOf(1), planOf(1)));
}

TEST_CASE("A plan's name makes a file name", "[fight-plan][plan-file]") {
    const auto folder = std::filesystem::temp_directory_path();
    CHECK(planFileFor(folder, "Xal'atath: Stage 1/2?").filename() == "Xal'atath Stage 12.awplan");
    CHECK(planFileFor(folder, "...").filename() == "plan.awplan");
    const PlanOnDisk there("twice", planOf(60));
    CHECK(planFileFor(folder, "awowlab_twice").filename() == "awowlab_twice 2.awplan");
}

TEST_CASE("Each new version of a plan's file is read once", "[fight-plan][plan-file]") {
    const PlanOnDisk file("versions", planOf(60));
    Watch watch{PlanFollower(file.path, planOf(60))};
    for (int i = 1; i <= 100; ++i) {
        INFO("version " << i);
        file.write(planOf(60 + i));
        const auto news = watch.during(1);
        REQUIRE(news.size() == 1);
        REQUIRE(news[0].plan);
        CHECK(news[0].plan->seconds == 60 + i);
        CHECK(news[0].problem.empty());
    }
}

TEST_CASE("A plan that changed between reading it and following it is noticed", "[fight-plan][plan-file]") {
    const PlanOnDisk file("inbetween", planOf(90));
    Watch watch{PlanFollower(file.path, planOf(60))};
    const auto news = watch.during(1);
    REQUIRE(news.size() == 1);
    CHECK(news[0].plan->seconds == 90);
}

TEST_CASE("A plan's file caught half-written says nothing until it stays that way", "[fight-plan][plan-file]") {
    const PlanOnDisk file("half", planOf(60));
    Watch watch{PlanFollower(file.path, planOf(60))};
    const std::string next = planOf(90);
    file.write(next.substr(0, next.size() / 2));
    CHECK(watch.during(0.6).empty());

    SECTION("the rest comes") {
        file.write(next);
        const auto news = watch.during(1);
        REQUIRE(news.size() == 1);
        CHECK(news[0].plan->seconds == 90);
    }
    SECTION("the rest never comes") {
        const auto news = watch.during(5);
        REQUIRE(news.size() == 1);
        CHECK_FALSE(news[0].plan);
        CHECK_FALSE(news[0].problem.empty());
        // Put right later, the message goes with the new version
        file.write(next);
        const auto later = watch.during(1);
        REQUIRE(later.size() == 1);
        CHECK(later[0].plan);
        CHECK(later[0].problem.empty());
    }
}

TEST_CASE("A broken plan's file put back as it was takes the message away", "[fight-plan][plan-file]") {
    const PlanOnDisk file("broken", planOf(60));
    Watch watch{PlanFollower(file.path, planOf(60))};
    file.write("not a plan");
    REQUIRE(watch.during(2).size() == 1);
    file.write("not a plan at all");
    CHECK(watch.during(2).size() <= 1);
    file.write(planOf(60));
    const auto news = watch.during(2);
    REQUIRE(news.size() == 1);
    CHECK_FALSE(news[0].plan);
    CHECK(news[0].problem.empty());
}

TEST_CASE("A plan's file that is gone is said once, and followed when it is back", "[fight-plan][plan-file]") {
    const PlanOnDisk file("gone", planOf(60));
    Watch watch{PlanFollower(file.path, planOf(60))};
    std::filesystem::remove(file.path);

    SECTION("gone for a moment, as some programs save") {
        CHECK(watch.during(0.4).empty());
        file.write(planOf(90));
        const auto news = watch.during(1);
        REQUIRE(news.size() == 1);
        CHECK(news[0].plan);
    }
    SECTION("gone for good") {
        const auto news = watch.during(5);
        REQUIRE(news.size() == 1);
        CHECK_FALSE(news[0].problem.empty());
        file.write(planOf(90));
        const auto back = watch.during(1);
        REQUIRE(back.size() == 1);
        CHECK(back[0].plan);
    }
}

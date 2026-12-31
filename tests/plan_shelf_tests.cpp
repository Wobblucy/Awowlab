// The plans the planner's page lists
#include <catch2/catch_test_macros.hpp>
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanShelf.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace fight_plan;
namespace fs = std::filesystem;

namespace {

std::string planNamed(const std::string& name) {
    return R"({"format": 1, "name": ")" + name + R"(", "encounter": 3541, "encounterName": "Test Boss", "seconds": 45,
        "map": 2711, "middle": [0, 0], "players": [{"id": "tank", "spec": 73}],
        "enemies": [{"id": "boss", "name": "Test Boss", "npc": 266276, "boss": true, "at": [0, 20]}]})";
}

struct Folders {
    fs::path root = fs::temp_directory_path() / "awowlab_plan_shelf";
    fs::path plans = root / "plans";
    fs::path other = root / fs::path(u8"\u8ba1\u5212");   // not every folder's name is English

    Folders() {
        fs::remove_all(root);
        fs::create_directories(plans);
        fs::create_directories(other);
    }
    ~Folders() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

// `age` in hours
fs::path write(const fs::path& file, const std::string& text, int age) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::hours(age));
    return file;
}

std::vector<std::string> namesOf(const PlanShelf& shelf) {
    std::vector<std::string> names;
    for (const PlanShelf::Entry& e : shelf.entries()) names.push_back(e.plan ? e.plan->name : "broken: " + e.file.filename().string());
    return names;
}

}  // namespace

TEST_CASE("the shelf has the folder's plans and those opened elsewhere, the newest first", "[fight-plan][plan-shelf]") {
    const Folders at;
    write(at.plans / "old.awplan", planNamed("Old"), 30);
    write(at.plans / "new.awplan", planNamed("New"), 1);
    write(at.plans / "notes.txt", "not a plan", 1);
    write(at.plans / "draft.awplan", R"({"format": 1, "encounter": "x"})", 5);
    const fs::path sent = write(at.other / "sent.awplan", planNamed("Sent"), 10);

    PlanShelf shelf(at.plans);
    shelf.look();
    CHECK(namesOf(shelf) == std::vector<std::string>{"New", "broken: draft.awplan", "Old"});
    CHECK_FALSE(shelf.entries()[1].problem.empty());

    shelf.remember(sent);
    shelf.remember(sent);
    shelf.remember(at.plans / "old.awplan");
    // Another time the app is started
    PlanShelf later(at.plans);
    later.look();
    CHECK(namesOf(later) == std::vector<std::string>{"New", "broken: draft.awplan", "Sent", "Old"});

    // A file that is gone leaves the list, one that was put right or changed is read again
    fs::remove(sent);
    write(at.plans / "draft.awplan", planNamed("Draft"), 4);
    write(at.plans / "old.awplan", planNamed("Older"), 0);
    later.look();
    CHECK(namesOf(later) == std::vector<std::string>{"Older", "New", "Draft"});
}

TEST_CASE("a shelf without a folder is empty and makes none by looking", "[fight-plan][plan-shelf]") {
    const Folders at;
    PlanShelf shelf(at.root / "nowhere");
    shelf.look();
    CHECK(shelf.entries().empty());
    CHECK_FALSE(fs::exists(at.root / "nowhere"));
    shelf.remember(write(at.other / "sent.awplan", planNamed("Sent"), 1));
    shelf.look();
    CHECK(namesOf(shelf) == std::vector<std::string>{"Sent"});
}

TEST_CASE("a plan that was downloaded is copied in, once, and others stay where they are", "[fight-plan][plan-shelf]") {
    const Folders at;
    const fs::path downloads = at.root / "downloads";
    fs::create_directories(downloads / "unpacked");
    PlanShelf shelf(at.root / "not yet");
    const std::vector<fs::path> passing{downloads, {}};
    const fs::path sent = write(downloads / "unpacked" / "whatever (1).awplan", planNamed("Sent"), 1);
    const fs::path mine = shelf.bring(sent, passing);
    CHECK(mine == at.root / "not yet" / "Sent.awplan");
    CHECK(fs::exists(sent));
    CHECK(shelf.bring(sent, passing) == mine);
    CHECK(shelf.bring(mine, passing) == mine);
    // Another version of it doesn't touch what was done with the first
    CHECK(shelf.bring(write(sent, planNamed("Sent") + "\n", 1), passing) == at.root / "not yet" / "Sent 2.awplan");
    const fs::path shared = write(at.other / "shared.awplan", planNamed("Shared"), 1);
    CHECK(shelf.bring(shared, passing) == shared);
    // Out of a web page wherever that is
    const fs::path page = write(at.other / "page.html", "<!DOCTYPE html><body>" + std::string(kPlanInPage) + planNamed("Paged") + "</script></body>", 1);
    CHECK(shelf.bring(page, passing) == at.root / "not yet" / "Paged.awplan");
    const fs::path other = write(downloads / "other.html", "<!DOCTYPE html>", 1);
    CHECK(shelf.bring(other, passing) == other);
    shelf.remember(other);
    shelf.look();
    CHECK(shelf.entries().size() == 3);
}

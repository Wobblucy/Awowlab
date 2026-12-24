#include <catch2/catch_all.hpp>
#include "../AwowLab/Core/Cleanup.h"

#include <chrono>
#include <filesystem>
#include <fstream>

namespace {

namespace fs = std::filesystem;

constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

// A WarcraftLogs cache and a Logs folder in their own temp folder
struct Fixture {
    fs::path root;
    fs::path cache;
    fs::path logs;

    Fixture() {
        root = fs::temp_directory_path() /
               ("awowlab-cleanup-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        cache = root / "wcl_cache";
        logs = root / "Logs";
        fs::create_directories(cache);
        fs::create_directories(logs);
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    // A file `daysOld` days old
    static void write(const fs::path& path, const std::string& text, int daysOld) {
        fs::create_directories(path.parent_path());
        std::ofstream(path) << text;
        fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(24 * daysOld));
    }
};

IndexedPull pull(int32_t fightId, uint32_t difficulty, uint32_t keystone = 0) {
    IndexedPull p;
    p.fightId = fightId;
    p.encounterId = 100 + fightId;
    p.difficulty = difficulty;
    p.keystone = keystone;
    return p;
}

IndexedSource report(const std::string& code, std::vector<IndexedPull> pulls) {
    IndexedSource source;
    source.kind = IndexedSource::Kind::Report;
    source.id = code;
    source.pulls = std::move(pulls);
    return source;
}

const cleanup::Entry* find(const cleanup::Scan& scan, const std::string& id) {
    for (const auto& entry : scan.entries) {
        if (entry.id == id || fs::path(entry.id).filename() == id) return &entry;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("A report's kind comes from its downloaded fights only", "[cleanup]") {
    Fixture f;
    // Raid boss downloaded; the report also lists a key that wasn't
    Fixture::write(f.cache / "RaidReport" / "report_meta.json", "{}", 100);
    Fixture::write(f.cache / "RaidReport" / "fight1" / "page1.json", "events", 100);
    // Both kinds downloaded
    Fixture::write(f.cache / "MixedReport" / "report_meta.json", "{}", 100);
    Fixture::write(f.cache / "MixedReport" / "fight1" / "page1.json", "events", 100);
    Fixture::write(f.cache / "MixedReport" / "fight2-player7" / "page1.json", "events", 100);
    // Nothing downloaded
    Fixture::write(f.cache / "EmptyReport" / "report_meta.json", "{}", 100);

    const std::vector<IndexedSource> sources = {
        report("RaidReport", {pull(1, 5), pull(2, 10, 15)}),
        report("MixedReport", {pull(1, 5), pull(2, 10, 12)}),
        report("EmptyReport", {pull(1, 5)}),
    };
    const cleanup::Scan scan = cleanup::scan(sources, f.cache, {}, nowMs());
    REQUIRE(find(scan, "RaidReport"));
    CHECK(find(scan, "RaidReport")->kind == cleanup::Kind::Raid);
    CHECK(find(scan, "MixedReport")->kind == cleanup::Kind::Mixed);
    CHECK(find(scan, "EmptyReport")->kind == cleanup::Kind::Other);
}

TEST_CASE("Age is the newest last-modified time of a report's files", "[cleanup]") {
    Fixture f;
    Fixture::write(f.cache / "Old" / "report_meta.json", "{}", 200);
    Fixture::write(f.cache / "Touched" / "report_meta.json", "{}", 200);
    Fixture::write(f.cache / "Touched" / "fight1" / "page1.json", "events", 2);
    const cleanup::Scan scan = cleanup::scan({}, f.cache, {}, nowMs());

    cleanup::Choice choice;
    choice.days = 90;
    CHECK(cleanup::takes(*find(scan, "Old"), choice, nowMs()));
    CHECK_FALSE(cleanup::takes(*find(scan, "Touched"), choice, nowMs()));
}

TEST_CASE("Mixed logs only go when every kind is chosen", "[cleanup]") {
    Fixture f;
    const fs::path mixed = f.logs / "WoWCombatLog-010126_200000.txt";
    Fixture::write(mixed, "log", 120);
    IndexedSource log;
    log.kind = IndexedSource::Kind::Log;
    log.id = mixed.string();
    IndexedPull boss = pull(0, 16);
    IndexedPull key = pull(0, 8, 12);
    key.dungeonRun = true;
    log.pulls = {boss, key};

    const cleanup::Scan scan = cleanup::scan({log}, f.cache, f.logs, nowMs());
    const cleanup::Entry* entry = find(scan, mixed.filename().string());
    REQUIRE(entry);
    CHECK(entry->kind == cleanup::Kind::Mixed);

    cleanup::Choice raidOnly;
    raidOnly.kind = static_cast<int>(cleanup::Kind::Raid);
    raidOnly.reports = false;
    raidOnly.logs = true;
    CHECK_FALSE(cleanup::takes(*entry, raidOnly, nowMs()));

    cleanup::Choice every = raidOnly;
    every.kind = -1;
    CHECK(cleanup::takes(*entry, every, nowMs()));
}

TEST_CASE("Logs written in the last hour are never offered", "[cleanup]") {
    Fixture f;
    const fs::path fresh = f.logs / "WoWCombatLog-110126_194502.txt";
    std::ofstream(fresh) << "being written";
    const cleanup::Scan scan = cleanup::scan({}, f.cache, f.logs, nowMs());
    CHECK(find(scan, fresh.filename().string()) == nullptr);
    CHECK(scan.logBytes > 0);   // still counted in the size
}

TEST_CASE("Moved or deleted logs are counted, not offered", "[cleanup]") {
    Fixture f;
    IndexedSource gone;
    gone.kind = IndexedSource::Kind::Log;
    gone.id = (f.logs / "WoWCombatLog-gone.txt").string();
    const cleanup::Scan scan = cleanup::scan({gone}, f.cache, f.logs, nowMs());
    CHECK(scan.deadLogs == 1);
    CHECK(scan.entries.empty());
}

TEST_CASE("Purging a report removes its folder whole", "[cleanup]") {
    Fixture f;
    Fixture::write(f.cache / "GoneReport" / "report_meta.json", "{}", 200);
    Fixture::write(f.cache / "GoneReport" / "fight3" / "page1.json", "events", 200);
    const cleanup::Scan scan = cleanup::scan({}, f.cache, {}, nowMs());
    const cleanup::Result result = cleanup::purge(scan.entries, f.cache, nowMs());
    CHECK(result.reports == 1);
    CHECK(result.removed == std::vector<std::string>{"GoneReport"});
    CHECK_FALSE(fs::exists(f.cache / "GoneReport"));
}

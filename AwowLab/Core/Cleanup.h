#pragma once

#include "Core/FightIndex.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Clearing out old fights: WarcraftLogs reports from the cache, and combat
// logs to the Recycle Bin. A scan says what there is without changing
// anything; a purge removes what a choice takes.
namespace cleanup {

// A report's kind comes from its downloaded fights only; a log's from all
// its pulls. One holding both raid and Mythic+ is Mixed, which only a purge
// of every kind takes.
enum class Kind : uint8_t { MythicPlus, Raid, Other, Mixed };
constexpr int kKindCount = 4;

enum class Source : uint8_t { Report, Log };

struct Entry {
    Source source = Source::Report;
    std::string id;           // a report's code or a log's path
    Kind kind = Kind::Other;
    int64_t modifiedMs = 0;   // its files' newest last-modified time
    uint64_t bytes = 0;
};

struct Scan {
    std::vector<Entry> entries;
    uint64_t cacheBytes = 0;  // the whole WarcraftLogs cache
    uint64_t logBytes = 0;    // the combat logs the app knows of
    int deadLogs = 0;         // index entries for logs no longer on disk
};

// Every cached report and every known combat log: indexed ones, and any
// in `logsFolder`. A log modified within the last hour may still be in
// use, so it is left out.
Scan scan(const std::vector<IndexedSource>& sources, const std::filesystem::path& cacheDir,
          const std::filesystem::path& logsFolder, int64_t nowMs);

// What a purge takes
struct Choice {
    int kind = -1;        // a Kind (not Mixed), or -1 for every kind, Mixed too
    bool reports = true;  // WarcraftLogs reports
    bool logs = false;    // combat logs
    int days = 90;        // not modified in this many days
};
bool takes(const Entry& entry, const Choice& choice, int64_t nowMs);

struct Result {
    int reports = 0;
    uint64_t reportBytes = 0;
    int logs = 0;
    uint64_t logBytes = 0;
    int logsKept = 0;     // in use, or on a drive with no Recycle Bin
    std::vector<std::string> removed;   // the ids that went, for the index
};

// Deletes the entries: a report's folder from the cache, a log to the
// Recycle Bin. A log that is open, was modified in the last hour, or sits
// where there is no Recycle Bin is kept rather than deleted for good.
Result purge(const std::vector<Entry>& entries, const std::filesystem::path& cacheDir, int64_t nowMs);

// "1.4 GB", "212 MB", "86 KB"
std::string formatBytes(uint64_t bytes);

}  // namespace cleanup

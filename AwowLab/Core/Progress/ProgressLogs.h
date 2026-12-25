#pragma once

#include "Core/Progress/PullFacts.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Finding a boss's pulls in the combat logs on this PC. A night's log is a
// gigabyte or more, so each is searched once for where its pulls are, and
// each pull is read once and kept in short (PullFacts); a log WoW is still
// writing is searched on from where the last look ended.
namespace progress {

// One raid pull in a log
struct LoggedPull {
    uint64_t startByte = 0;      // after the line that starts it
    uint64_t endByte = 0;        // before the line that ends it
    int32_t startMs = 0;         // from the log's first line, which is how the app names a pull
    int64_t startedAtMs = 0;     // the log's own clock
    int32_t durationMs = 0;
    uint32_t encounterId = 0;
    uint32_t difficulty = 0;     // the game's numbering
    bool kill = false;
    std::string name;            // in the log's language
};

struct LogFile {
    std::string path;            // UTF-8
    uint64_t size = 0;           // when it was searched
    int64_t modifiedMs = 0;
    uint64_t searchedTo = 0;     // everything before this is known
    int64_t firstLineMs = 0;     // the clock of its first line
    std::vector<LoggedPull> pulls;
};

// Raid Finder, Normal, Heroic and Mythic
bool isRaid(uint32_t difficulty);

// A line that starts or ends a pull, as it stands in the log; false when it
// isn't one or is cut short
bool readPullStart(std::string_view line, LoggedPull& pull);
bool readPullEnd(std::string_view line, LoggedPull& pull);

// The combat logs in these folders and the folders inside them, and those of
// these files that exist: the newest first, each once
std::vector<std::filesystem::path> findLogs(const std::vector<std::filesystem::path>& places);

// Searches a log for raid pulls, from `known` on when that is the same log
// and shorter. Empty when the file can't be read or `stop` was set. `done`
// counts the bytes gone through.
std::optional<LogFile> searchLog(const std::filesystem::path& path, const LogFile* known, const std::atomic<bool>& stop,
                                 std::atomic<uint64_t>& done);

// A pull in short: from `cache` when it was read before, else from its log,
// and then kept there
std::optional<PullFacts> loadPull(const LogFile& log, const LoggedPull& pull, const std::filesystem::path& cache);

// Whether a pull was read before, so its log isn't needed any more
bool isKept(const LoggedPull& pull, const std::filesystem::path& cache);

// What is known of every log, between runs
std::vector<LogFile> loadLogList(const std::filesystem::path& file);
bool saveLogList(const std::filesystem::path& file, const std::vector<LogFile>& logs);

}  // namespace progress

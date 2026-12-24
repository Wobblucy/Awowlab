#pragma once

#include <cstdint>
#include <filesystem>

// What the Logs folder says about combat logging: whether it is there, the
// newest log in it, and whether that log was written with Advanced Combat
// Logging on. Only the chosen folder is read, nothing else of the game's.
// A few file operations, so the home page runs it when it opens rather than
// every frame.
struct SetupProbe {
    enum class Logging : uint8_t { On, Off, Unknown };

    std::filesystem::path folder;    // the Logs folder looked in
    bool folderFound = false;
    // From the newest log's first line (ADVANCED_LOG_ENABLED); Unknown when
    // there is no log yet or its first line can't be read
    Logging advancedLogging = Logging::Unknown;
    std::filesystem::path newestLog; // empty when there is no log yet
    uint64_t newestSize = 0;
    int64_t newestModifiedMs = 0;    // Unix epoch ms
};

// Looks in `logsFolder` (normally awow::combatLogsFolder())
SetupProbe probeSetup(const std::filesystem::path& logsFolder);

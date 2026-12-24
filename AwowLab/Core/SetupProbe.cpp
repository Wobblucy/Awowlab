#include "Core/SetupProbe.h"

#include <chrono>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace {

// WoW writes a log per session, named WoWCombatLog-<date>_<time>.txt
bool isCombatLog(const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    return name.rfind("WoWCombatLog", 0) == 0 && path.extension() == ".txt";
}

int64_t toEpochMs(std::filesystem::file_time_type time) {
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
    return std::chrono::duration_cast<std::chrono::milliseconds>(system.time_since_epoch()).count();
}

// A log starts with a line like
//   11/1/2026 19:45:02.123-4  COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,1,...
// which says how the game was set when it wrote the log
SetupProbe::Logging readAdvancedLogging(const std::filesystem::path& log) {
    std::ifstream file(log, std::ios::binary);
    if (!file) return SetupProbe::Logging::Unknown;
    std::string line;
    std::getline(file, line);
    constexpr std::string_view kField = "ADVANCED_LOG_ENABLED,";
    const size_t at = line.find(kField);
    if (at == std::string::npos || at + kField.size() >= line.size()) return SetupProbe::Logging::Unknown;
    return line[at + kField.size()] == '1' ? SetupProbe::Logging::On : SetupProbe::Logging::Off;
}

}  // namespace

SetupProbe probeSetup(const std::filesystem::path& logsFolder) {
    SetupProbe probe;
    probe.folder = logsFolder;
    if (logsFolder.empty()) return probe;

    std::error_code error;
    probe.folderFound = std::filesystem::is_directory(logsFolder, error);
    if (!probe.folderFound) return probe;

    std::filesystem::file_time_type newest{};
    for (const auto& entry : std::filesystem::directory_iterator(logsFolder, error)) {
        if (!entry.is_regular_file(error) || !isCombatLog(entry.path())) continue;
        const auto modified = entry.last_write_time(error);
        if (error) continue;
        if (probe.newestLog.empty() || modified > newest) {
            newest = modified;
            probe.newestLog = entry.path();
            probe.newestSize = entry.file_size(error);
        }
    }
    if (!probe.newestLog.empty()) {
        probe.newestModifiedMs = toEpochMs(newest);
        probe.advancedLogging = readAdvancedLogging(probe.newestLog);
    }
    return probe;
}

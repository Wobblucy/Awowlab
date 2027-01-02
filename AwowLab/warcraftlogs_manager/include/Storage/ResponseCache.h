#pragma once

#include "../Models/Report.h"
#include "../Models/Event.h"

#include <string>
#include <vector>
#include <filesystem>
#include <optional>

namespace warcraftlogs {

// On-disk cache of WarcraftLogs API responses, one JSON file per report
// metadata and per page of fight events.
class ResponseCache {
public:
    // %LOCALAPPDATA%\AwowLab\warcraftlogs_cache on Windows.
    ResponseCache();

    explicit ResponseCache(std::filesystem::path cacheDir);

    ~ResponseCache() = default;

    ResponseCache(const ResponseCache&) = delete;
    ResponseCache& operator=(const ResponseCache&) = delete;

    ResponseCache(ResponseCache&&) noexcept = default;
    ResponseCache& operator=(ResponseCache&&) noexcept = default;

    void setCacheDirectory(std::filesystem::path cacheDir);

    [[nodiscard]] const std::filesystem::path& getCacheDirectory() const noexcept;

    [[nodiscard]] bool hasCachedReport(const std::string& reportCode) const;

    // Fight events are kept per fight, and separately per player for fetches
    // of one player's events only (onlyActorId >= 0), so those never stand
    // in for the whole fight
    [[nodiscard]] bool hasCachedFightEvents(const std::string& reportCode, int32_t fightId,
                                            int32_t onlyActorId = -1) const;

    // nullopt if missing or unreadable.
    [[nodiscard]] std::optional<Report> loadReport(const std::string& reportCode) const;

    bool saveRawMetadata(const std::string& reportCode, const std::string& metadataJson);

    // nullopt if not cached.
    [[nodiscard]] std::optional<std::string> loadRawMetadata(const std::string& reportCode) const;

    // One page; pages are numbered from 1.
    bool saveFightEventsPage(
        const std::string& reportCode,
        int32_t fightId,
        int32_t pageNumber,
        const std::string& eventsJson,
        int32_t onlyActorId = -1
    );

    // A whole fight. Page 1 is what makes a fight count as cached, so it is
    // written last: closed or cut off midway, the fight is downloaded again
    // rather than shown in part.
    bool saveFightEvents(
        const std::string& reportCode,
        int32_t fightId,
        const std::vector<std::string>& pages,
        int32_t onlyActorId = -1
    );

    [[nodiscard]] std::vector<std::string> loadFightEventsPages(
        const std::string& reportCode,
        int32_t fightId,
        int32_t onlyActorId = -1
    ) const;

    // Just one page, numbered from 1; nullopt if it isn't cached. The first
    // holds what a fight starts with, such as each player's combatant info.
    [[nodiscard]] std::optional<std::string> loadFightEventsPage(
        const std::string& reportCode,
        int32_t fightId,
        int32_t pageNumber
    ) const;

    bool clearReportCache(const std::string& reportCode);

    bool clearAllCache();

    // In bytes.
    [[nodiscard]] std::uintmax_t getCacheSize() const;

    [[nodiscard]] std::vector<std::string> getCachedReportCodes() const;

    // When the report was cached (its metadata file's last write), as Unix
    // epoch milliseconds; 0 when it isn't cached
    [[nodiscard]] int64_t reportCachedAtMs(const std::string& reportCode) const;

    // A report fetched only to sample a ranked pull, someone else's. The home
    // page leaves it out until the user opens it.
    bool markSampled(const std::string& reportCode) const;
    [[nodiscard]] bool isSampled(const std::string& reportCode) const;

private:
    [[nodiscard]] std::filesystem::path getReportDir(const std::string& reportCode) const;

    [[nodiscard]] std::filesystem::path getFightDir(
        const std::string& reportCode,
        int32_t fightId,
        int32_t onlyActorId = -1
    ) const;

    [[nodiscard]] std::filesystem::path getReportMetaPath(const std::string& reportCode) const;

    [[nodiscard]] std::filesystem::path getFightPagePath(
        const std::string& reportCode,
        int32_t fightId,
        int32_t pageNumber,
        int32_t onlyActorId = -1
    ) const;

    bool ensureDirectoryExists(const std::filesystem::path& path) const;

    bool writeFile(const std::filesystem::path& path, const std::string& content) const;

    [[nodiscard]] std::optional<std::string> readFile(const std::filesystem::path& path) const;

    std::filesystem::path m_cacheDir;
};

} // namespace warcraftlogs

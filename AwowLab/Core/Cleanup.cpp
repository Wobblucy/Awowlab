#include "Core/Cleanup.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <set>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shellapi.h>
#endif

namespace cleanup {

namespace {

namespace fs = std::filesystem;

constexpr int64_t kHourMs = 60LL * 60 * 1000;
constexpr int64_t kDayMs = 24 * kHourMs;

int64_t toEpochMs(fs::file_time_type time) {
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
    return std::chrono::duration_cast<std::chrono::milliseconds>(system.time_since_epoch()).count();
}

// A whole folder's size and its newest file's time
void measureFolder(const fs::path& folder, uint64_t& bytes, int64_t& newestMs) {
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(folder, error); !error && it != fs::recursive_directory_iterator();
         it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        bytes += it->file_size(error);
        const auto modified = it->last_write_time(error);
        if (!error) newestMs = std::max(newestMs, toEpochMs(modified));
    }
}

bool isCombatLog(const fs::path& path) {
    return path.filename().string().rfind("WoWCombatLog", 0) == 0 && path.extension() == ".txt";
}

// One kind from several: raid with Mythic+ is Mixed, either alone wins
// over Other
Kind combine(bool raid, bool keys) {
    if (raid && keys) return Kind::Mixed;
    if (raid) return Kind::Raid;
    if (keys) return Kind::MythicPlus;
    return Kind::Other;
}

// The fights of a report whose events are in the cache: its folder holds
// one "fight<N>" folder each (a single player's events go in
// "fight<N>-player<id>", which counts too)
std::set<int32_t> downloadedFights(const fs::path& reportFolder) {
    std::set<int32_t> fights;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(reportFolder, error)) {
        if (!entry.is_directory(error)) continue;
        const std::string name = entry.path().filename().string();
        int fight = 0;
        if (std::sscanf(name.c_str(), "fight%d", &fight) == 1) fights.insert(fight);
    }
    return fights;
}

#ifdef _WIN32
// Whether something has the file open, which a log WoW is writing does
bool inUse(const fs::path& path) {
    const HANDLE handle = CreateFileW(path.wstring().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(handle);
    return false;
}

// Only fixed drives are sure to have a Recycle Bin; anywhere else "delete
// with undo" deletes for good
bool hasRecycleBin(const fs::path& path) {
    const std::wstring root = path.root_path().wstring();
    return GetDriveTypeW(root.c_str()) == DRIVE_FIXED;
}

bool toRecycleBin(const fs::path& path) {
    std::wstring from = path.wstring();
    from.push_back(L'\0');   // the list is double-null terminated
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}
#endif

}  // namespace

Scan scan(const std::vector<IndexedSource>& sources, const fs::path& cacheDir, const fs::path& logsFolder,
          int64_t nowMs) {
    Scan result;
    std::error_code error;

    // Reports: every folder in the cache, its kind from its downloaded fights
    for (const auto& entry : fs::directory_iterator(cacheDir, error)) {
        if (entry.is_regular_file(error)) {
            result.cacheBytes += entry.file_size(error);
            continue;
        }
        if (!entry.is_directory(error)) continue;
        Entry report;
        report.source = Source::Report;
        report.id = entry.path().filename().string();
        measureFolder(entry.path(), report.bytes, report.modifiedMs);
        result.cacheBytes += report.bytes;

        const std::set<int32_t> fights = downloadedFights(entry.path());
        bool raid = false;
        bool keys = false;
        for (const IndexedSource& source : sources) {
            if (source.kind != IndexedSource::Kind::Report || source.id != report.id) continue;
            for (const IndexedPull& pull : source.pulls) {
                if (!fights.count(pull.fightId)) continue;
                const FightKind kind = fightKindOf(pull, false);
                raid |= kind == FightKind::Raid;
                keys |= kind == FightKind::MythicPlus;
            }
        }
        report.kind = combine(raid, keys);
        result.entries.push_back(std::move(report));
    }

    // Logs: the indexed ones still on disk, and any other in the Logs folder
    std::set<std::string> seen;
    const auto addLog = [&](const fs::path& path, const IndexedSource* source) {
        std::error_code fileError;
        const auto modified = fs::last_write_time(path, fileError);
        if (fileError) return;
        Entry log;
        log.source = Source::Log;
        log.id = path.string();
        log.modifiedMs = toEpochMs(modified);
        log.bytes = fs::file_size(path, fileError);
        result.logBytes += log.bytes;
        // Still being written, perhaps: never offered
        if (nowMs - log.modifiedMs < kHourMs) return;
        bool raid = false;
        bool keys = false;
        if (source) {
            for (const IndexedPull& pull : source->pulls) {
                const FightKind kind = fightKindOf(pull, true);
                raid |= kind == FightKind::Raid;
                keys |= kind == FightKind::MythicPlus;
            }
        }
        log.kind = combine(raid, keys);
        result.entries.push_back(std::move(log));
    };
    for (const IndexedSource& source : sources) {
        if (source.kind != IndexedSource::Kind::Log) continue;
        std::error_code fileError;
        if (!fs::exists(source.id, fileError)) {
            ++result.deadLogs;
            continue;
        }
        seen.insert(fs::path(source.id).lexically_normal().string());
        addLog(source.id, &source);
    }
    if (!logsFolder.empty()) {
        for (const auto& entry : fs::directory_iterator(logsFolder, error)) {
            if (!entry.is_regular_file(error) || !isCombatLog(entry.path())) continue;
            if (seen.count(entry.path().lexically_normal().string())) continue;
            addLog(entry.path(), nullptr);
        }
    }
    return result;
}

bool takes(const Entry& entry, const Choice& choice, int64_t nowMs) {
    if (entry.source == Source::Report ? !choice.reports : !choice.logs) return false;
    if (choice.kind >= 0 && static_cast<int>(entry.kind) != choice.kind) return false;
    return nowMs - entry.modifiedMs >= static_cast<int64_t>(choice.days) * kDayMs;
}

Result purge(const std::vector<Entry>& entries, const fs::path& cacheDir, int64_t nowMs) {
    Result result;
    for (const Entry& entry : entries) {
        if (entry.source == Source::Report) {
            // Only ever a folder directly inside the cache
            const fs::path folder = cacheDir / fs::path(entry.id).filename();
            std::error_code error;
            fs::remove_all(folder, error);
            if (error) continue;
            ++result.reports;
            result.reportBytes += entry.bytes;
            result.removed.push_back(entry.id);
            continue;
        }
#ifdef _WIN32
        const fs::path path = entry.id;
        std::error_code error;
        const auto modified = fs::last_write_time(path, error);
        const bool recent = !error && nowMs - toEpochMs(modified) < kHourMs;
        if (error || recent || inUse(path) || !hasRecycleBin(path) || !toRecycleBin(path)) {
            ++result.logsKept;
            continue;
        }
        ++result.logs;
        result.logBytes += entry.bytes;
        result.removed.push_back(entry.id);
#else
        // No Recycle Bin to send it to: kept
        ++result.logsKept;
#endif
    }
    return result;
}

std::string formatBytes(uint64_t bytes) {
    char text[32];
    const double kb = 1024.0;
    if (bytes >= kb * kb * kb) {
        std::snprintf(text, sizeof(text), "%.1f GB", bytes / (kb * kb * kb));
    } else if (bytes >= kb * kb) {
        std::snprintf(text, sizeof(text), "%.0f MB", bytes / (kb * kb));
    } else {
        std::snprintf(text, sizeof(text), "%.0f KB", bytes / kb);
    }
    return text;
}

}  // namespace cleanup

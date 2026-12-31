#include "Core/LastRaid.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace awow {

namespace {

constexpr size_t kLogs = 5;                          // the newest ones, for the last may be of dungeons only
constexpr uint64_t kPart = 16ull << 20;              // read at once
constexpr uint64_t kFarBack = 1ull << 30;            // bytes from the end: many pulls
constexpr uint64_t kLongestLine = 4096;              // of a line about a pull that begins
constexpr size_t kFewest = 5;                        // people, for a raid
constexpr std::string_view kBegins = "ENCOUNTER_START,";

// ENCOUNTER_START,3540,"Azhemoth",16,20,2705
bool isRaid(std::string_view line) {
    // The boss's name may have a comma in it, but no quotes
    const size_t quote = line.rfind('"');
    if (quote == std::string_view::npos || quote + 2 >= line.size()) return false;
    const std::string_view difficulty = line.substr(quote + 2, line.find(',', quote + 2) - quote - 2);
    return difficulty == "14" || difficulty == "15" || difficulty == "16";
}

uint32_t encounterOf(std::string_view line) {
    uint32_t encounter = 0;
    line.remove_prefix(kBegins.size());
    std::from_chars(line.data(), line.data() + line.size(), encounter);
    return encounter;
}

// The raid pulls of a log from the last one on, until `take(encounter, where, size)` has what it wants
template <typename Take>
bool fromTheEnd(const std::filesystem::path& log, Take&& take) {
    std::error_code error;
    const uint64_t size = std::filesystem::file_size(log, error);
    std::ifstream file(log, std::ios::binary);
    if (error || !file) return false;
    std::string part;
    for (uint64_t end = size; end > 0 && size - end < kFarBack;) {
        const uint64_t from = end > kPart ? end - kPart : 0;
        // A line that this part ends in is whole in it
        part.resize(static_cast<size_t>((std::min)(end + kLongestLine, size) - from));
        file.clear();
        file.seekg(static_cast<std::streamoff>(from));
        file.read(part.data(), static_cast<std::streamsize>(part.size()));
        part.resize(static_cast<size_t>(file.gcount()));
        for (size_t at = part.rfind(kBegins); at != std::string::npos; at = at ? part.rfind(kBegins, at - 1) : std::string::npos) {
            const std::string_view line = std::string_view(part).substr(at, part.find_first_of("\r\n", at) - at);
            if (!isRaid(line)) continue;
            const size_t begins = part.rfind('\n', at);
            if (take(encounterOf(line), static_cast<size_t>(from + (begins == std::string::npos ? 0 : begins + 1)), static_cast<size_t>(size))) return true;
        }
        end = from;
    }
    return false;
}

// The newest first
std::vector<std::filesystem::path> logsIn(const std::filesystem::path& folder) {
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const std::wstring name = it->path().filename().wstring();
        std::error_code none;
        if (name.starts_with(L"WoWCombatLog") && it->path().extension() == ".txt" && it->is_regular_file(none)) files.emplace_back(it->last_write_time(none), it->path());
    }
    std::ranges::sort(files, std::greater{});
    std::vector<std::filesystem::path> logs;
    for (size_t i = 0; i < (std::min)(files.size(), kLogs); ++i) logs.push_back(std::move(files[i].second));
    return logs;
}

}  // namespace

std::vector<benchmark::RosterEntry> lastRaidIn(const std::filesystem::path& logs) {
    std::vector<benchmark::RosterEntry> people;
    for (const std::filesystem::path& log : logsIn(logs)) {
        const bool found = fromTheEnd(log, [&](uint32_t, size_t from, size_t size) {
            people = benchmark::readRoster(log, from, size);
            return people.size() >= kFewest;
        });
        if (found) return people;
    }
    return {};
}

std::filesystem::path lastLogWith(const std::filesystem::path& logs, uint32_t encounter) {
    for (const std::filesystem::path& log : logsIn(logs)) {
        if (fromTheEnd(log, [&](uint32_t one, size_t, size_t) { return encounter == 0 || one == encounter; })) return log;
    }
    return {};
}

}  // namespace awow

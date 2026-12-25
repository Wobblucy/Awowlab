#include "Core/Progress/ProgressLogs.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <system_error>

namespace progress {

namespace {

constexpr size_t kChunk = 8 * 1024 * 1024;
constexpr size_t kLongestLine = 64 * 1024;       // more than any line the game writes
constexpr std::string_view kStart = "ENCOUNTER_START,";
constexpr std::string_view kEnd = "ENCOUNTER_END,";
constexpr std::string_view kEither = "  ENCOUNTER_";  // what both lines have after their time
constexpr int kListVersion = 1;

std::string utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

std::filesystem::path fromUtf8(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

int64_t modifiedMs(const std::filesystem::path& path) {
    std::error_code error;
    const auto time = std::filesystem::last_write_time(path, error);
    return error ? 0 : std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

// The next field up to a comma, without the quotes a name has around it
bool take(std::string_view& rest, std::string_view& field) {
    if (rest.empty()) return false;
    if (rest.front() == '"') {
        const size_t close = rest.find('"', 1);
        if (close == std::string_view::npos) return false;
        field = rest.substr(1, close - 1);
        rest.remove_prefix(close + 1);
        if (!rest.empty() && rest.front() == ',') rest.remove_prefix(1);
        return true;
    }
    const size_t comma = rest.find(',');
    field = rest.substr(0, comma);
    rest.remove_prefix(comma == std::string_view::npos ? rest.size() : comma + 1);
    return true;
}

template <typename T>
bool take(std::string_view& rest, T& value) {
    std::string_view field;
    if (!take(rest, field)) return false;
    return std::from_chars(field.data(), field.data() + field.size(), value).ec == std::errc{};
}

// The part of a line after its time, when it is this event
bool eventOf(std::string_view line, std::string_view event, std::string_view& rest) {
    const size_t gap = line.find("  ");
    if (gap == std::string_view::npos || !line.substr(gap + 2).starts_with(event)) return false;
    rest = line.substr(gap + 2 + event.size());
    while (!rest.empty() && (rest.back() == '\r' || rest.back() == '\n')) rest.remove_suffix(1);
    return true;
}

bool sameLog(const LogFile& known, const std::filesystem::path& path, uint64_t size, int64_t firstLine) {
    return known.path == utf8(path) && known.size <= size && known.searchedTo <= size && known.firstLineMs == firstLine;
}

std::filesystem::path cachedAt(const std::filesystem::path& cache, const LoggedPull& pull) {
    return cache / (std::to_string(pull.encounterId) + "_" + std::to_string(pull.difficulty) + "_" +
                    std::to_string(pull.startedAtMs) + ".pull");
}

}  // namespace

bool isRaid(uint32_t difficulty) { return difficulty >= 14 && difficulty <= 17; }

bool readPullStart(std::string_view line, LoggedPull& pull) {
    std::string_view rest, name;
    if (!eventOf(line, kStart, rest)) return false;
    pull = {};
    if (!take(rest, pull.encounterId) || !take(rest, name) || !take(rest, pull.difficulty)) return false;
    pull.name = std::string(name);
    pull.startedAtMs = clockOf(line);
    return pull.startedAtMs != 0;
}

bool readPullEnd(std::string_view line, LoggedPull& pull) {
    std::string_view rest, name;
    uint32_t encounter = 0, difficulty = 0, size = 0;
    int kill = 0;
    if (!eventOf(line, kEnd, rest)) return false;
    if (!take(rest, encounter) || !take(rest, name) || !take(rest, difficulty) || !take(rest, size) || !take(rest, kill)) {
        return false;
    }
    if (encounter != pull.encounterId || difficulty != pull.difficulty) return false;
    pull.kill = kill == 1;
    pull.durationMs = static_cast<int32_t>((std::max)(int64_t{0}, clockOf(line) - pull.startedAtMs));
    return true;
}

std::vector<std::filesystem::path> findLogs(const std::vector<std::filesystem::path>& places) {
    std::vector<std::pair<int64_t, std::filesystem::path>> found;
    const auto add = [&](const std::filesystem::path& path) {
        std::error_code error;
        const std::filesystem::path whole = std::filesystem::weakly_canonical(path, error);
        const std::filesystem::path& p = error ? path : whole;
        if (std::ranges::find(found, p, [](const auto& f) { return f.second; }) == found.end()) {
            found.emplace_back(modifiedMs(p), p);
        }
    };
    for (const std::filesystem::path& place : places) {
        std::error_code error;
        if (std::filesystem::is_regular_file(place, error)) {
            add(place);
            continue;
        }
        if (place.empty() || !std::filesystem::is_directory(place, error)) continue;
        const auto options = std::filesystem::directory_options::skip_permission_denied;
        for (auto it = std::filesystem::recursive_directory_iterator(place, options, error);
             !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
            std::error_code ignored;
            if (!it->is_regular_file(ignored)) continue;
            // "WoWCombatLog-101426_212528.txt", and the uploader's
            // "Archive-WoWCombatLog-..." in its own folder
            const std::wstring name = it->path().filename().wstring();
            if (name.contains(L"WoWCombatLog") && name.ends_with(L".txt")) add(it->path());
        }
    }
    std::ranges::sort(found, std::ranges::greater{}, [](const auto& f) { return f.first; });
    std::vector<std::filesystem::path> out;
    out.reserve(found.size());
    for (auto& [when, path] : found) out.push_back(std::move(path));
    return out;
}

std::optional<LogFile> searchLog(const std::filesystem::path& path, const LogFile* known, const std::atomic<bool>& stop,
                                 std::atomic<uint64_t>& done) {
    std::ifstream file(path, std::ios::binary);
    std::error_code error;
    const uint64_t size = std::filesystem::file_size(path, error);
    if (!file || error) return std::nullopt;

    LogFile out;
    std::string buffer(static_cast<size_t>((std::min<uint64_t>)(size, kLongestLine)), '\0');
    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const int64_t firstLine = clockOf(std::string_view(buffer).substr(0, buffer.find('\n')));
    if (known && sameLog(*known, path, size, firstLine)) out = *known;
    out.path = utf8(path);
    out.size = size;
    out.modifiedMs = modifiedMs(path);
    out.firstLineMs = firstLine;
    done += out.searchedTo;

    const std::boyer_moore_horspool_searcher either(kEither.begin(), kEither.end());
    std::optional<LoggedPull> open;
    uint64_t openLine = 0;                       // where its line starts
    uint64_t at = out.searchedTo;                // of the buffer's first byte, always the start of a line
    buffer.clear();
    file.clear();
    file.seekg(static_cast<std::streamoff>(at));
    while (true) {
        if (stop) return std::nullopt;
        const size_t kept = buffer.size();
        buffer.resize(kept + kChunk);
        file.read(buffer.data() + kept, static_cast<std::streamsize>(kChunk));
        const size_t got = static_cast<size_t>(file.gcount());
        buffer.resize(kept + got);
        done += got;
        // Whole lines only; a cut one waits for the rest of it
        const size_t lines = buffer.rfind('\n');
        if (lines == std::string::npos) {
            if (got == 0 || buffer.size() > kChunk) break;
            continue;
        }
        const std::string_view text(buffer.data(), lines + 1);
        for (auto p = text.begin();;) {
            p = std::search(p, text.end(), either);
            if (p == text.end()) break;
            const size_t hit = static_cast<size_t>(p - text.begin());
            const size_t before = hit == 0 ? std::string_view::npos : text.rfind('\n', hit - 1);
            const size_t from = before == std::string_view::npos ? 0 : before + 1;
            const size_t next = text.find('\n', hit) + 1;
            const std::string_view line = text.substr(from, next - from);
            LoggedPull pull;
            if (readPullStart(line, pull)) {
                // One without an end was cut off by a crash or a stopped log
                open.reset();
                if (isRaid(pull.difficulty)) {
                    pull.startByte = at + next;
                    pull.startMs = static_cast<int32_t>((std::max)(int64_t{0}, pull.startedAtMs - out.firstLineMs));
                    openLine = at + from;
                    open = std::move(pull);
                }
            } else if (open && readPullEnd(line, *open)) {
                open->endByte = at + from;
                out.pulls.push_back(std::move(*open));
                open.reset();
            }
            p = text.begin() + static_cast<std::ptrdiff_t>(next);
        }
        at += lines + 1;
        buffer.erase(0, lines + 1);
        if (got < kChunk) break;
    }
    // A pull still going is looked at again next time
    out.searchedTo = open ? openLine : at;
    return out;
}

std::optional<PullFacts> loadPull(const LogFile& log, const LoggedPull& pull, const std::filesystem::path& cache) {
    const std::filesystem::path kept = cachedAt(cache, pull);
    if (std::ifstream file(kept, std::ios::binary); file) {
        const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        PullFacts facts;
        if (unpack(bytes, facts)) return facts;
    }
    std::ifstream file(fromUtf8(log.path), std::ios::binary);
    if (!file || pull.endByte <= pull.startByte) return std::nullopt;
    std::string text(static_cast<size_t>(pull.endByte - pull.startByte), '\0');
    file.seekg(static_cast<std::streamoff>(pull.startByte));
    file.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (static_cast<size_t>(file.gcount()) != text.size()) return std::nullopt;

    PullFacts facts = readPull(text);
    facts.encounterId = pull.encounterId;
    facts.difficulty = pull.difficulty;
    facts.kill = pull.kill;
    if (facts.players.empty()) return std::nullopt;
    std::error_code error;
    std::filesystem::create_directories(cache, error);
    // Written aside first, so a crash never leaves half a file under the name
    const std::filesystem::path aside = std::filesystem::path(kept).concat(".new");
    bool written = false;
    {
        std::ofstream out(aside, std::ios::binary | std::ios::trunc);
        const std::string bytes = pack(facts);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        written = out.good();
    }
    if (written) std::filesystem::rename(aside, kept, error);
    if (!written || error) std::filesystem::remove(aside, error);
    return facts;
}

bool isKept(const LoggedPull& pull, const std::filesystem::path& cache) {
    std::error_code error;
    return std::filesystem::exists(cachedAt(cache, pull), error);
}

std::vector<LogFile> loadLogList(const std::filesystem::path& file) {
    std::vector<LogFile> out;
    std::ifstream in(file, std::ios::binary);
    if (!in) return out;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    rapidjson::Document json;
    json.Parse(text.c_str(), text.size());
    if (json.HasParseError() || !json.IsObject() || !json.HasMember("version") || !json["version"].IsInt() ||
        json["version"].GetInt() != kListVersion || !json.HasMember("logs") || !json["logs"].IsArray()) {
        return out;
    }
    const auto whole = [](const rapidjson::Value& list, rapidjson::SizeType i) {
        return i < list.Size() && list[i].IsInt64() ? list[i].GetInt64() : int64_t{0};
    };
    for (const auto& l : json["logs"].GetArray()) {
        if (!l.IsObject() || !l.HasMember("path") || !l["path"].IsString() || !l.HasMember("at") || !l["at"].IsArray() ||
            !l.HasMember("pulls") || !l["pulls"].IsArray()) {
            continue;
        }
        LogFile log;
        log.path = l["path"].GetString();
        log.size = static_cast<uint64_t>(whole(l["at"], 0));
        log.modifiedMs = whole(l["at"], 1);
        log.searchedTo = static_cast<uint64_t>(whole(l["at"], 2));
        log.firstLineMs = whole(l["at"], 3);
        for (const auto& p : l["pulls"].GetArray()) {
            if (!p.IsArray() || p.Size() != 9 || !p[8].IsString()) continue;
            LoggedPull pull;
            pull.startByte = static_cast<uint64_t>(whole(p, 0));
            pull.endByte = static_cast<uint64_t>(whole(p, 1));
            pull.startMs = static_cast<int32_t>(whole(p, 2));
            pull.startedAtMs = whole(p, 3);
            pull.durationMs = static_cast<int32_t>(whole(p, 4));
            pull.encounterId = static_cast<uint32_t>(whole(p, 5));
            pull.difficulty = static_cast<uint32_t>(whole(p, 6));
            pull.kill = whole(p, 7) != 0;
            pull.name = p[8].GetString();
            log.pulls.push_back(std::move(pull));
        }
        out.push_back(std::move(log));
    }
    return out;
}

bool saveLogList(const std::filesystem::path& file, const std::vector<LogFile>& logs) {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> json(buffer);
    json.StartObject();
    json.Key("version");
    json.Int(kListVersion);
    json.Key("logs");
    json.StartArray();
    for (const LogFile& log : logs) {
        json.StartObject();
        json.Key("path");
        json.String(log.path.c_str(), static_cast<rapidjson::SizeType>(log.path.size()));
        json.Key("at");
        json.StartArray();
        json.Int64(static_cast<int64_t>(log.size));
        json.Int64(log.modifiedMs);
        json.Int64(static_cast<int64_t>(log.searchedTo));
        json.Int64(log.firstLineMs);
        json.EndArray();
        json.Key("pulls");
        json.StartArray();
        for (const LoggedPull& p : log.pulls) {
            json.StartArray();
            json.Int64(static_cast<int64_t>(p.startByte));
            json.Int64(static_cast<int64_t>(p.endByte));
            json.Int(p.startMs);
            json.Int64(p.startedAtMs);
            json.Int(p.durationMs);
            json.Uint(p.encounterId);
            json.Uint(p.difficulty);
            json.Int(p.kill ? 1 : 0);
            json.String(p.name.c_str(), static_cast<rapidjson::SizeType>(p.name.size()));
            json.EndArray();
        }
        json.EndArray();
        json.EndObject();
    }
    json.EndArray();
    json.EndObject();
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    const std::filesystem::path aside = std::filesystem::path(file).concat(".new");
    {
        std::ofstream out(aside, std::ios::binary | std::ios::trunc);
        out.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
        if (!out.good()) return false;
    }
    std::filesystem::rename(aside, file, error);
    return !error;
}

}  // namespace progress

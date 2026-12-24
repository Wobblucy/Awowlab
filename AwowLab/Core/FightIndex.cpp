#include "Core/FightIndex.h"
#include "Core/Benchmark/BenchmarkStore.h"
#include "Core/Utils/OldCodePage.h"
#include "Parser/Include/Encounter/EncounterSegment.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <type_traits>

namespace {

constexpr int kFormatVersion = 1;
// Logs indexed before 2 gave every pull a start of 0, so pulls couldn't be told apart
constexpr uint32_t kLogVersion = 2;

int64_t fileTimeMs(const std::filesystem::path& path) {
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    if (error) return 0;
    const auto asSystem = std::chrono::clock_cast<std::chrono::system_clock>(written);
    return std::chrono::duration_cast<std::chrono::milliseconds>(asSystem.time_since_epoch()).count();
}

// Readers that leave the value alone when the member is missing or the
// wrong type, so a file from an older version still loads
template <typename T>
void read(const rapidjson::Value& object, const char* name, T& out) {
    const auto member = object.FindMember(name);
    if (member == object.MemberEnd()) return;
    const auto& v = member->value;
    if constexpr (std::is_same_v<T, bool>) {
        if (v.IsBool()) out = v.GetBool();
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (v.IsString()) out = v.GetString();
    } else if constexpr (std::is_same_v<T, int64_t>) {
        if (v.IsInt64()) out = v.GetInt64();
    } else if constexpr (std::is_same_v<T, uint64_t>) {
        if (v.IsUint64()) out = v.GetUint64();
    } else if constexpr (std::is_same_v<T, int32_t>) {
        if (v.IsInt()) out = v.GetInt();
    } else if constexpr (std::is_same_v<T, uint32_t>) {
        if (v.IsUint()) out = v.GetUint();
    } else if constexpr (std::is_same_v<T, uint16_t>) {
        if (v.IsUint()) out = static_cast<uint16_t>(v.GetUint());
    }
}

// Players found by parsing a pull win over a report's summary of it
void keepKnownPlayers(IndexedPull& fresh, const IndexedPull& old) {
    if (old.playersExact || (fresh.players.empty() && !old.players.empty())) {
        fresh.players = old.players;
        fresh.playersExact = old.playersExact;
    }
}

}  // namespace

FightIndex::FightIndex(std::string filePath)
    : filePath_(std::move(filePath)) {}

IndexedSource* FightIndex::find(const std::string& id) {
    for (IndexedSource& source : sources_) {
        if (source.id == id) return &source;
    }
    return nullptr;
}

FightKind fightKindOf(const IndexedPull& pull, bool fromLog) {
    if (pull.keystone > 0 || pull.dungeonRun) return FightKind::MythicPlus;
    if (fromLog) {
        switch (pull.difficulty) {
            case 8:
                return FightKind::MythicPlus;
            case 3: case 4: case 5: case 6: case 7: case 9:
            case 14: case 15: case 16: case 17: case 33:
                return FightKind::Raid;
            default:
                return FightKind::Other;
        }
    }
    // WarcraftLogs: 10 is a keystone, and 1 and 3-5 are raid or dungeon
    switch (pull.difficulty) {
        case 10:
            return FightKind::MythicPlus;
        case 1: case 3: case 4: case 5:
            // The same numbers are a dungeon's; a group of five or fewer
            // is one
            if (!pull.players.empty() && pull.players.size() <= 5) return FightKind::Other;
            return FightKind::Raid;
        default:
            return FightKind::Other;
    }
}

std::unordered_map<uint32_t, std::string> FightIndex::encounterNames() const {
    std::unordered_map<uint32_t, std::string> names;
    for (const IndexedSource& source : sources_) {
        for (const IndexedPull& pull : source.pulls) {
            if (pull.encounterId > 0 && !pull.name.empty()) names.try_emplace(pull.encounterId, pull.name);
        }
    }
    return names;
}

const IndexedSource* FightIndex::source(const std::string& id) const {
    for (const IndexedSource& s : sources_) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

bool FightIndex::contains(const std::string& id) const {
    return std::any_of(sources_.begin(), sources_.end(),
                       [&](const IndexedSource& source) { return source.id == id; });
}

void FightIndex::load() {
    sources_.clear();
    const std::string text = benchmark::store::readFile(filePath_);
    if (text.empty()) return;

    rapidjson::Document doc;
    if (doc.Parse(text.c_str()).HasParseError() || !doc.IsObject() || !doc.HasMember("sources") ||
        !doc["sources"].IsArray()) {
        return;
    }
    for (const auto& entry : doc["sources"].GetArray()) {
        if (!entry.IsObject()) continue;
        IndexedSource source;
        std::string kind;
        read(entry, "kind", kind);
        source.kind = kind == "report" ? IndexedSource::Kind::Report : IndexedSource::Kind::Log;
        read(entry, "id", source.id);
        source.id = awow::oldcodepage::toUtf8(std::move(source.id));
        if (source.id.empty()) continue;
        read(entry, "fingerprint", source.fingerprint);
        read(entry, "fingerprintBytes", source.fingerprintBytes);
        read(entry, "openedAtMs", source.openedAtMs);
        read(entry, "version", source.version);
        read(entry, "startedAtMs", source.startedAtMs);
        read(entry, "size", source.size);
        read(entry, "mtimeMs", source.mtimeMs);
        if (entry.HasMember("pulls") && entry["pulls"].IsArray()) {
            for (const auto& p : entry["pulls"].GetArray()) {
                if (!p.IsObject()) continue;
                IndexedPull pull;
                read(p, "fightId", pull.fightId);
                read(p, "startMs", pull.startMs);
                read(p, "startByte", pull.startByte);
                read(p, "endByte", pull.endByte);
                read(p, "startedAtMs", pull.startedAtMs);
                read(p, "durationMs", pull.durationMs);
                read(p, "encounterId", pull.encounterId);
                read(p, "name", pull.name);
                read(p, "difficulty", pull.difficulty);
                read(p, "keystone", pull.keystone);
                read(p, "challengeMode", pull.challengeMode);
                read(p, "groupSize", pull.groupSize);
                read(p, "dungeonRun", pull.dungeonRun);
                read(p, "kill", pull.kill);
                read(p, "playersExact", pull.playersExact);
                read(p, "lead", pull.lead);
                if (p.HasMember("players") && p["players"].IsArray()) {
                    for (const auto& pl : p["players"].GetArray()) {
                        if (!pl.IsObject()) continue;
                        IndexedPlayer player;
                        read(pl, "spec", player.specId);
                        read(pl, "class", player.className);
                        pull.players.push_back(std::move(player));
                    }
                }
                source.pulls.push_back(std::move(pull));
            }
        }
        sources_.push_back(std::move(source));
    }
}

bool FightIndex::save() const {
    rapidjson::Document doc;
    doc.SetObject();
    auto& alloc = doc.GetAllocator();
    doc.AddMember("version", kFormatVersion, alloc);
    rapidjson::Value sources(rapidjson::kArrayType);
    for (const IndexedSource& source : sources_) {
        rapidjson::Value entry(rapidjson::kObjectType);
        entry.AddMember("kind", rapidjson::StringRef(source.kind == IndexedSource::Kind::Report ? "report" : "log"),
                        alloc);
        entry.AddMember("id", rapidjson::Value(source.id.c_str(), alloc), alloc);
        entry.AddMember("openedAtMs", source.openedAtMs, alloc);
        if (source.version > 0) entry.AddMember("version", source.version, alloc);
        entry.AddMember("startedAtMs", source.startedAtMs, alloc);
        if (source.kind == IndexedSource::Kind::Log) {
            entry.AddMember("fingerprint", rapidjson::Value(source.fingerprint.c_str(), alloc), alloc);
            entry.AddMember("fingerprintBytes", source.fingerprintBytes, alloc);
            entry.AddMember("size", source.size, alloc);
            entry.AddMember("mtimeMs", source.mtimeMs, alloc);
        }
        rapidjson::Value pulls(rapidjson::kArrayType);
        for (const IndexedPull& pull : source.pulls) {
            rapidjson::Value p(rapidjson::kObjectType);
            if (pull.fightId >= 0) p.AddMember("fightId", pull.fightId, alloc);
            p.AddMember("startMs", pull.startMs, alloc);
            if (pull.endByte > 0) {
                p.AddMember("startByte", pull.startByte, alloc);
                p.AddMember("endByte", pull.endByte, alloc);
            }
            p.AddMember("startedAtMs", pull.startedAtMs, alloc);
            p.AddMember("durationMs", pull.durationMs, alloc);
            p.AddMember("encounterId", pull.encounterId, alloc);
            p.AddMember("name", rapidjson::Value(pull.name.c_str(), alloc), alloc);
            p.AddMember("difficulty", pull.difficulty, alloc);
            if (pull.keystone > 0) p.AddMember("keystone", pull.keystone, alloc);
            if (pull.challengeMode > 0) p.AddMember("challengeMode", pull.challengeMode, alloc);
            if (pull.groupSize > 0) p.AddMember("groupSize", pull.groupSize, alloc);
            if (pull.dungeonRun) p.AddMember("dungeonRun", true, alloc);
            p.AddMember("kill", pull.kill, alloc);
            if (!pull.lead.empty()) p.AddMember("lead", rapidjson::Value(pull.lead.c_str(), alloc), alloc);
            // Saved even with no players: it records that the pull was looked at
            if (pull.playersExact) p.AddMember("playersExact", true, alloc);
            if (!pull.players.empty()) {
                rapidjson::Value players(rapidjson::kArrayType);
                for (const IndexedPlayer& player : pull.players) {
                    rapidjson::Value pl(rapidjson::kObjectType);
                    pl.AddMember("spec", player.specId, alloc);
                    pl.AddMember("class", rapidjson::Value(player.className.c_str(), alloc), alloc);
                    players.PushBack(pl, alloc);
                }
                p.AddMember("players", players, alloc);
            }
            pulls.PushBack(p, alloc);
        }
        entry.AddMember("pulls", pulls, alloc);
        sources.PushBack(entry, alloc);
    }
    doc.AddMember("sources", sources, alloc);

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    doc.Accept(writer);
    return benchmark::store::writeFile(filePath_, buffer.GetString());
}

std::string FightIndex::fingerprintOf(const std::string& path, uint32_t bytes, uint32_t* hashed) {
    if (hashed) *hashed = 0;
    std::ifstream file(std::filesystem::path(path), std::ios::binary);
    if (!file || bytes == 0) return {};
    std::string head(bytes, '\0');
    file.read(head.data(), static_cast<std::streamsize>(bytes));
    head.resize(static_cast<size_t>(file.gcount()));
    if (head.empty()) return {};
    if (hashed) *hashed = static_cast<uint32_t>(head.size());

    // FNV-1a, 64-bit: plenty to tell logs apart, and no dependency
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : head) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

bool FightIndex::sameLog(const IndexedSource& log, const std::string& path) {
    if (log.fingerprint.empty()) return false;
    // The same stretch of the file as was hashed, however much it has grown
    const uint32_t bytes = log.fingerprintBytes > 0 ? log.fingerprintBytes : kFingerprintBytes;
    uint32_t hashed = 0;
    return fingerprintOf(path, bytes, &hashed) == log.fingerprint && hashed == bytes;
}

const IndexedSource* FightIndex::findLog(const std::string& fingerprint) const {
    if (fingerprint.empty()) return nullptr;
    for (const IndexedSource& source : sources_) {
        if (source.kind == IndexedSource::Kind::Log && source.fingerprint == fingerprint) return &source;
    }
    return nullptr;
}

const IndexedSource* FightIndex::findCurrentLog(const std::string& path) const {
    const IndexedSource* log = nullptr;
    for (const IndexedSource& source : sources_) {
        if (source.kind == IndexedSource::Kind::Log && source.id == path) log = &source;
    }
    if (!log || log->fingerprint.empty()) return nullptr;
    std::error_code error;
    const uint64_t size = std::filesystem::file_size(path, error);
    if (error || size < log->size) return nullptr;
    if (!sameLog(*log, path)) return nullptr;
    if (log->version < kLogVersion) return nullptr;
    // Indexed before byte ranges were kept
    for (const IndexedPull& pull : log->pulls) {
        if (pull.endByte <= pull.startByte) return nullptr;
    }
    return log;
}

std::vector<EncounterSegment> FightIndex::segmentsOf(const IndexedSource& log) {
    std::vector<EncounterSegment> segments;
    segments.reserve(log.pulls.size());
    for (const IndexedPull& pull : log.pulls) {
        EncounterSegment segment;
        segment.startByteOffset = static_cast<size_t>(pull.startByte);
        segment.endByteOffset = static_cast<size_t>(pull.endByte);
        segment.encounterId = pull.encounterId;
        segment.encounterName = pull.name;
        segment.difficultyId = pull.difficulty;
        segment.groupSize = pull.groupSize;
        segment.startTimestamp_ms = pull.startMs;
        segment.endTimestamp_ms = pull.startMs + pull.durationMs;
        segment.isSuccess = pull.kill;
        segment.keystoneLevel = pull.keystone;
        segment.challengeModeId = pull.challengeMode;
        segment.segmentType = pull.dungeonRun ? SegmentType::MythicPlusDungeon : SegmentType::BossEncounter;
        segments.push_back(std::move(segment));
    }
    return segments;
}

void FightIndex::markOpened(const std::string& id, int64_t nowMs) {
    if (IndexedSource* source = find(id)) source->openedAtMs = nowMs;
}

namespace {

IndexedPull pullFromSegment(const EncounterSegment& segment, int64_t logStartMs) {
    IndexedPull pull;
    pull.startMs = segment.startTimestamp_ms;
    pull.startByte = segment.startByteOffset;
    pull.endByte = segment.endByteOffset;
    pull.startedAtMs = logStartMs + segment.startTimestamp_ms;
    pull.durationMs = std::max(0, segment.endTimestamp_ms - segment.startTimestamp_ms);
    pull.encounterId = segment.encounterId;
    pull.name = segment.encounterName;
    pull.difficulty = segment.difficultyId;
    pull.keystone = segment.keystoneLevel;
    pull.challengeMode = segment.challengeModeId;
    pull.groupSize = segment.groupSize;
    pull.dungeonRun = segment.isMythicPlus();
    pull.kill = segment.isSuccess;
    return pull;
}

}  // namespace

IndexedSource FightIndex::logView(const std::string& path, const std::vector<EncounterSegment>& segments) const {
    IndexedSource view;
    view.kind = IndexedSource::Kind::Log;
    view.id = path;
    const IndexedSource* known = nullptr;
    for (const IndexedSource& source : sources_) {
        if (source.kind == IndexedSource::Kind::Log && source.id == path) known = &source;
    }
    view.startedAtMs = known ? known->startedAtMs : logStartFromName(path, fileTimeMs(path));
    view.openedAtMs = known ? known->openedAtMs : 0;
    for (const EncounterSegment& segment : segments) {
        IndexedPull pull = pullFromSegment(segment, view.startedAtMs);
        if (known) {
            for (const IndexedPull& old : known->pulls) {
                if (old.startByte == pull.startByte) keepKnownPlayers(pull, old);
            }
        }
        view.pulls.push_back(std::move(pull));
    }
    return view;
}

void FightIndex::recordLog(const std::string& path, const std::vector<EncounterSegment>& segments,
                           int64_t nowMs) {
    IndexedSource fresh;
    fresh.kind = IndexedSource::Kind::Log;
    fresh.id = path;
    fresh.fingerprint = fingerprintOf(path, kFingerprintBytes, &fresh.fingerprintBytes);
    std::error_code error;
    fresh.size = std::filesystem::file_size(path, error);
    if (error) fresh.size = 0;
    fresh.mtimeMs = fileTimeMs(path);
    fresh.openedAtMs = nowMs;
    fresh.version = kLogVersion;
    fresh.startedAtMs = logStartFromName(path, fresh.mtimeMs);
    for (const EncounterSegment& segment : segments) {
        fresh.pulls.push_back(pullFromSegment(segment, fresh.startedAtMs));
    }

    // What is already known about this log: by its fingerprint, wherever it
    // was seen before, or by this path. Those entries make way for this one,
    // so a moved log doesn't show twice.
    const auto isThisLog = [&](const IndexedSource& source) {
        return source.kind == IndexedSource::Kind::Log && (source.id == path || sameLog(source, path));
    };
    std::vector<IndexedPull> known;
    for (const IndexedSource& source : sources_) {
        if (isThisLog(source)) known.insert(known.end(), source.pulls.begin(), source.pulls.end());
    }
    sources_.erase(std::remove_if(sources_.begin(), sources_.end(), isThisLog), sources_.end());

    for (IndexedPull& pull : fresh.pulls) {
        for (const IndexedPull& old : known) {
            if (old.startByte == pull.startByte) keepKnownPlayers(pull, old);
        }
    }
    sources_.push_back(std::move(fresh));
}

void FightIndex::recordReport(const std::string& code, int64_t startedAtMs, std::vector<IndexedPull> pulls,
                              int64_t openedAtMs) {
    IndexedSource* source = find(code);
    if (!source) {
        sources_.push_back({});
        source = &sources_.back();
        source->kind = IndexedSource::Kind::Report;
        source->id = code;
    }
    for (IndexedPull& pull : pulls) {
        for (const IndexedPull& known : source->pulls) {
            if (known.fightId == pull.fightId) keepKnownPlayers(pull, known);
        }
    }
    source->startedAtMs = startedAtMs;
    source->openedAtMs = std::max(source->openedAtMs, openedAtMs);
    source->version = kReportVersion;
    source->pulls = std::move(pulls);
}

void FightIndex::recordPlayers(IndexedSource::Kind kind, const std::string& id, int32_t pull,
                               std::vector<IndexedPlayer> players) {
    IndexedSource* source = find(id);
    if (!source) return;
    for (IndexedPull& p : source->pulls) {
        const bool match = kind == IndexedSource::Kind::Report ? p.fightId == pull : p.startMs == pull;
        if (match) {
            p.players = std::move(players);
            p.playersExact = true;
            return;
        }
    }
}

void FightIndex::remove(const std::string& id) {
    sources_.erase(std::remove_if(sources_.begin(), sources_.end(),
                                  [&](const IndexedSource& source) { return source.id == id; }),
                   sources_.end());
}

int64_t FightIndex::logStartFromName(const std::string& path, int64_t fallbackMs) {
    // WoWCombatLog-110126_194502.txt: month, day, year, then the time
    const std::string name = std::filesystem::path(path).stem().string();
    const size_t dash = name.rfind('-');
    if (dash == std::string::npos || name.size() - dash - 1 != 13 || name[dash + 7] != '_') {
        return fallbackMs;
    }
    const std::string stamp = name.substr(dash + 1);
    for (size_t i = 0; i < stamp.size(); ++i) {
        if (i != 6 && (stamp[i] < '0' || stamp[i] > '9')) return fallbackMs;
    }
    auto two = [&](size_t at) { return (stamp[at] - '0') * 10 + (stamp[at + 1] - '0'); };
    std::tm tm{};
    tm.tm_mon = two(0) - 1;
    tm.tm_mday = two(2);
    tm.tm_year = 100 + two(4);
    tm.tm_hour = two(7);
    tm.tm_min = two(9);
    tm.tm_sec = two(11);
    tm.tm_isdst = -1;
    const std::time_t seconds = std::mktime(&tm);
    return seconds < 0 ? fallbackMs : static_cast<int64_t>(seconds) * 1000;
}

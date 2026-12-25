#include "Core/Progress/ProgressReader.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>

namespace progress {

namespace {

constexpr int kReaders = 4;                          // pulls read side by side, about 80 MB each
constexpr int64_t kSameStartMs = 3000;               // two logs of one pull

// A log's lines have the computer's own time
int64_t localNowMs() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    return static_cast<int64_t>(_mkgmtime64(&local)) * 1000;
}

std::string readAll(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

bool known(const LogFile& log, const std::filesystem::path& path) {
    std::error_code error;
    const uint64_t size = std::filesystem::file_size(path, error);
    return !error && log.size == size && log.searchedTo > 0;
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

std::filesystem::path fromUtf8(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

}  // namespace

void fillCard(Card& card, const std::vector<PullFacts>& pulls, const EncounterNorm* norm, const std::string& bossName,
              const std::string& notes) {
    card.report = build(pulls, norm);
    std::vector<DatedNote> plans = readHistory(notes);
    card.fromNote = !plans.empty();
    RaidNote habits = habitsOf(pulls, norm, card.report);
    habits.name = bossName;
    if (!habits.lines.empty()) card.habits = writeNote(habits);
    if (!card.fromNote) plans.push_back({kPastedAnytime, std::move(habits)});
    card.plan = judge(plans, pulls, norm, card.report, card.fromNote);
}

ProgressReader::ProgressReader(std::filesystem::path cache, const std::filesystem::path& norms)
    : cache_(std::move(cache)) {
    norms_.load(norms.string());
    logs_ = loadLogList(cache_ / "logs.json");
    countBosses();
    looker_ = std::thread([this] { lookThrough(); });
    maker_ = std::thread([this] { makeCards(); });
}

ProgressReader::~ProgressReader() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    looker_.join();
    maker_.join();
}

void ProgressReader::look(std::vector<std::filesystem::path> places) {
    {
        std::lock_guard lock(mutex_);
        places_ = std::move(places);
        lookAgain_ = true;
        looking_ = true;
        bytesDone_ = 0;
        bytesTotal_ = 0;
    }
    wake_.notify_all();
}

void ProgressReader::open(uint32_t encounterId, uint32_t difficulty) {
    {
        std::lock_guard lock(mutex_);
        wantedEncounter_ = encounterId;
        wantedDifficulty_ = difficulty;
        ++wantedVersion_;
        if (card_ && (card_->encounterId != encounterId || card_->difficulty != difficulty)) card_.reset();
        reading_ = encounterId != 0;
        read_ = 0;
        toRead_ = 0;
    }
    wake_.notify_all();
}

std::filesystem::path ProgressReader::noteFile(uint32_t encounterId, uint32_t difficulty) const {
    return cache_ / "notes" / (std::to_string(encounterId) + "_" + std::to_string(difficulty) + ".txt");
}

void ProgressReader::setNote(uint32_t encounterId, uint32_t difficulty, const std::string& text) {
    setNote(encounterId, difficulty, text, localNowMs());
}

void ProgressReader::setNote(uint32_t encounterId, uint32_t difficulty, const std::string& text, int64_t pastedAtMs) {
    {
        std::lock_guard lock(mutex_);
        const std::filesystem::path file = noteFile(encounterId, difficulty);
        std::vector<DatedNote> history = readHistory(readAll(file));
        std::vector<RaidNote> read = readNotes(text);
        if (read.empty()) {
            if (!text.empty()) return;
            if (!history.empty()) history.pop_back();
        } else if (history.empty() || history.back().note.text != read.front().text) {
            history.push_back({pastedAtMs, std::move(read.front())});
        }
        std::error_code error;
        if (history.empty()) {
            std::filesystem::remove(file, error);
        } else {
            // The old ones are nowhere else, so never half a file
            std::filesystem::path half = file;
            half += ".new";
            std::filesystem::create_directories(file.parent_path(), error);
            std::ofstream(half, std::ios::binary | std::ios::trunc) << writeHistory(history);
            std::filesystem::rename(half, file, error);
        }
        if (encounterId != wantedEncounter_ || difficulty != wantedDifficulty_) return;
        ++wantedVersion_;
    }
    wake_.notify_all();
}

ProgressReader::State ProgressReader::state() const {
    std::lock_guard lock(mutex_);
    State s;
    s.looking = looking_;
    s.looked = bytesTotal_ == 0 ? 0.0f
                                : (std::min)(1.0f, static_cast<float>(static_cast<double>(bytesDone_.load()) /
                                                                     static_cast<double>(bytesTotal_)));
    s.bosses = bosses_;
    s.reading = reading_;
    s.read = read_;
    s.toRead = toRead_;
    s.card = card_;
    return s;
}

void ProgressReader::countBosses() {
    std::map<std::pair<uint32_t, uint32_t>, std::vector<const LoggedPull*>> by;
    for (const LogFile& log : logs_) {
        for (const LoggedPull& pull : log.pulls) by[{pull.encounterId, pull.difficulty}].push_back(&pull);
    }
    auto bosses = std::make_shared<std::vector<Boss>>();
    for (auto& [key, pulls] : by) {
        std::ranges::sort(pulls, {}, &LoggedPull::startedAtMs);
        Boss boss{key.first, key.second, pulls.back()->name};
        int64_t last = INT64_MIN / 2;
        for (const LoggedPull* pull : pulls) {
            if (pull->startedAtMs - last < kSameStartMs) continue;
            last = pull->startedAtMs;
            ++boss.pulls;
            boss.kills += pull->kill ? 1 : 0;
        }
        boss.lastAtMs = last;
        bosses->push_back(std::move(boss));
    }
    std::ranges::stable_sort(*bosses, std::ranges::greater{}, &Boss::lastAtMs);
    bosses_ = std::move(bosses);
}

void ProgressReader::lookThrough() {
    while (true) {
        std::vector<std::filesystem::path> places;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop_ || lookAgain_; });
            if (stop_) return;
            lookAgain_ = false;
            places = places_;
        }
        const std::vector<std::filesystem::path> files = findLogs(places);
        std::vector<LogFile> before;
        {
            std::lock_guard lock(mutex_);
            before = logs_;
            for (const auto& file : files) {
                std::error_code error;
                const uint64_t size = std::filesystem::file_size(file, error);
                if (!error) bytesTotal_ += size;
            }
        }
        bool changed = false;
        for (const auto& file : files) {
            if (stop_) return;
            const auto old = std::ranges::find(before, utf8(file), &LogFile::path);
            if (old != before.end() && known(*old, file)) {
                bytesDone_ += old->size;
                continue;
            }
            std::optional<LogFile> log = searchLog(file, old == before.end() ? nullptr : &*old, stop_, bytesDone_);
            if (!log) continue;
            changed = true;
            std::lock_guard lock(mutex_);
            const auto place = std::ranges::find(logs_, log->path, &LogFile::path);
            if (place == logs_.end()) logs_.push_back(std::move(*log));
            else *place = std::move(*log);
            ++logsVersion_;
            countBosses();
        }
        // A log that is gone took its pulls with it, except those already read
        std::vector<LogFile> gone;
        for (LogFile& log : before) {
            std::error_code error;
            if (std::filesystem::exists(fromUtf8(log.path), error) || error) continue;
            const size_t had = log.pulls.size();
            std::erase_if(log.pulls, [&](const LoggedPull& pull) { return !isKept(pull, cache_); });
            if (log.pulls.size() != had) gone.push_back(std::move(log));
        }
        std::vector<LogFile> save;
        {
            std::lock_guard lock(mutex_);
            for (LogFile& log : gone) {
                const auto place = std::ranges::find(logs_, log.path, &LogFile::path);
                if (place == logs_.end()) continue;
                *place = std::move(log);
                changed = true;
                ++logsVersion_;
            }
            if (!gone.empty()) countBosses();
            looking_ = lookAgain_;
            if (changed) save = logs_;
        }
        wake_.notify_all();
        if (changed) saveLogList(cache_ / "logs.json", save);
    }
}

std::vector<std::pair<LogFile, LoggedPull>> ProgressReader::pullsOf(uint32_t encounterId, uint32_t difficulty) const {
    std::vector<std::pair<LogFile, LoggedPull>> out;
    for (const LogFile& log : logs_) {
        LogFile where;
        where.path = log.path;
        for (const LoggedPull& pull : log.pulls) {
            if (pull.encounterId == encounterId && pull.difficulty == difficulty) out.emplace_back(where, pull);
        }
    }
    // The same pull from two logs, or from a log the uploader moved: one that
    // is still there goes first, so its replay can be opened
    std::ranges::stable_sort(out, {}, [](const auto& p) { return p.second.startedAtMs; });
    std::vector<std::pair<LogFile, LoggedPull>> once;
    for (auto& entry : out) {
        if (once.empty() || entry.second.startedAtMs - once.back().second.startedAtMs >= kSameStartMs) {
            once.push_back(std::move(entry));
            continue;
        }
        std::error_code error;
        const auto there = [&](const LogFile& log) {
            return std::filesystem::exists(fromUtf8(log.path), error);
        };
        if (!there(once.back().first) && there(entry.first)) once.back() = std::move(entry);
    }
    return once;
}

void ProgressReader::makeCards() {
    uint64_t madeFor = 0, madeFrom = 0;
    while (true) {
        uint32_t encounter = 0, difficulty = 0;
        uint64_t version = 0;
        std::vector<std::pair<LogFile, LoggedPull>> pulls;
        std::string notes;
        {
            std::unique_lock lock(mutex_);
            // Again when the search is over and found more pulls
            wake_.wait(lock, [&] {
                return stop_ || (wantedEncounter_ != 0 &&
                                 (wantedVersion_ != madeFor || (!looking_ && logsVersion_ != madeFrom)));
            });
            if (stop_) return;
            encounter = wantedEncounter_;
            difficulty = wantedDifficulty_;
            version = wantedVersion_;
            madeFrom = logsVersion_;
            pulls = pullsOf(encounter, difficulty);
            notes = readAll(noteFile(encounter, difficulty));
            const bool same = version == madeFor && card_ && card_->places.size() == pulls.size();
            madeFor = version;
            if (same) continue;
            reading_ = true;
            read_ = 0;
            toRead_ = static_cast<int>(pulls.size());
        }

        std::vector<std::optional<PullFacts>> facts(pulls.size());
        std::atomic<size_t> next{0};
        std::atomic<bool> dropped{false};
        {
            std::vector<std::jthread> readers;
            const size_t count = (std::min)(static_cast<size_t>(kReaders), pulls.size());
            for (size_t r = 0; r < count; ++r) {
                readers.emplace_back([&] {
                    for (size_t i = next++; i < pulls.size(); i = next++) {
                        if (stop_ || dropped) return;
                        facts[i] = loadPull(pulls[i].first, pulls[i].second, cache_);
                        ++read_;
                        std::lock_guard lock(mutex_);
                        if (wantedVersion_ != version) dropped = true;   // another boss was picked
                    }
                });
            }
        }
        if (stop_) return;
        if (dropped) continue;

        auto card = std::make_shared<Card>();
        card->encounterId = encounter;
        card->difficulty = difficulty;
        std::vector<PullFacts> read;
        std::vector<Card::Place> readable;
        for (size_t i = 0; i < pulls.size(); ++i) {
            if (!facts[i]) {
                ++card->unreadable;
                continue;
            }
            read.push_back(std::move(*facts[i]));
            // The list has the pull's true start; the first line after it can be later
            read.back().startedAtMs = pulls[i].second.startedAtMs;
            readable.push_back({pulls[i].first.path, pulls[i].second.startMs});
        }
        card->places = std::move(readable);
        fillCard(*card, read, norms_.find(encounter, difficulty), pulls.empty() ? std::string() : pulls.back().second.name, notes);
        std::lock_guard lock(mutex_);
        if (wantedVersion_ != version) continue;
        card_ = std::move(card);
        reading_ = false;
    }
}

}  // namespace progress

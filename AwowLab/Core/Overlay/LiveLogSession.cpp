#include "LiveLogSession.h"
#include "Txttokenizer/Txttokenizer.h"
#include "Parser/Parser.h"
#include "Parser/Parser_Encounter.h"
#include "Parser/Parser_ChallengeMode.h"

#include <fstream>
#include <iostream>
#include <algorithm>
#include <charconv>

namespace {

// The event name of a log line, or empty if it has none.
//
// Lines look like "M/D/YYYY HH:MM:SS.mmm-Z  EVENT_NAME,...", so the event
// name runs from the last space before the first comma up to that comma.
std::string_view lineEventName(std::string_view line) {
    const size_t commaPos = line.find(',');
    if (commaPos == std::string_view::npos || commaPos == 0) return {};

    size_t nameStart = line.rfind(' ', commaPos - 1);
    if (nameStart == std::string_view::npos) return {};
    ++nameStart;
    if (nameStart >= commaPos) return {};
    return line.substr(nameStart, commaPos - nameStart);
}

// True for the lines the segment scan reads: the segment boundaries, and
// COMBATANT_INFO for the class colours. Almost every line is a damage or heal
// event, and all of these start with 'E' or 'C', so one character rejects
// most lines before any string comparison.
bool isScannedEvent(std::string_view name) {
    if (name.empty() || (name[0] != 'E' && name[0] != 'C')) return false;
    return name == "ENCOUNTER_START" || name == "ENCOUNTER_END" ||
           name == "CHALLENGE_MODE_START" || name == "CHALLENGE_MODE_END" ||
           name == "COMBATANT_INFO";
}

// Most a single poll() reads, unless one line is longer
constexpr size_t kMaxPollBytes = 8 * 1024 * 1024;

} // namespace

LiveLogSession::LiveLogSession() = default;

LiveLogSession::~LiveLogSession() {
    detach();
}

bool LiveLogSession::attach(const std::filesystem::path& logPath, bool scanExisting) {
    std::error_code ec;
    if (!std::filesystem::exists(logPath, ec)) {
        return false;
    }

    logPath_ = logPath;
    ++logNumber_;
    lastParsedOffset_ = 0;
    live_ = {};
    names_ = {};
    encounters_.clear();
    pullHistory_.clear();
    currentPull_ = PullSegment{};
    nextPullNumber_ = 1;
    currentTrashNumber_ = 0;
    currentBossNumber_ = 0;
    combatState_ = CombatState::Idle;
    lastCombatEventTime_ms_ = 0;
    logStartTimestampSet_ = false;
    inMythicPlus_ = false;
    currentKeystoneLevel_ = 0;
    resumesOpenPull_ = false;

    // Whoever shows this session has to let go of the last log
    publish();

    // Only segment boundaries are found here, not full events. That still
    // reads the whole file, which takes seconds on a large raid log.
    if (scanExisting) {
        scanForSegments();
    }

    return true;
}

void LiveLogSession::detach() {
    logPath_.clear();
    lastParsedOffset_ = 0;
}

void LiveLogSession::setTrackedDefensiveIds(std::unordered_set<uint32_t> ids) {
    auto tracked = std::make_shared<const std::unordered_set<uint32_t>>(std::move(ids));
    std::lock_guard<std::mutex> lock(mutex_);
    trackedDefensives_ = std::move(tracked);
}

size_t LiveLogSession::getCurrentFileSize() const {
    if (logPath_.empty()) return 0;

    try {
        return std::filesystem::file_size(logPath_);
    } catch (const std::filesystem::filesystem_error&) {
        return 0;
    }
}

bool LiveLogSession::poll() {
    if (!isAttached()) return false;

    size_t currentSize = getCurrentFileSize();
    if (currentSize <= lastParsedOffset_) {
        return false;
    }

    std::ifstream file(logPath_, std::ios::binary);
    if (!file) {
        return false;
    }

    file.seekg(lastParsedOffset_);
    if (!file) {
        return false;
    }

    // Read in pieces, so catching up on a long pull does not need the whole
    // of it in memory at once. The caller polls again for the rest.
    const size_t bytesNew = currentSize - lastParsedOffset_;
    std::string fullBuffer;
    size_t lastNewline = std::string::npos;
    for (size_t want = kMaxPollBytes; lastNewline == std::string::npos; want *= 2) {
        const size_t have = fullBuffer.size();
        const size_t upTo = (std::min)(want, bytesNew);
        if (upTo <= have) {
            // Only whole lines are parsed. A line WoW is still writing stays
            // past lastParsedOffset_, so the next poll reads it again from
            // its start.
            return false;
        }
        fullBuffer.resize(upTo);
        file.read(fullBuffer.data() + have, static_cast<std::streamsize>(upTo - have));
        const size_t got = static_cast<size_t>(file.gcount());
        fullBuffer.resize(have + got);
        if (got == 0) {
            return false;
        }
        lastNewline = fullBuffer.rfind('\n');
    }
    fullBuffer.resize(lastNewline + 1);
    const size_t bytesConsumed = lastNewline + 1;

    tokenized_segment tokenizer;
    auto result = tokenizer.tokenize(fullBuffer.c_str(), fullBuffer.size());

    if (result.empty()) {
        // Blank lines only; still move past them
        lastParsedOffset_ += bytesConsumed;
        return false;
    }

    processLines(result, fullBuffer, lastParsedOffset_);
    lastParsedOffset_ += bytesConsumed;
    publish();

    return true;
}

void LiveLogSession::processLines(const std::vector<std::vector<std::string_view>>& lines,
                                  std::string_view buffer,
                                  size_t bufferOffset) {
    std::shared_ptr<const std::unordered_set<uint32_t>> tracked;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tracked = trackedDefensives_;
    }

    for (const auto& tokens : lines) {
        if (tokens.size() < 3) {
            continue;
        }

        // Tokens are views into buffer, so the first one gives the line's
        // real file position (quotes and separators are not in the tokens).
        const size_t currentByteOffset =
            bufferOffset + static_cast<size_t>(tokens[0].data() - buffer.data());

        std::string_view eventType = tokens[2];

        // Epoch ms, date-aware so a pull across midnight keeps increasing
        int64_t absolute_ms = logLineTimeMs(tokens[0], tokens[1]);

        if (!logStartTimestampSet_ && absolute_ms > 0) {
            logStartTimestamp_ = absolute_ms;
            logStartTimestampSet_ = true;
        }

        int32_t timestamp_ms = static_cast<int32_t>(absolute_ms - logStartTimestamp_);

        if (eventType == "ENCOUNTER_START") {
            handleEncounterStart(tokens, currentByteOffset);
        } else if (eventType == "ENCOUNTER_END") {
            handleEncounterEnd(tokens, currentByteOffset);
        } else if (eventType == "CHALLENGE_MODE_START") {
            handleChallengeModeStart(tokens, currentByteOffset);
        } else if (eventType == "CHALLENGE_MODE_END") {
            handleChallengeModeEnd(tokens, currentByteOffset);
        }

        // A combat event while idle opens a trash pull, which clears the
        // last pull's data, so it has to happen before the event is stored.
        if (isCombatEventType(eventType)) {
            handleCombatEvent(timestamp_ms, currentByteOffset);
        }
        storeLogLine(live_, names_, *tracked, tokens, eventType, timestamp_ms);
    }
}

void LiveLogSession::handleCombatEvent(int32_t timestamp_ms, size_t byteOffset) {
    lastCombatEventTime_ms_ = timestamp_ms;

    if (combatState_ == CombatState::Idle) {
        ++currentTrashNumber_;
        std::string label = "Trash #" + std::to_string(currentTrashNumber_);
        startNewPull(timestamp_ms, byteOffset, label);
        currentPull_.segmentType = PullSegmentType::TrashPull;
        currentPull_.trashNumber = currentTrashNumber_;
        combatState_ = CombatState::InCombat;
    }
}

void LiveLogSession::handleEncounterStart(const std::vector<std::string_view>& tokens, size_t byteOffset) {
    if (tokens.size() < parser::EventParser<parser::EncounterStartTag>::expected_token_count()) {
        return;
    }

    auto data = parser::EventParser<parser::EncounterStartTag>::parse_and_return(tokens);
    int32_t timestamp_ms = static_cast<int32_t>(data.timestamp_ms - logStartTimestamp_);

    // Close the preceding trash pull or boss attempt
    if (combatState_ != CombatState::Idle) {
        endCurrentPull(timestamp_ms, byteOffset);
        combatState_ = CombatState::Idle;
    }

    // The first raid encounter of the session starts a run, so a raid
    // night is grouped in the UI the way an M+ key is. pullHistory_ is
    // kept so earlier wipes stay selectable.
    if (!inMythicPlus_ && encounters_.empty()) {
        ++currentDungeonRunId_;
        currentDungeonName_ = std::string(data.encounterName);
        if (onDungeonStart_) {
            onDungeonStart_(currentDungeonRunId_, currentDungeonName_, 0);
        }
    }

    // Keep the preceding trash data (clearData=false): the boss's own
    // records won't flush until the kill, and the live view falls back to
    // session-so-far in the meantime.
    beginBossPull(data.encounterName, data.encounterId, data.difficultyId,
                  timestamp_ms, byteOffset, /*clearData=*/false);
}

void LiveLogSession::handleEncounterEnd(const std::vector<std::string_view>& tokens, size_t byteOffset) {
    if (tokens.size() < parser::EventParser<parser::EncounterEndTag>::expected_token_count()) {
        return;
    }

    auto data = parser::EventParser<parser::EncounterEndTag>::parse_and_return(tokens);
    int32_t timestamp_ms = static_cast<int32_t>(data.timestamp_ms - logStartTimestamp_);
    finishBossPull(data.success == 1, timestamp_ms, byteOffset);
}

void LiveLogSession::beginBossPull(std::string_view encounterName, uint32_t encounterId,
                                   uint32_t difficultyId, int32_t timestamp_ms,
                                   size_t byteOffset, bool clearData) {
    combatState_ = CombatState::InEncounter;
    ++currentBossNumber_;
    std::string label = inMythicPlus_
        ? "Boss " + std::to_string(currentBossNumber_) + ": " + std::string(encounterName)
        : std::string(encounterName);  // Raids use plain boss name
    startNewPull(timestamp_ms, byteOffset, label, clearData);

    currentPull_.isEncounter = true;
    currentPull_.segmentType = PullSegmentType::BossPull;
    currentPull_.bossNumber = currentBossNumber_;
    currentPull_.encounterId = encounterId;
    currentPull_.difficultyId = difficultyId;
    currentPull_.inMythicPlus = inMythicPlus_;
    currentPull_.keystoneLevel = currentKeystoneLevel_;

    EncounterSegment segment;
    segment.encounterName = std::string(encounterName);
    segment.encounterId = encounterId;
    segment.difficultyId = difficultyId;
    segment.startByteOffset = byteOffset;
    segment.startTimestamp_ms = timestamp_ms;
    encounters_.push_back(segment);
}

void LiveLogSession::finishBossPull(bool success, int32_t timestamp_ms, size_t byteOffset) {
    currentPull_.success = success;

    if (!encounters_.empty()) {
        auto& segment = encounters_.back();
        segment.endByteOffset = byteOffset;
        segment.endTimestamp_ms = timestamp_ms;
        segment.isSuccess = success;
    }

    endCurrentPull(timestamp_ms, byteOffset);
    combatState_ = CombatState::Idle;
}

void LiveLogSession::pushTrashSegment(size_t startOffset, size_t endOffset,
                                      int32_t startTime_ms, int32_t endTime_ms) {
    ++currentTrashNumber_;
    PullSegment trash;
    trash.label = "Trash #" + std::to_string(currentTrashNumber_);
    trash.segmentType = PullSegmentType::TrashPull;
    trash.trashNumber = currentTrashNumber_;
    trash.startByteOffset = startOffset;
    trash.endByteOffset = endOffset;
    trash.startTime_ms = startTime_ms;
    trash.endTime_ms = endTime_ms;
    trash.dungeonRunId = currentDungeonRunId_;
    trash.inMythicPlus = true;
    trash.keystoneLevel = currentKeystoneLevel_;
    trash.pullNumber = nextPullNumber_++;
    stampGroupInfo(trash);
    pullHistory_.push_back(trash);
}

const PullSegment& LiveLogSession::pushDungeonOverall(size_t endOffset, int32_t endTime_ms) {
    PullSegment overall;
    overall.label = "Overall - " + currentDungeonName_;
    overall.segmentType = PullSegmentType::DungeonOverall;
    overall.startByteOffset = challengeModeStartOffset_;
    overall.endByteOffset = endOffset;
    overall.startTime_ms = challengeModeStartTime_ms_;
    overall.endTime_ms = endTime_ms;
    overall.dungeonRunId = currentDungeonRunId_;
    overall.inMythicPlus = true;
    overall.keystoneLevel = currentKeystoneLevel_;
    overall.pullNumber = nextPullNumber_++;
    stampGroupInfo(overall);
    pullHistory_.push_back(overall);
    return pullHistory_.back();
}

void LiveLogSession::handleChallengeModeStart(const std::vector<std::string_view>& tokens, size_t byteOffset) {
    if (tokens.size() < parser::EventParser<parser::ChallengeModeStartTag>::expected_token_count()) {
        return;
    }

    auto data = parser::EventParser<parser::ChallengeModeStartTag>::parse_and_return(tokens);
    int32_t timestamp_ms = static_cast<int32_t>(
        logLineTimeMs(tokens[0], tokens[1]) - logStartTimestamp_);

    // An open pull is closed and its data stays on screen until the first
    // trash pull of the new key clears it. With no pull open, events since
    // the last pull (leftover buffs and the like) are dropped now.
    if (combatState_ != CombatState::Idle) {
        endCurrentPull(lastCombatEventTime_ms_, byteOffset);
        combatState_ = CombatState::Idle;
    } else {
        live_ = {};
    }

    // Only the per-run state is reset. pullHistory_ is grouped by
    // dungeonRunId, so earlier runs stay in the selector, and the name
    // caches are kept across runs.
    closeCurrentRun(byteOffset, timestamp_ms);

    encounters_.clear();
    currentPull_ = PullSegment{};
    currentTrashNumber_ = 0;
    currentBossNumber_ = 0;
    lastCombatEventTime_ms_ = 0;

    ++currentDungeonRunId_;
    currentDungeonName_ = std::string(data.zoneName);
    inMythicPlus_ = true;
    currentKeystoneLevel_ = data.keystoneLevel;

    // Remember where the run began so CHALLENGE_MODE_END can build the
    // "Overall - <dungeon>" segment spanning the whole key.
    challengeModeStartOffset_ = byteOffset;
    challengeModeStartTime_ms_ = timestamp_ms;

    if (onDungeonStart_) {
        onDungeonStart_(currentDungeonRunId_, currentDungeonName_, currentKeystoneLevel_);
    }
}

void LiveLogSession::handleChallengeModeEnd(const std::vector<std::string_view>& tokens, size_t byteOffset) {
    int32_t timestamp_ms = (tokens.size() >= 2)
        ? static_cast<int32_t>(logLineTimeMs(tokens[0], tokens[1]) - logStartTimestamp_)
        : lastCombatEventTime_ms_;

    if (combatState_ != CombatState::Idle) {
        endCurrentPull(lastCombatEventTime_ms_, byteOffset);
        combatState_ = CombatState::Idle;
    }

    // The "Overall - <dungeon>" segment spanning the whole key, matching
    // the one the offline scan builds.
    if (inMythicPlus_) {
        // A copy: the callback must not hold a reference into pullHistory_
        const PullSegment overall = pushDungeonOverall(byteOffset, timestamp_ms);
        if (onPullEnd_) {
            onPullEnd_(overall);
        }
    }

    // The run has an Overall segment by now, so no placeholder is added
    closeCurrentRun(byteOffset, timestamp_ms);

    inMythicPlus_ = false;
    currentKeystoneLevel_ = 0;
    challengeModeStartOffset_ = 0;
}

void LiveLogSession::startNewPull(int32_t timestamp_ms, size_t byteOffset,
                                  const std::string& label, bool clearData) {
    // endCurrentPull() leaves the last pull's data in place so the live
    // view does not go blank between pulls; it is cleared here instead.
    //
    // A boss ENCOUNTER_START passes clearData=false. Boss records are only
    // written when the kill flushes them, so clearing would leave the view
    // empty for the whole fight. The boss segment's own time window filters
    // the older trash out (getTimeRange, CurrentPull case), and the next
    // trash pull clears, so memory stays bounded.
    if (clearData) {
        live_ = {};
    }

    // A log opened just after a key started has the run down as left without
    // a fight. This is its first one.
    if (inMythicPlus_ && !pullHistory_.empty() &&
        pullHistory_.back().segmentType == PullSegmentType::EmptyRun &&
        pullHistory_.back().dungeonRunId == currentDungeonRunId_) {
        pullHistory_.pop_back();
    }

    currentPull_ = PullSegment{};
    currentPull_.startByteOffset = byteOffset;
    currentPull_.startTime_ms = timestamp_ms;
    currentPull_.label = label;
    currentPull_.pullNumber = nextPullNumber_++;
    currentPull_.inMythicPlus = inMythicPlus_;
    currentPull_.keystoneLevel = currentKeystoneLevel_;
    currentPull_.dungeonRunId = currentDungeonRunId_;
    stampGroupInfo(currentPull_);

    if (onPullStart_) {
        onPullStart_(currentPull_);
    }
}

void LiveLogSession::stampGroupInfo(PullSegment& seg) const {
    // Only M+ segments are grouped under a header. Raid pulls keep an empty
    // dungeonName and are listed flat. dungeonEndTime_ms stays 0 until the
    // run is closed.
    if (!seg.inMythicPlus) return;
    seg.dungeonName = currentDungeonName_;
    seg.dungeonStartTime_ms = challengeModeStartTime_ms_;
}

void LiveLogSession::closeCurrentRun(size_t endOffset, int32_t endTime_ms) {
    if (!inMythicPlus_ || currentDungeonRunId_ == 0) return;

    bool hasSegments = false;
    for (const auto& seg : pullHistory_) {
        if (seg.dungeonRunId == currentDungeonRunId_) { hasSegments = true; break; }
    }

    // A key that was started and abandoned writes no combat and so has no
    // segments. A placeholder keeps it visible as its own group.
    if (!hasSegments) {
        PullSegment empty;
        empty.label = "No log writes";
        empty.segmentType = PullSegmentType::EmptyRun;
        empty.startByteOffset = challengeModeStartOffset_;
        empty.endByteOffset = endOffset;
        empty.startTime_ms = challengeModeStartTime_ms_;
        empty.endTime_ms = endTime_ms;
        empty.dungeonRunId = currentDungeonRunId_;
        empty.inMythicPlus = true;
        empty.keystoneLevel = currentKeystoneLevel_;
        empty.pullNumber = nextPullNumber_++;
        stampGroupInfo(empty);
        pullHistory_.push_back(empty);
    }

    // Every segment of the run gets its end time so the group header can
    // show the key's duration. WoW rarely writes CHALLENGE_MODE_END for a
    // key that was left, so this runs at any run boundary: the next key
    // start, CHALLENGE_MODE_END or the end of the log.
    for (auto& seg : pullHistory_) {
        if (seg.dungeonRunId == currentDungeonRunId_ && seg.inMythicPlus) {
            seg.dungeonEndTime_ms = endTime_ms;
        }
    }
}

void LiveLogSession::endCurrentPull(int32_t timestamp_ms, size_t byteOffset) {
    currentPull_.endTime_ms = timestamp_ms;
    currentPull_.endByteOffset = byteOffset;

    pullHistory_.push_back(currentPull_);

    // The data is not cleared here, so the overlay keeps showing the
    // finished fight until the next pull starts.

    if (onPullEnd_) {
        onPullEnd_(currentPull_);
    }
}

void LiveLogSession::scanForSegments() {
    // Finds segment boundaries and byte offsets without parsing events.
    // Trash segments exist only inside a key:
    //   Trash #1: CHALLENGE_MODE_START to the first ENCOUNTER_START
    //   Trash #N: ENCOUNTER_END of boss N-1 to ENCOUNTER_START of boss N
    // Outside a key only boss encounters are listed.

    size_t currentSize = getCurrentFileSize();
    if (currentSize == 0) return;

    std::ifstream file(logPath_, std::ios::binary);
    if (!file) return;

    // This takes seconds on a large raid log. The scan flag lets the
    // segment dropdown say that it is scanning while results come in.
    segmentScanInProgress_.store(true);

    // Read in fixed chunks: raid logs reach gigabytes, and chunking keeps
    // memory flat and lets segments appear before the read finishes.
    constexpr size_t kScanChunk = 8 * 1024 * 1024;
    std::string buffer;
    size_t chunkBase = 0;   // Absolute file offset of buffer[0]
    size_t lineStart = 0;   // Local index into buffer

    // Pulls the next chunk in, dropping everything before lineStart
    // (an unfinished line at the buffer end survives as the prefix).
    // Returns false once the file is exhausted.
    auto refill = [&]() -> bool {
        // lineStart can sit one past the end after the EOF partial line
        // (lineEnd == buffer.size(), then +1); erase throws on pos > size
        size_t consumed = (std::min)(lineStart, buffer.size());
        buffer.erase(0, consumed);
        chunkBase += consumed;
        lineStart = 0;

        size_t alreadyBuffered = buffer.size();
        size_t fileConsumed = chunkBase + alreadyBuffered;
        if (fileConsumed >= currentSize) {
            return false;
        }
        size_t toRead = (std::min)(kScanChunk, currentSize - fileConsumed);
        buffer.resize(alreadyBuffered + toRead);
        file.read(buffer.data() + alreadyBuffered, static_cast<std::streamsize>(toRead));
        size_t got = static_cast<size_t>(file.gcount());
        buffer.resize(alreadyBuffered + got);
        return got > 0;
    };

    // Where the next trash segment would start (absolute offset, M+ only)
    size_t lastBoundaryOffset = 0;
    int32_t lastBoundaryTime_ms = 0;

    // Where live parsing takes over if a boss pull is still open at the end
    // of the log: the line after its ENCOUNTER_START
    size_t openPullOffset = 0;
    // Whether the key's current trash segment has any combat yet
    bool trashHasCombat = false;

    // New segments are published after each chunk
    size_t publishedPulls = 0;
    auto publishProgress = [&]() {
        if (pullHistory_.size() != publishedPulls) {
            publishedPulls = pullHistory_.size();
            publish();
        }
    };

    refill();

    while (true) {
        if (lineStart >= buffer.size()) {
            publishProgress();
            if (!refill() || buffer.empty()) {
                break;
            }
        }

        size_t lineEnd = buffer.find('\n', lineStart);
        if (lineEnd == std::string::npos) {
            // Line may continue into the next chunk
            publishProgress();
            if (refill()) {
                continue;
            }
            // A last line without its end is still being written. poll()
            // reads it once it is whole.
            break;
        }

        std::string_view line(buffer.data() + lineStart, lineEnd - lineStart);

        // lineStart and lineEnd are relative to the buffer window
        const size_t absLineStart = chunkBase + lineStart;
        const size_t absLineEnd = chunkBase + lineEnd;

        const std::string_view eventType = lineEventName(line);
        if (isScannedEvent(eventType)) {
            handleScannedBoundary(eventType, line, absLineStart, absLineEnd, trashHasCombat,
                                  lastBoundaryOffset, lastBoundaryTime_ms);
            if (eventType == "ENCOUNTER_START") {
                openPullOffset = absLineEnd + 1;
            }
            if (eventType != "COMBATANT_INFO") {
                trashHasCombat = false;
            }
        } else if (inMythicPlus_ && !trashHasCombat) {
            trashHasCombat = isCombatEventType(eventType);
        }

        lineStart = lineEnd + 1;
    }

    // poll() continues from here. What is still going on is read from its
    // start: an overlay opened in the middle of a pull must count the damage
    // done before it was opened, because the pull is timed from its start.
    lastParsedOffset_ = chunkBase + (std::min)(lineStart, buffer.size());
    if (combatState_ == CombatState::InEncounter && openPullOffset > 0) {
        lastParsedOffset_ = openPullOffset;
        resumesOpenPull_ = true;
    } else if (inMythicPlus_ && trashHasCombat && lastBoundaryOffset > 0) {
        lastParsedOffset_ = lastBoundaryOffset;
        resumesOpenPull_ = true;
    } else {
        // A key left without a fight going on is closed here, timed to the
        // last event seen (or given a placeholder if it had no combat).
        closeCurrentRun(lastParsedOffset_, lastCombatEventTime_ms_);
    }

    segmentScanInProgress_.store(false);

    publish();
}

void LiveLogSession::handleScannedBoundary(std::string_view eventType, std::string_view line,
                                           size_t absLineStart, size_t absLineEnd,
                                           bool trashHasCombat,
                                           size_t& lastBoundaryOffset,
                                           int32_t& lastBoundaryTime_ms) {
    tokenized_segment tokenizer;
    std::string lineStr(line);
    auto result = tokenizer.tokenize(lineStr.c_str(), lineStr.size());
    if (result.empty() || result[0].size() < 3) {
        return;
    }
    const auto& tokens = result[0];

    if (eventType == "COMBATANT_INFO") {
        rememberSpec(tokens, names_);
        return;
    }

    int64_t absolute_ms = logLineTimeMs(tokens[0], tokens[1]);
    if (!logStartTimestampSet_ && absolute_ms > 0) {
        logStartTimestamp_ = absolute_ms;
        logStartTimestampSet_ = true;
    }
    int32_t timestamp_ms = static_cast<int32_t>(absolute_ms - logStartTimestamp_);

    // Trash runs from the previous boundary of the key to this line. As in
    // the live parse, there is none without combat.
    const bool trashBeforeThisLine =
        inMythicPlus_ && trashHasCombat && lastBoundaryOffset > 0;

    if (eventType == "CHALLENGE_MODE_START") {
        // Close the previous run and reset only the per-run state. Earlier
        // runs stay in the list under their own dungeonRunId.
        closeCurrentRun(absLineStart, timestamp_ms);
        encounters_.clear();
        currentPull_ = PullSegment{};
        currentTrashNumber_ = 0;
        currentBossNumber_ = 0;
        combatState_ = CombatState::Idle;

        if (tokens.size() >= parser::EventParser<parser::ChallengeModeStartTag>::expected_token_count()) {
            auto data = parser::EventParser<parser::ChallengeModeStartTag>::parse_and_return(tokens);
            ++currentDungeonRunId_;
            currentDungeonName_ = std::string(data.zoneName);
            inMythicPlus_ = true;
            currentKeystoneLevel_ = data.keystoneLevel;

            challengeModeStartOffset_ = absLineStart;
            challengeModeStartTime_ms_ = timestamp_ms;

            lastBoundaryOffset = absLineEnd + 1;  // Trash #1 starts after this line
            lastBoundaryTime_ms = timestamp_ms;
        }
    } else if (eventType == "CHALLENGE_MODE_END") {
        if (combatState_ != CombatState::Idle) {
            // The key was left in the middle of a boss
            endCurrentPull(timestamp_ms, absLineStart);
            combatState_ = CombatState::Idle;
        } else if (trashBeforeThisLine) {
            // Trash after the last boss
            pushTrashSegment(lastBoundaryOffset, absLineStart, lastBoundaryTime_ms, timestamp_ms);
        }

        if (inMythicPlus_ && challengeModeStartOffset_ > 0) {
            // Include the CHALLENGE_MODE_END line
            pushDungeonOverall(absLineEnd + 1, timestamp_ms);
        }

        // The run has an Overall segment, so no placeholder is added
        closeCurrentRun(absLineEnd + 1, timestamp_ms);

        inMythicPlus_ = false;
        lastBoundaryOffset = 0;
        challengeModeStartOffset_ = 0;
    } else if (eventType == "ENCOUNTER_START") {
        if (tokens.size() >= parser::EventParser<parser::EncounterStartTag>::expected_token_count()) {
            auto data = parser::EventParser<parser::EncounterStartTag>::parse_and_return(tokens);

            // Trash leading up to this boss
            if (trashBeforeThisLine) {
                pushTrashSegment(lastBoundaryOffset, absLineStart, lastBoundaryTime_ms, timestamp_ms);
            }

            // If not in M+, this starts a new run (raid)
            if (!inMythicPlus_ && encounters_.empty()) {
                ++currentDungeonRunId_;
                currentDungeonName_ = std::string(data.encounterName);
            }

            beginBossPull(data.encounterName, data.encounterId, data.difficultyId,
                          timestamp_ms, absLineStart, /*clearData=*/true);
        }
    } else if (eventType == "ENCOUNTER_END") {
        if (tokens.size() >= parser::EventParser<parser::EncounterEndTag>::expected_token_count()) {
            auto data = parser::EventParser<parser::EncounterEndTag>::parse_and_return(tokens);
            finishBossPull(data.success == 1, timestamp_ms, absLineEnd);

            if (inMythicPlus_) {
                lastBoundaryOffset = absLineEnd + 1;  // Next trash starts after this line
                lastBoundaryTime_ms = timestamp_ms;
            }
        }
    }

    lastCombatEventTime_ms_ = timestamp_ms;
}

std::shared_ptr<const LiveLogSession::Snapshot> LiveLogSession::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void LiveLogSession::publish() {
    auto now = std::make_shared<Snapshot>();
    now->logPath = logPath_;
    now->logNumber = logNumber_;
    now->logStart_ms = logStartTimestamp_;
    now->currentPull = currentPull_;
    now->inCombat = (combatState_ != CombatState::Idle);
    now->resumesOpenPull = resumesOpenPull_;
    now->pullHistory = pullHistory_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_ = std::move(now);
    }
    if (onDataUpdate_) {
        onDataUpdate_();
    }
}

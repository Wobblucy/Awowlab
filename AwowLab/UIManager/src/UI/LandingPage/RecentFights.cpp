#include "UI/LandingPage/RecentFights.h"
#include <imgui.h>
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Text.h"
#include "AwlUI/Format.h"
#include "AwlUI/Names.h"
#include "Core/LocalizationManager.h"
#include "Core/FightIndex.h"
#include "UI/GroupRoster.h"
#include <algorithm>
#include <filesystem>
#include <system_error>
#include <cstring>
#include <ctime>
#include <map>
#include <tuple>

namespace {

constexpr const char* kDot = " \xC2\xB7 ";   // " · "

// Date and time patterns are translated strings. A pattern strftime does
// not know would end the program on Windows, so anything outside this short
// list falls back to the English one.
bool safePattern(const char* pattern) {
    for (const char* c = pattern; *c; ++c) {
        if (*c != '%') continue;
        ++c;
        if (*c == '#') ++c;
        if (!*c || !std::strchr("aAbBdHIjmMpSyY%", *c)) return false;
    }
    return true;
}

std::tm localTime(int64_t epochMs) {
    const std::time_t seconds = static_cast<std::time_t>(epochMs / 1000);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &seconds);
#else
    localtime_r(&seconds, &tm);
#endif
    return tm;
}

std::string formatWith(const char* key, const char* fallback, int64_t epochMs) {
    const char* pattern = L(key);
    if (!safePattern(pattern)) pattern = fallback;
    const std::tm tm = localTime(epochMs);
    char text[64];
    const size_t length = std::strftime(text, sizeof(text), pattern, &tm);
    return std::string(text, length);
}

// Days since 1970-01-01 for a calendar date, so two local dates can be
// subtracted without daylight-saving surprises
int64_t civilDay(const std::tm& tm) {
    int64_t y = tm.tm_year + 1900;
    const int64_t m = tm.tm_mon + 1;
    const int64_t d = tm.tm_mday;
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t localDay(int64_t epochMs) {
    return civilDay(localTime(epochMs));
}

// Reports number difficulties the WarcraftLogs way, combat logs the game's
const char* badgeKey(int32_t difficulty, bool gameIds) {
    if (gameIds) {
        switch (difficulty) {
            case 7: case 17:  return "common.lfr";
            case 1: case 14:  return "badge.normal";
            case 2: case 15:  return "badge.heroic";
            case 8: case 16: case 23: return "badge.mythic";   // 8: a boss inside a key
            default:          return nullptr;
        }
    }
    switch (difficulty) {
        case 1:  return "common.lfr";
        case 3:  return "badge.normal";
        case 4:  return "badge.heroic";
        case 5:  return "badge.mythic";
        default: return nullptr;
    }
}

// 0 LFR to 3 Mythic, from the same numbering badgeKey reads
int8_t tierOf(int32_t difficulty, bool gameIds) {
    const char* key = badgeKey(difficulty, gameIds);
    if (!key) return -1;
    if (std::strcmp(key, "common.lfr") == 0) return 0;
    if (std::strcmp(key, "badge.normal") == 0) return 1;
    if (std::strcmp(key, "badge.heroic") == 0) return 2;
    return 3;
}

std::string dayHeader(int64_t day, int64_t today, int64_t epochMs) {
    const int64_t ago = today - day;
    if (ago <= 0) return L("common.today");
    if (ago == 1) return L("home.yesterday");
    if (ago < 7) return LF("home.days_ago", static_cast<int>(ago));
    return formatWith("home.date_format", "%m/%d/%Y", epochMs);
}

// Fills the row's strings from its pulls
void describe(RecentRow& row) {
    const bool keystone = row.keystone > 0;
    const int count = static_cast<int>(row.pulls.size());

    int lastKill = -1;
    int longest = 0;
    for (int i = 0; i < count; ++i) {
        if (row.pulls[i].kill) lastKill = i;
        if (row.pulls[i].durationMs > row.pulls[longest].durationMs) longest = i;
    }
    row.success = lastKill >= 0;
    row.bestIndex = row.success ? lastKill : count - 1;

    const bool fromLog = row.source == RecentRow::Source::LocalLog;
    if (keystone) {
        row.badge = "+" + std::to_string(row.keystone);
    } else if (const char* key = badgeKey(row.difficulty, fromLog)) {
        row.badge = L(key);
    } else {
        row.badge = "?";
    }

    const auto ids = fromLog ? awlui::names::DifficultyIds::Game : awlui::names::DifficultyIds::WarcraftLogs;
    const std::string difficulty = keystone ? LF("home.keystone", row.keystone)
                                            : std::string(L(awlui::names::difficultyKey(row.difficulty, ids)));
    const std::string pulls = count == 1 ? std::string(L(keystone ? "home.run_one" : "home.pull_one"))
                                         : LF(keystone ? "home.runs" : "home.pulls", count);
    row.sublineShort = difficulty + kDot + pulls;
    // Where it came from: WarcraftLogs, or the log's file name
    const std::string source =
        fromLog ? std::filesystem::path(row.logPath).filename().string() : std::string("WarcraftLogs");
    row.subline = row.sublineShort + kDot + source;
    row.sourceLabel = row.missing ? std::string(L("home.file_missing")) : source;
    row.countText = std::to_string(count);
    if (row.missing) {
        row.subline = L("home.file_missing");
        row.sublineShort = row.subline;
    }

    row.result = L(pullResultKey(keystone, row.success));
    row.duration = awlui::format::formatDuration(row.pulls[row.success ? lastKill : longest].durationMs);

    // The clock time when it was played on the day it is listed under,
    // otherwise the date it was played
    row.time = localDay(row.lastPlayedMs) == localDay(row.openedAtMs)
        ? formatWith("home.time_format", "%I:%M %p", row.lastPlayedMs)
        : formatWith("home.date_short", "%m/%d", row.lastPlayedMs);
}

}  // namespace

std::string RecentFights::clockTime(int64_t epochMs) {
    return formatWith("home.time_format", "%I:%M %p", epochMs);
}

std::string RecentFights::shortDate(int64_t epochMs) {
    return formatWith("home.date_short", "%m/%d", epochMs);
}

void RecentFights::build(const std::vector<IndexedSource>& sources, int64_t nowMs,
                         const EventsCached& eventsCached, const RecentFilter& filter) {
    rows_.clear();
    days_.clear();
    std::fill(std::begin(counts_), std::end(counts_), size_t{0});
    std::fill(std::begin(tierCounts_), std::end(tierCounts_), size_t{0});
    keyLevels_.clear();
    widestSupport_ = 0;
    widestDamage_ = 0;
    // Each row's pulls' players, to take the best pull's group once it is known
    std::vector<std::vector<const std::vector<IndexedPlayer>*>> playersOf;

    // One row per report or log, boss (or dungeon) and difficulty; the
    // index holds bosses and keys only
    for (const IndexedSource& source : sources) {
        const bool fromLog = source.kind == IndexedSource::Kind::Log;
        bool missing = false;
        if (fromLog) {
            std::error_code error;
            missing = !std::filesystem::exists(source.id, error);
        }
        std::map<std::tuple<uint32_t, std::string, uint32_t, uint32_t>, size_t> rowOf;
        std::vector<const IndexedPull*> pulls;
        for (const IndexedPull& pull : source.pulls) {
            if (pull.encounterId > 0 || pull.keystone > 0) pulls.push_back(&pull);
        }
        std::sort(pulls.begin(), pulls.end(),
                  [](const IndexedPull* a, const IndexedPull* b) { return a->startMs < b->startMs; });

        for (const IndexedPull* pull : pulls) {
            auto [it, added] = rowOf.try_emplace(
                std::make_tuple(pull->encounterId, pull->encounterId > 0 ? std::string() : pull->name,
                                pull->difficulty, pull->keystone),
                rows_.size());
            if (added) {
                RecentRow row;
                row.source = fromLog ? RecentRow::Source::LocalLog : RecentRow::Source::Report;
                (fromLog ? row.logPath : row.reportCode) = source.id;
                row.name = pull->name;
                row.encounterId = static_cast<int32_t>(pull->encounterId);
                row.difficulty = static_cast<int32_t>(pull->difficulty);
                row.keystone = static_cast<int32_t>(pull->keystone);
                row.challengeMode = pull->challengeMode;
                row.kind = static_cast<RecentRow::Kind>(fightKindOf(*pull, fromLog));
                if (row.kind == RecentRow::Kind::Raid) row.tier = tierOf(row.difficulty, fromLog);
                row.openedAtMs = source.openedAtMs;
                row.missing = missing;
                rows_.push_back(std::move(row));
                playersOf.emplace_back();
            }
            RecentRow& row = rows_[it->second];
            playersOf[it->second].push_back(&pull->players);
            row.fightIds.push_back(pull->fightId);
            row.pullStartMs.push_back(pull->startMs);
            row.pullStartedAtMs.push_back(pull->startedAtMs);
            row.pulls.push_back({pull->durationMs, pull->kill});
            if (pull->startedAtMs > 0) {
                row.lastPlayedMs = std::max(row.lastPlayedMs, pull->startedAtMs + pull->durationMs);
            }
        }
    }

    indexed_ = rows_.size();
    for (size_t i = 0; i < rows_.size(); ++i) {
        RecentRow& row = rows_[i];
        // The tabs and the difficulty and key menus count what the date or
        // season lets through, whatever kind is chosen
        const int64_t played = row.lastPlayedMs > 0 ? row.lastPlayedMs : row.openedAtMs;
        const bool inTime = filter.lists(row) &&
                            (filter.sinceMs <= 0 || played >= filter.sinceMs);
        if (inTime) {
            ++counts_[static_cast<int>(row.kind)];
            if (row.tier >= 0) ++tierCounts_[row.tier];
            if (row.keystone > 0) keyLevels_.push_back(row.keystone);
        }
        // Never opened by time: list it by when it was played
        if (row.openedAtMs == 0) row.openedAtMs = row.lastPlayedMs;
        describe(row);
        // The group of the pull a click opens, or of the latest pull that knows it
        const auto& players = playersOf[i];
        const std::vector<IndexedPlayer>* group = players[row.bestIndex];
        if (group->empty()) {
            for (auto it = players.rbegin(); it != players.rend(); ++it) {
                if (!(*it)->empty()) {
                    group = *it;
                    break;
                }
            }
        }
        if (!group->empty()) {
            row.group = groupLines(*group, &row.multiSpec);
            for (const IndexedPlayer& player : *group) row.classes.push_back(player.className);
        }
    }
    std::sort(keyLevels_.begin(), keyLevels_.end());
    keyLevels_.erase(std::unique(keyLevels_.begin(), keyLevels_.end()), keyLevels_.end());

    if (filter.any()) {
        std::erase_if(rows_, [&filter](const RecentRow& row) {
            if (filter.kind >= 0 && static_cast<int>(row.kind) != filter.kind) return true;
            if (filter.tier >= 0 && row.tier != filter.tier) return true;
            if (filter.minKey > 0 && row.keystone < filter.minKey) return true;
            if (filter.maxKey > 0 && row.keystone > filter.maxKey) return true;
            const int64_t played = row.lastPlayedMs > 0 ? row.lastPlayedMs : row.openedAtMs;
            if (!filter.lists(row)) return true;
            return filter.sinceMs > 0 && played < filter.sinceMs;
        });
    }

    for (RecentRow& row : rows_) {
        // The fight a click on the row opens may still need downloading
        // and which pulls are downloaded already
        if (row.source == RecentRow::Source::Report && eventsCached) {
            for (size_t i = 0; i < row.pulls.size(); ++i) {
                row.pulls[i].ready = eventsCached(row.reportCode, row.fightIds[i]);
            }
            row.metadataOnly = !row.pulls[row.bestIndex].ready;
        }
    }

    // Recently opened first, as a launcher lists them; ties by the last pull
    std::sort(rows_.begin(), rows_.end(), [](const RecentRow& a, const RecentRow& b) {
        if (a.openedAtMs != b.openedAtMs) return a.openedAtMs > b.openedAtMs;
        return a.lastPlayedMs > b.lastPlayedMs;
    });
    for (const RecentRow& row : rows_) {
        widestSupport_ = std::max({widestSupport_, static_cast<int>(row.group[0].size()),
                                   static_cast<int>(row.group[1].size())});
        widestDamage_ = std::max({widestDamage_, static_cast<int>(row.group[2].size()),
                                  static_cast<int>(row.group[3].size())});
    }

    const int64_t today = localDay(nowMs);
    const auto playedAt = [](const RecentRow& row) { return row.lastPlayedMs > 0 ? row.lastPlayedMs : row.openedAtMs; };
    for (RecentRow& row : rows_) {
        const int64_t played = playedAt(row);
        row.whenLabel = dayHeader(localDay(played), today, played);
    }

    std::string summary;
    const auto add = [&summary](const std::string& part) {
        if (!summary.empty()) summary += kDot;
        summary += part;
    };

    if (filter.order == 1) {
        // One group per boss or dungeon, whatever the source or difficulty:
        // raids, then keys, then the rest, each newest-played first, and a
        // group's rows newest first
        // By name: combat logs and WarcraftLogs number some bosses
        // differently, and one boss should be one group
        const auto keyOf = [](const RecentRow& row) { return row.name; };
        std::map<std::string, int64_t> newest;
        for (const RecentRow& row : rows_) {
            int64_t& at = newest[keyOf(row)];
            at = std::max(at, playedAt(row));
        }
        const auto kindRank = [](RecentRow::Kind kind) {
            return kind == RecentRow::Kind::Raid ? 0 : kind == RecentRow::Kind::MythicPlus ? 1 : 2;
        };
        std::stable_sort(rows_.begin(), rows_.end(), [&](const RecentRow& a, const RecentRow& b) {
            const std::string ka = keyOf(a);
            const std::string kb = keyOf(b);
            if (ka != kb) {
                if (kindRank(a.kind) != kindRank(b.kind)) return kindRank(a.kind) < kindRank(b.kind);
                const int64_t na = newest[ka];
                const int64_t nb = newest[kb];
                return na != nb ? na > nb : ka < kb;
            }
            return playedAt(a) > playedAt(b);
        });
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            if (days_.empty() || keyOf(rows_[days_.back().first]) != keyOf(rows_[i])) {
                const RecentRow& row = rows_[i];
                const char* kindKey = row.kind == RecentRow::Kind::Raid       ? "common.raid"
                                    : row.kind == RecentRow::Kind::MythicPlus ? "home.kind_dungeon"
                                                                              : "home.kind_other";
                days_.push_back({row.name, {}, L(kindKey), i, 0});
            }
            ++days_.back().count;
        }
        // Each boss's totals: fights, pulls and kills; or runs, how many were
        // completed and the highest key
        for (RecentDay& group : days_) {
            int pulls = 0, kills = 0, runs = 0, completed = 0, best = 0;
            for (int i = group.first; i < group.first + group.count; ++i) {
                const RecentRow& row = rows_[i];
                for (const awlui::PullMark& pull : row.pulls) {
                    if (row.keystone > 0) {
                        ++runs;
                        if (pull.kill) ++completed;
                    } else {
                        ++pulls;
                        if (pull.kill) ++kills;
                    }
                }
                best = std::max(best, row.keystone);
            }
            summary.clear();
            if (runs > 0) {
                add(runs == 1 ? std::string(L("home.run_one")) : LF("home.runs", runs));
                add(LF("home.completed_n", completed));
                if (best > 0) add(LF("home.best_key", ("+" + std::to_string(best)).c_str()));
            } else {
                add(group.count == 1 ? std::string(L("home.fight_one")) : LF("home.fights", group.count));
                add(pulls == 1 ? std::string(L("home.pull_one")) : LF("home.pulls", pulls));
                if (kills > 0) add(kills == 1 ? std::string(L("home.kill_one")) : LF("home.kills", kills));
            }
            group.summary = summary;
        }
        return;
    }

    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        const int64_t day = localDay(rows_[i].openedAtMs);
        if (days_.empty() || localDay(rows_[days_.back().first].openedAtMs) != day) {
            days_.push_back({dayHeader(day, today, rows_[i].openedAtMs), {}, {}, i, 0});
        }
        ++days_.back().count;
    }

    // Each day's totals: pulls and kills for bosses, runs for keys, from
    // separate strings so no sentence is put together from parts
    for (RecentDay& day : days_) {
        int pulls = 0, kills = 0, runs = 0;
        for (int i = day.first; i < day.first + day.count; ++i) {
            const RecentRow& row = rows_[i];
            for (const awlui::PullMark& pull : row.pulls) {
                if (row.keystone > 0) {
                    ++runs;
                } else {
                    ++pulls;
                    if (pull.kill) ++kills;
                }
            }
        }
        summary.clear();
        if (pulls > 0) {
            add(pulls == 1 ? std::string(L("home.pull_one")) : LF("home.pulls", pulls));
            if (kills > 0) add(kills == 1 ? std::string(L("home.kill_one")) : LF("home.kills", kills));
        }
        if (runs > 0) add(runs == 1 ? std::string(L("home.run_one")) : LF("home.runs", runs));
        day.summary = summary;
    }
}

awlui::FightRowData RecentFights::rowData(const RecentRow& row, bool nameIsWhen) {
    namespace T = awlui::theme;
    awlui::FightRowData data;
    data.badge = row.badge.c_str();
    data.badgeColour = row.keystone > 0 ? T::keystoneColour(row.keystone)
                     : row.kind == RecentRow::Kind::Raid ? T::difficultyColour(row.tier)
                     : T::TextPrimary;
    data.name = nameIsWhen ? row.whenLabel.c_str() : row.name.c_str();
    data.nameIsWhen = nameIsWhen;
    data.source = row.sourceLabel.c_str();
    data.count = row.countText.c_str();
    data.pulls = row.pulls.data();
    data.pullCount = static_cast<int>(row.pulls.size());
    data.result = row.result.c_str();
    data.success = row.success;
    data.duration = row.duration.c_str();
    data.time = row.time.c_str();
    data.missing = row.missing;
    for (int line = 0; line < awlui::GroupMarks::LineCount; ++line) {
        data.group.colours[line] = row.group[line].data();
        data.group.counts[line] = static_cast<int>(row.group[line].size());
    }
    return data;
}

awlui::FightRowColumns RecentFights::columns(float listWidth, float windowWidth) const {
    using awlui::TextRole;
    const float s = awlui::Scale();
    awlui::FightRowColumns columns;
    columns.badge = 16.0f * s;
    for (const char* key : {"common.lfr", "badge.normal", "badge.heroic", "badge.mythic"}) {
        columns.badge = std::max(columns.badge, awlui::TextWidth(TextRole::Subheading, L(key)) + 16.0f * s);
    }
    columns.badge = std::max(columns.badge, awlui::TextWidth(TextRole::Subheading, "+88") + 16.0f * s);
    columns.count = awlui::TextWidth(TextRole::Number, "888");
    columns.strip = (windowWidth / s >= 1440.0f ? 248.0f : (listWidth / s >= 760.0f ? 160.0f : 120.0f)) * s;
    columns.duration = windowWidth / s >= 760.0f ? 48.0f * s : 0.0f;
    float result = 0.0f;
    for (const char* key : {"home.kill", "home.wipe", "home.completed", "home.abandoned"}) {
        result = std::max(result, awlui::TextWidth(TextRole::Body, L(key)));
    }
    columns.result = listWidth / s >= 760.0f ? result : 0.0f;
    columns.time = std::max(awlui::TextWidth(TextRole::Number, "88:88 PM"), awlui::TextWidth(TextRole::Number, "88/88"));
    if (widestDamage_ + widestSupport_ > 0) {
        columns.groupSmall = listWidth / s < 760.0f;
        columns.groupLeft = awlui::ColourMarksWidth(widestSupport_, columns.groupSmall);
        columns.group = columns.groupLeft + awlui::GroupMarksGap() +
                        awlui::ColourMarksWidth(std::max(widestDamage_, 1), columns.groupSmall);
    }
    return columns;
}

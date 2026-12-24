#pragma once

#include "AwlUI/FightRow.h"
#include "Core/SeasonEncounters.h"
#include "UI/GroupRoster.h"
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

struct IndexedSource;

// How a pull ended, as its text key: a key is completed or abandoned, a boss
// is a kill or a wipe
inline const char* pullResultKey(bool keystone, bool success) {
    if (keystone) return success ? "home.completed" : "home.abandoned";
    return success ? "home.kill" : "home.wipe";
}

// The home page's recent fights: one row per boss or dungeon per report or
// combat log, with every pull, newest opened first and grouped by day. Built
// from the fight index when the page opens or the index or language
// changes, never per frame, so every string a row shows is formatted here.
struct RecentRow {
    enum class Source : uint8_t { Report, LocalLog };
    Source source = Source::Report;

    // What the page's filters sort by: keystones, raid bosses, and the rest
    // (dungeons without a key, delves, anything else with a boss)
    enum class Kind : uint8_t { MythicPlus, Raid, Other };   // in FightKind's order
    static constexpr int kKindCount = 3;
    Kind kind = Kind::Other;
    int8_t tier = -1;         // 0 LFR, 1 Normal, 2 Heroic, 3 Mythic; -1 for none

    std::string reportCode;   // report rows
    std::string logPath;      // log rows
    std::string name;
    int32_t encounterId = 0;
    int32_t difficulty = 0;   // WarcraftLogs numbering for reports, the game's for logs
    int32_t keystone = 0;
    uint32_t challengeMode = 0;   // log rows: a key run's dungeon

    // Parallel, oldest pull first
    std::vector<int32_t> fightIds;          // report rows
    std::vector<int32_t> pullStartMs;       // log rows: from the log's start, to find the pull again
    std::vector<int64_t> pullStartedAtMs;   // Unix epoch ms, 0 when unknown
    std::vector<awlui::PullMark> pulls;

    int bestIndex = 0;          // the last kill if there is one, else the latest pull
    int64_t openedAtMs = 0;     // when the user last opened its report or log
    int64_t lastPlayedMs = 0;   // when the last pull ended
    bool success = false;       // killed or completed
    bool metadataOnly = false;  // the best pull's events still have to be downloaded
    bool missing = false;       // a log row whose file has moved or been deleted
    GroupLines group;           // the best pull's players as class colours, by role
    int multiSpec = 0;          // of them, players seen in more than one spec
    std::vector<std::string> classes;   // the same players' classes, WarcraftLogs spelling

    std::string badge;
    std::string sourceLabel;    // "WarcraftLogs", the log's file name, or why it's missing
    std::string whenLabel;      // the day it was played ("Today", "3 days ago"), for encounter order
    std::string countText;      // the number of pulls or runs
    std::string subline;
    std::string sublineShort;
    std::string result;
    std::string duration;
    std::string time;
};

// What the list keeps; each part left at its default keeps everything
struct RecentFilter {
    int kind = -1;          // a RecentRow::Kind
    int tier = -1;          // raids, as RecentRow::tier
    int minKey = 0;         // keys at this level or higher
    int maxKey = 0;         // and at this level or lower; 0 for no limit
    int64_t sinceMs = 0;    // played at or after this, Unix epoch ms
    int datePreset = -1;    // which of the page's date choices set sinceMs, to save
    int order = 0;          // 0 by date, grouped by day; 1 by encounter, grouped by boss
    // Only these bosses and dungeons, by name; null for all
    const std::unordered_set<std::string>* names = nullptr;
    const SeasonFights* season = nullptr;   // only this season's; null for all

    bool any() const {
        return kind >= 0 || tier >= 0 || minKey > 0 || maxKey > 0 || sinceMs > 0 || names != nullptr ||
               season != nullptr;
    }
    // The bosses and dungeons it is limited to, if it is
    bool lists(const RecentRow& row) const {
        return (!names || names->count(row.name)) &&
               (!season || season->has(row.name, static_cast<uint32_t>(row.encounterId), row.challengeMode));
    }
};

// A heading in the list: a day, or under encounter order a boss or dungeon
struct RecentDay {
    std::string header;
    std::string summary;   // "33 pulls · 2 kills", "3 runs"
    std::string kind;      // encounter order: "Raid", "Dungeon" or "Other"
    int first = 0;   // index of its first row
    int count = 0;
};

class RecentFights {
public:
    // Whether a report's fight has its events cached, for the "downloads
    // first" hint; null when unknown
    using EventsCached = std::function<bool(const std::string& reportCode, int32_t fightId)>;

    // Every fight in the index the filter keeps, grouped by day or by boss
    void build(const std::vector<IndexedSource>& sources, int64_t nowMs, const EventsCached& eventsCached,
               const RecentFilter& filter = {});

    const std::vector<RecentRow>& rows() const { return rows_; }
    const std::vector<RecentDay>& days() const { return days_; }
    bool empty() const { return rows_.empty(); }

    // Rows of this kind within the date or season filter, whatever kind is
    // chosen, for the tabs' counts and to grey out filters with none
    size_t countOf(RecentRow::Kind kind) const { return counts_[static_cast<int>(kind)]; }
    size_t total() const { return counts_[0] + counts_[1] + counts_[2]; }
    // Every fight in the index, before any filter: none means a first run,
    // where a filter that lets nothing through does not
    size_t indexed() const { return indexed_; }
    // Raid rows of a tier, and the key levels seen, within the same
    size_t countOfTier(int tier) const { return tier >= 0 && tier < 4 ? tierCounts_[tier] : 0; }
    const std::vector<int>& keyLevels() const { return keyLevels_; }

    // The most tanks or healers, and the most melee or ranged, any row
    // shows, so the rows' blocks of class marks can line up
    int widestSupport() const { return widestSupport_; }
    int widestDamage() const { return widestDamage_; }

    // A row as FightRow draws it. Under a boss heading (`nameIsWhen`) the
    // name slot says when it was played. Points into `row`.
    static awlui::FightRowData rowData(const RecentRow& row, bool nameIsWhen);

    // The columns for a list `listWidth` wide in a window `windowWidth`
    // wide: they narrow with it, then drop the length, then the result word
    awlui::FightRowColumns columns(float listWidth, float windowWidth) const;

    // A time of day and a short date in the page's formats, for a pull's
    // tooltip and for measuring the time column
    static std::string clockTime(int64_t epochMs);
    static std::string shortDate(int64_t epochMs);

private:
    std::vector<RecentRow> rows_;
    std::vector<RecentDay> days_;
    size_t indexed_ = 0;
    size_t counts_[RecentRow::kKindCount] = {};
    size_t tierCounts_[4] = {};
    std::vector<int> keyLevels_;
    int widestSupport_ = 0;
    int widestDamage_ = 0;
};

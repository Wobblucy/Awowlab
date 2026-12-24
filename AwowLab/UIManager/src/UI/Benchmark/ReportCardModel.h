#pragma once

// What the compare result's tabs draw, worked out once per comparison by
// UIBenchmarkReportCard::buildModel. Private to the card's two files.

#include "UI/Benchmark/UIBenchmarkReportCard.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"

#include <string>
#include <utility>
#include <vector>

namespace benchmark_ui {

namespace T = awlui::theme;

struct UIBenchmarkReportCard::CardModel {
    uint64_t generation = ~0ull;
    int32_t lengthMs = 0;

    // Cooldowns
    struct Fewer {
        uint32_t spellId = 0;
        std::string name;
        int delta = 0;
    };
    struct Window {
        std::string number, name, youOpened, refOpened, laterBy, youDamage, refDamage, diff, diffPercent;
        ImVec4 laterColour = T::TextSecondary;
        ImVec4 diffColour = T::TextSecondary;
        std::vector<uint32_t> spellIds;
        std::vector<uint32_t> youCasts, refCasts;
        std::vector<Fewer> fewer;
        std::string buffs;
        int32_t youStartMs = -1;
        int32_t refStartMs = -1;
        uint32_t firstSpellId = 0;
        double loss = 0.0;
        std::string tip;
    };
    std::vector<Window> windows;
    std::vector<awlui::TrackSpan> youWindowSpans, refWindowSpans;
    std::vector<awlui::TrackLink> windowLinks;
    std::string youWindowsTotal, refWindowsTotal;
    int largestLoss = -1;
    struct Defensive {
        uint32_t spellId = 0;
        std::string name, youUses, refUses, youTook, refTook, diff, youTimes, refTimes;
        ImVec4 diffColour = T::TextSecondary;
    };
    std::vector<Defensive> defensives;

    // Damage
    struct DamageRow {
        uint32_t id = 0;
        bool spell = true;
        std::string name, youCasts, refCasts, you, ref, diff, tip;
        ImVec4 diffColour = T::TextSecondary;
        double delta = 0.0;
        double amount = 0.0;   // yours, for ties
        bool notReached = false;
    };
    struct DamageSection {
        const char* captionKey = nullptr;
        std::string state;
        std::vector<DamageRow> rows;
        double scale = 0.0;
        bool higherIsBetter = true;
        bool withCasts = false;
        bool icons = false;
        const char* youKey = nullptr;
        const char* refKey = nullptr;
    };
    std::vector<DamageSection> damage;
    std::string counting;

    // Over time
    std::vector<int32_t> gapTimes;
    std::vector<double> gapValues;
    double gapStep = 0.0;
    int32_t fastestFrom = -1, fastestTo = -1;
    std::string answer;
    std::string gapEnd;
    ImVec4 gapEndColour = T::TextSecondary;
    std::vector<awlui::TrackSpan> youIdle, refIdle, youMoving, refMoving;
    std::string youIdleTotal, refIdleTotal, youMovingTotal, refMovingTotal;
    std::string youMovingTip, refMovingTip;
    bool youHasPositions = false, refHasPositions = false;
    struct Gap {
        std::string at, length, where, last, next, onYou;
        uint32_t lastId = 0, nextId = 0;
        ImVec4 whereColour = T::TextSecondary;
        int32_t startMs = 0;
    };
    std::vector<Gap> gaps;
    std::string gapsTotals;
};

}  // namespace benchmark_ui

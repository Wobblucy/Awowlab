#pragma once
#include "Core/Progress/ProgressReader.h"
#include "imgui.h"
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

class SpellIconLoader;

// The Progress Report page: every pull of one raid boss from the combat logs
// on this PC, and who keeps making the same mistake. "Everyone" is the raid
// in one table, "Me" is one player against the raid. Any number opens the
// pulls behind it, and a pull opens in the replay at that moment.
// "Assignments" holds the raid's own cooldown note against the pulls.
namespace progress {

class ProgressScreen {
public:
    ProgressScreen();

    // Looks through the logs again for new pulls; the page keeps its place.
    // While it is open it does so by itself, for a raid that is still going.
    void refresh();

    // For the cooldowns' icons; without it they are names only
    void setIcons(SpellIconLoader* icons) { icons_ = icons; }

    enum class Outcome { Stay, Leave, Replay };
    Outcome render();

    // After Outcome::Replay: the log, the pull by its start in the log, and
    // the moment in the pull
    struct Pick {
        std::string log;
        int32_t pullStartMs = 0;
        int32_t atMs = 0;
    };
    const Pick& pick() const { return pick_; }

    // Names the page began to show since the last call; their Chinese,
    // Japanese or Korean glyphs are loaded between frames
    std::vector<std::string> takeNewNames() { return std::exchange(newNames_, {}); }

#if AWOWLAB_UI_CAPTURE
    // Shows this card instead of looking through logs
    void showForCapture(std::vector<Boss> bosses, std::shared_ptr<const Card> card, bool me, int player, int column);
    void showPlanForCapture(std::vector<Boss> bosses, std::shared_ptr<const Card> card, int line);
#endif

private:
    // What the side panel is about: a player and a mechanic, their early
    // deaths or a cooldown
    struct Choice {
        int player = -1;
        int mechanic = -1;           // kEarly for early deaths
        int assignment = -1;         // of the card's plan; `mechanic` says nothing then
        bool operator==(const Choice&) const = default;
    };
    static constexpr int kEarly = -2;
    static constexpr int kOwnOrder = -1;         // the report's
    static constexpr int kByPulls = 1000;
    static constexpr int kByEarly = 1001;

    void chooseBoss(uint32_t encounterId, uint32_t difficulty);
    void takeCard(std::shared_ptr<const Card> card);
    void sortPlayers();
    float renderBar(ImVec2 min, float width, const ProgressReader::State& state);
    float renderNights(ImVec2 min, float width);
    float renderFindings(ImVec2 min, float width);
    void renderEveryone(ImVec2 min, ImVec2 max);
    void renderMe(ImVec2 min, ImVec2 max);
    void renderAssignments(ImVec2 min, ImVec2 max);
    float renderPlanBar(ImVec2 min, float width);
    void renderDetails(ImVec2 min, ImVec2 max);
    void renderAssignmentDetails(ImVec2 min, float width, float bottom);
    void pasteNote();
    void renderMoments(ImVec2 min, float width, float bottom, const char* caption, const std::vector<Moment>& moments,
                       const std::vector<Miss>* how = nullptr);
    bool cell(const char* id, ImVec2 min, ImVec2 size, const std::string& text, bool standsOut, bool quiet, bool chosen,
              const Course& course);
    std::string valueText(const Mechanic& mechanic, const Cell& cell) const;

    std::unique_ptr<ProgressReader> reader_;
    std::vector<std::filesystem::path> places_;  // where logs are looked for
    std::chrono::steady_clock::time_point looked_{};      // when that last ended
    std::chrono::steady_clock::time_point lookingSince_{};
    bool wasLooking_ = false;
    std::shared_ptr<const std::vector<Boss>> bosses_ = std::make_shared<std::vector<Boss>>();
    std::shared_ptr<const Card> card_;
    uint32_t encounterId_ = 0;
    uint32_t difficulty_ = 0;
    int view_ = 0;                   // 0 everyone, 1 me, 2 assignments
    std::string noteSays_;           // what became of the last note pasted
    SpellIconLoader* icons_ = nullptr;
    std::string me_;                 // GUID of the player "Me" is about
    Choice choice_;
    int sort_ = kOwnOrder;           // a mechanic's column, or one of these
    std::vector<int> order_;         // players as listed
    Pick pick_;
    bool picked_ = false;
    // Names come in the log's language, which the fonts may lack letters of
    void wantLetters(const std::string& name) {
        if (seenNames_.insert(name).second) newNames_.push_back(name);
    }
    std::vector<std::string> newNames_;
    std::unordered_set<std::string> seenNames_;
};

}  // namespace progress

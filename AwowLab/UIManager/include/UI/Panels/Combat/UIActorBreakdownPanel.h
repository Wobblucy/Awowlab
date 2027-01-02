#pragma once
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cstdint>
#include <imgui.h>
#include "Database/CombatDatabase.h"
#include "UI/SpellGroupSettings.h"
#include "AwlUI/Components.h"

class ActorColorGenerator;
class AvoidanceDatabase;
class BreakdownRoles;
namespace awow { class ISpellIconRenderer; }

// The time of the meter that opened the breakdown. The breakdown's figures
// cover exactly this window (or a range picked inside it), so they agree
// with the meter row they came from.
struct BreakdownTime {
    int32_t fromMs = 0;            // log time
    int32_t toMs = 0;
    int32_t pullStartMs = 0;
    int32_t pullEndMs = 0;
    int32_t nowMs = 0;             // the playhead
    bool upToNow = false;          // the window follows the playhead
    std::string label;             // "Up to now", "Whole pull" or the phase
    std::string viewName;          // the meter's view, for the title
    std::vector<int32_t> phaseStartsMs;   // log time, second phase on
    bool leaveOutSpells = false;   // the meter leaves out the spells the user left out
    std::string targetGuid;        // only damage to this enemy; empty for everyone
    uint32_t targetNpcId = 0;      // and to every spawn of its kind
};

// Where the breakdown sits, and the meter row it points at
struct BreakdownPlace {
    const char* anchorKey = nullptr;   // the meter's layout key; null: on its own
    bool rowVisible = false;
    float rowMidY = 0.0f;
    float anchorLeft = 0.0f;
};

struct BreakdownSources {
    const CombatDatabase* combat = nullptr;
    const AvoidanceDatabase* avoidance = nullptr;
    std::shared_ptr<ActorColorGenerator> colorGen;
    const std::unordered_map<std::string_view, std::string_view>* guidToName = nullptr;
    const std::unordered_map<std::string, std::string>* combatGuidToName = nullptr;
    awow::ISpellIconRenderer* icons = nullptr;
    // The overlay's spell names, from the log itself; null in the replay
    const std::unordered_map<uint32_t, std::string>* spellNames = nullptr;
};

// One player's (or enemy's) figures for the meter's view and time, beside
// the meter: who, four figures, their output over the pull, and their
// spells, targets and pets as ledgers. Spells can be grouped by role.
class UIActorBreakdownPanel {
public:
    UIActorBreakdownPanel();

    void open(const std::string& actorGuid, CombatMetricType metricType);
    void close();
    bool isOpen() const { return isOpen_; }
    const std::string& actorGuid() const { return actorGuid_; }
    CombatMetricType metric() const { return metricType_; }

    // The size the window had on its last frame, (0,0) before the first;
    // the overlay grows its own window to fit it
    ImVec2 getLastMeasuredSize() const { return lastMeasuredSize_; }

    // Where By role reads the roles from; null hides the grouping
    void setRoles(BreakdownRoles* roles) { roles_ = roles; }

    void render(const BreakdownSources& sources, const BreakdownTime& time, const BreakdownPlace& place);

    // What the user asked of the replay this frame
    std::optional<int32_t> consumeSeek();
    bool consumeWholePull();

    // For the capture screens: states a user reaches by clicking
    void selectTopSpell() { selectFirstSpell_ = true; }
    void pickRange(int32_t fromMs, int32_t toMs);
    void showTab(int tab) { tab_ = tab; }
    void showByRole(bool byRole);
    // Back to how it first opens: Spells, the list, nothing picked
    void restoreDefaults();

private:
    enum Tab { TabSpells = 0, TabTargets = 1, TabPets = 2 };

    // Role groups, in the order By role shows them
    enum Group { Rotation, Cooldowns, Items, Melee, Passive, Pets, Other, GroupCount };

    struct SpellLine {
        const SpellCombatStats* stats = nullptr;
        uint32_t spellId = 0;
        // The spell its role is kept under: the cast that does this damage
        // when the log names the two differently (Frozen Orb casts 84714 and
        // hits as 84721), else itself
        uint32_t roleSpellId = 0;
        int pet = -1;              // into pets_, -1 for the player's own
        int group = Other;
        bool yours = false;        // the user changed its role
        std::string name;
        char figures[4][16] = {};
    };
    struct PetLine {
        std::string key;           // npc id or guid, for remembering it open
        std::string name;
        int64_t amount = 0;
        uint32_t hits = 0;
        uint32_t iconSpell = 0;    // its biggest spell
        char figures[4][16] = {};
    };
    struct PlainLine {
        std::string name;
        int64_t amount = 0;
        char figures[4][16] = {};
    };

    void refresh(const BreakdownSources& sources, const BreakdownTime& time);
    void buildLines(const BreakdownSources& sources);
    void buildSeries(const CombatDatabase& combatDb, const BreakdownTime& time);
    void buildSpellSeries();
    std::string spellName(uint32_t spellId, const BreakdownSources& sources) const;

    void drawHeader(const BreakdownSources& sources, const BreakdownTime& time, float width);
    void drawGraph(const BreakdownTime& time, float width, float height);
    void drawSpells(const BreakdownSources& sources, const BreakdownTime& time, ImVec2 min, ImVec2 max);
    void drawSpellLine(const SpellLine& line, int index, const BreakdownSources& sources, float width, float indent);
    void drawHitTable(const SpellCombatStats& spell, float width);
    void drawPlainList(const std::vector<PlainLine>& lines, const char* nameLabel, ImVec2 min, ImVec2 max);
    void drawSpellMenu(const BreakdownSources& sources);
    bool drawEmpty(const BreakdownTime& time, ImVec2 min, ImVec2 max);

    bool isOpen_ = false;
    ImVec2 lastMeasuredSize_ = ImVec2(0, 0);
    BreakdownRoles* roles_ = nullptr;

    std::string actorGuid_;
    CombatMetricType metricType_ = CombatMetricType::DamageDealt;
    uint16_t specId_ = 0;
    std::string name_;             // without the realm
    ImVec4 graphColour_ = ImVec4(1, 1, 1, 1);   // their class colour
    std::unordered_set<uint32_t> castSpells_;

    // What the figures were built for
    ActorCombatStats stats_;
    std::vector<SpellCombatStats> leftOut_;
    int32_t builtFrom_ = 0;
    int32_t builtTo_ = -1;
    double lastRefresh_ = -1.0;
    bool dirty_ = true;
    uint32_t durationMs_ = 1;
    std::string timeKey_;          // the meter's time when built; a change clears the range
    std::string targetKey_;        // the one enemy the figures were built for
    ActorMap targetRecords_;       // behind targetFigures_
    CombatDatabase targetFigures_;

    // The figures, formatted when they are built
    std::vector<SpellLine> spells_;
    std::vector<PetLine> pets_;
    std::vector<PlainLine> targets_;
    std::vector<PlainLine> petTotals_;
    double groupAmounts_[GroupCount] = {};
    int64_t topSpellAmount_ = 1;       // sets the length of every share bar
    awlui::FigureColumn spellColumns_[4];   // laid out once a frame
    int groupCounts_[GroupCount] = {};
    char statValues_[4][24] = {};
    char headerSpan_[32] = {};

    // The graph: per second, in 2 s steps from the pull's start
    std::vector<DamageTimeBucket> series_;
    std::vector<float> playerSeries_;
    std::vector<float> spellSeries_;
    int32_t seriesStartMs_ = 0;    // the log time the graph's first step starts at
    float playerPeak_ = 0.0f;
    char peakText_[16] = {};

    // What the user picked
    int tab_ = TabSpells;
    bool byRole_ = false;
    uint32_t selectedSpell_ = 0;
    int selectedPet_ = -2;         // -1 own spell, >= 0 a pet's, -2 none
    bool selectFirstSpell_ = false;
    int32_t rangeFrom_ = -1;       // log time, -1 for none
    int32_t rangeTo_ = -1;
    std::unordered_set<std::string> openPets_;          // List: pets shown open
    std::unordered_set<std::string> closedPetGroups_;   // By role: pet groups shut
    bool closedGroups_[GroupCount] = {};
    bool leftOutOpen_ = false;
    int hoveredShare_ = -1;

    // The spell whose menu is open
    uint32_t menuSpell_ = 0;
    uint32_t menuRoleSpell_ = 0;
    int menuPet_ = -1;
    std::string menuSpellName_;

    std::optional<int32_t> seek_;
    bool wholePull_ = false;

    spell_grouping::SpellGroupSettings leaveOut_;
};

#pragma once
#include "Core/Plan/PlanFight.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// What the planner's page shows of a plan besides the map: the rows under it, who does what, and one player's part.
// Worked out once for each version of the plan, which has to outlive it.
namespace fight_plan {

enum class Role : uint8_t { Tank, Healer, Melee, Ranged };
Role roleOf(uint16_t spec);

// The groups every plan has, as they are shown: "everyone" is Everyone. Others get a capital letter.
std::string groupTitle(const std::string& name);

struct SheetCast {
    const Cast* cast = nullptr;
    std::string name;
    std::string title;               // the same with its number, when the spell is cast more than once: "Beam 3"
    double begins = 0;
    double lands = 0;
    double ends = 0;                 // when it is no longer drawn
    std::vector<size_t> people;      // players it is aimed at
};

struct SheetFrame {
    size_t move = 0;                 // of FightPlan::moves
    double at = 0;                   // the moment somebody chose
    Walk walk;
    std::optional<double> until;
    std::vector<size_t> people;      // players
};

// Everything one group, one player, one enemy or the same job of each of a spell's casts is told to do
struct SheetRow {
    std::string name;
    bool under = false;              // a player, under their role
    std::vector<SheetFrame> frames;  // by time
};

struct SheetJob {
    const Job* job = nullptr;
    int number = 0;                  // 1 and up when a spell brings several of a kind at once; 0: not shown
    std::vector<size_t> people;      // players who have it, or an example for a job the game gives out
    std::string enemy;               // or the enemy that has it, by its name
    bool placed = false;             // a key frame says where
    bool twoPlaces = false;          // one of them has to be somewhere else at the same time:
    size_t clashPlayer = 0;          // who,
    size_t clashJob = 0;             // and for which job
    std::optional<size_t> tooSoon;   // the job one of them did too short a while before this one, see Job::rest:
    size_t tiredPlayer = 0;          // who
};

// Casts of one spell that begin together, and what they need done
struct SheetTurn {
    double begins = 0;
    double lands = 0;
    std::vector<size_t> jobs;        // of PlanSheet::jobs, those of a kind next to each other
};

struct SheetAbility {
    uint32_t spell = 0;
    std::string name;
    std::vector<SheetTurn> turns;
};

// One thing to plan: something the boss casts with all that is done about it, or people who only move
class PlanSheet;

struct Step {
    enum class State : uint8_t {
        Open,                        // a job nobody has or that has no spot, or nothing was said about the cast yet
        Rough,                       // it is all there, but some of it comes from a log and nobody has looked at it
        Done,
        Ignored                      // nobody has to do anything
    };
    std::string id;                  // the first cast's, or one made from the first key frame
    std::vector<size_t> casts;       // of PlanSheet::casts, of one spell and at the same time; none: they only move
    double at = 0;
    std::vector<std::vector<size_t>> jobs;   // of PlanSheet::jobs, those of a kind together
    std::vector<size_t> moves;       // of FightPlan::moves, for people without a job
    State state = State::Open;
    bool late = false;               // somebody can't be there in time
};
bool hasSpot(Does does);             // the plan says where whoever has it goes
const std::string& noteOf(const FightPlan& plan, const PlanSheet& sheet, const Step& step);

struct Picked;

// The players of a group from a moment on
struct SheetGroup {
    std::string id;                  // as Move::who has it
    std::string name;                // as it is shown
    double from = 0;
    std::vector<size_t> people;
};

// One of the things a player does
struct Part {
    double at = 0;                   // when they have to be there
    double from = 0;
    double until = 0;
    std::string what;
};

class PlanSheet {
public:
    // `groups`: what to show for some of the plan's own groups instead of their names
    PlanSheet(const FightPlan& plan, const PlannedFight& fight, std::map<std::string, std::string> groups = {});

    const std::vector<SheetCast>& casts() const { return casts_; }          // by time
    const std::vector<SheetRow>& rows() const { return rows_; }
    const std::vector<SheetJob>& jobs() const { return jobs_; }             // in the plan's order
    // Which of a spell's times this cast is, if anybody does something for it
    std::optional<size_t> turnOf(const SheetAbility& ability, const std::string& cast) const;
    const std::vector<SheetAbility>& abilities() const { return abilities_; }   // those that need somebody, by time
    const std::vector<Step>& steps() const { return steps_; }               // by time
    // The one that what is picked belongs to
    std::optional<size_t> stepOf(const Picked& picked, double seconds) const;
    const std::vector<SheetGroup>& groups() const { return groups_; }       // the plan's own, by name and time
    const std::vector<double>& stops() const { return stops_; }             // when each key frame's people are there
    const SheetFrame& frame(size_t move) const;                             // of FightPlan::moves
    // Which stage of the plan it is, 0 before the first
    size_t stageAt(double seconds) const;

    // Whether a job matters at the moment: its cast is there, or its key frame is about to be or still counts
    bool jobOn(size_t job, double seconds) const;
    // Where the plan wants whoever gets the job: somebody's place and the way from it
    Place placeOf(size_t job, double seconds) const;
    // Players who are away from their group for something, such as a job, right now
    std::vector<size_t> busy(double seconds) const;
    // The other jobs a player has while this one is to be done
    std::vector<size_t> alsoHas(size_t player, size_t job) const;
    // The key frame a unit follows at that moment, of FightPlan::moves; none while they rest
    std::optional<size_t> doing(std::string_view id, double seconds) const;
    // Whether a player does what FightPlan::between says then
    bool rests(std::string_view id, double seconds) const;
    const std::vector<std::pair<double, double>>& restsOf(std::string_view id) const;    // from when until when, by time

    // What one player does, by time
    std::vector<Part> partsOf(size_t player) const;

    // Where a unit is, by its id in the plan
    Spot whereIs(const std::string& id, double seconds) const;
    Spot where(const Place& place, double seconds) const;
    // What a cast is aimed at: whoever has the job, or the place of one that nobody has
    struct Aimed {
        Spot at;
        std::optional<size_t> player;
    };
    Aimed aimedAt(const Place& target, double seconds) const;
    // Whether it is there at all: not dead, not gone, not still to come
    bool isThere(const std::string& id, double seconds) const;
    // Everywhere somebody goes in the room the fight is in then, from the south-west to the north-east
    std::pair<Spot, Spot> ground(double seconds) const;
    uint16_t roomAt(double seconds) const;

    // How it is called on the page
    std::string groupName(const std::string& name) const;
    const std::string& groupSays(const std::string& name) const;     // the same as somebody typed it
    std::string titleOf(const std::vector<std::string>& who) const;
    // What the jobs of a kind are called among those of a cast: "Bait", or "Gold crystal"
    std::string kindTitle(size_t job) const;
    // The jobs of this kind that the spell brings, whenever it is cast
    std::vector<size_t> alike(size_t job) const;

private:
    struct JobFrame {
        double at;
        std::optional<double> until;
        const Move* move;
    };

    std::vector<size_t> playersOf(const std::vector<std::string>& ids) const;
    void readTracks(const PlannedFight& fight);
    void addCasts();
    void addJobs();
    void addRows(const PlannedFight& fight);
    void addGroups();
    void addSteps();
    void findTwoPlaces();
    void findTooSoon();
    const JobFrame* frameOf(size_t job, double seconds) const;
    std::string jobTitle(size_t job) const;
    std::string titleIn(size_t job, const std::string& cast) const;
    bool hasOwnName(size_t job) const;
    std::string whichOf(size_t job) const;
    std::string rowTitle(size_t job) const;

    const FightPlan& plan_;
    std::map<std::string, std::string> says_;
    PlanLookup lookup_;
    std::map<std::string, std::vector<Told>, std::less<>> told_;
    std::map<std::string, std::vector<std::pair<double, double>>, std::less<>> rests_;
    std::unordered_map<std::string_view, size_t> players_;   // by id
    std::unordered_map<std::string, std::vector<std::pair<double, Spot>>> tracks_;   // where everybody goes, by id
    std::vector<SheetCast> casts_;
    std::vector<SheetRow> rows_;
    std::vector<std::pair<size_t, size_t>> frames_;          // the row and the place in it, of each key frame
    std::vector<SheetJob> jobs_;
    std::vector<std::vector<JobFrame>> jobFrames_;           // the key frames for each job, by time
    std::vector<std::pair<double, double>> jobSpans_;        // when each keeps whoever has it busy
    std::vector<SheetAbility> abilities_;
    std::vector<Step> steps_;
    std::vector<SheetGroup> groups_;
    std::vector<double> stops_;
};

// The stop after (`way` 1) or before (-1) a moment, starting over at the ends; none when there are no stops
std::optional<double> hopTo(const std::vector<double>& stops, double seconds, int way);

// Rows for things that take up some length, so that none lies over another: the first free one for each, `most` at
// the most. `spans` are in the order they begin.
std::vector<int> stacked(const std::vector<std::pair<float, float>>& spans, float gap, int most);

}  // namespace fight_plan

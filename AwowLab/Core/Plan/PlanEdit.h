#pragma once
#include "Core/Plan/PlanSheet.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Changing a plan, as somebody does on the planner's page. Each of these works on a copy of a plan: PlanDesk takes the
// result when it is one the app can read, and can take it back. A sheet given along is the one of the plan before the
// change; places in its lists still hold, for these only add to the end until they say otherwise.
namespace fight_plan {

using Names = std::vector<std::string>;      // as in Move::who

// What somebody clicked on
struct Picked {
    enum class Kind : uint8_t { Nothing, People, Cast, Death, Marker };
    Kind kind = Kind::Nothing;
    Names who;                               // people as in Move::who, the cast's id, whose death, or which of FightPlan::markers

    bool operator==(const Picked&) const = default;
    explicit operator bool() const { return kind != Kind::Nothing; }
    static Picked people(Names who) { return {Kind::People, std::move(who)}; }
    static Picked cast(std::string id) { return {Kind::Cast, {std::move(id)}}; }
    static Picked death(std::string who) { return {Kind::Death, {std::move(who)}}; }
    static Picked marker(size_t index) { return {Kind::Marker, {std::to_string(index)}}; }
    size_t markerIndex() const { return kind == Kind::Marker ? std::stoul(who.front()) : SIZE_MAX; }
};

double tenth(double value);                  // seconds and yards are kept in tenths

// However a change left it: everything lies inside the fight, which gets longer when something goes past its end, and
// ends after it begins
void tidy(FightPlan& plan);
// Casts get the names that whatever is tied to them needs
void nameCasts(FightPlan& plan);

// ---- Who ------------------------------------------------------------------------------------------------------------

const Player* playerCalled(const FightPlan& plan, std::string_view id);
const Enemy* enemyCalled(const FightPlan& plan, std::string_view id);
const Cast* castCalled(const FightPlan& plan, std::string_view id);
const Job* jobCalled(const FightPlan& plan, std::string_view id);
std::string roleGroup(const FightPlan& plan, const std::string& player);     // tanks, healers, melee or ranged
Names groupsOf(const FightPlan& plan);       // the plan's own, each once, by name
bool sameNames(Names a, Names b);            // in any order
bool isAlone(const FightPlan& plan, const Names& who);   // one player by name
bool isLoose(const Names& who);              // several names, not a group with one of its own
const Job* onlyJob(const FightPlan& plan, const Names& who);

// The group that is just these people, or else them
Names asGroup(const FightPlan& plan, Names ids, double t);
// Clicking somebody picks whoever they move with at that moment
Names whoMovesWith(const FightPlan& plan, const PlanSheet& sheet, const std::string& id, double t);
// Just the one that was clicked: them, or the job they are only there for
Names justThis(const FightPlan& plan, const PlanSheet& sheet, const std::string& id, double t);
// And clicked again, whoever is around them: those they move with, or else their role. Themselves when there is nobody.
Names groupAround(const FightPlan& plan, const PlanSheet& sheet, const std::string& id, double t);
// The key frame of these people that the moment lies on: while they walk there, and until it is over
std::optional<size_t> frameAt(const FightPlan& plan, const PlanSheet& sheet, const Names& who, double t);
// Those of a key frame's people who are away for another one when it is due, and which
std::vector<std::pair<std::string, size_t>> heldElsewhere(const FightPlan& plan, const PlanSheet& sheet, size_t frame);

// ---- Key frames -----------------------------------------------------------------------------------------------------

double usualSpread(size_t people);           // seconds they take to trickle in
double shapeSize(Shape shape, size_t people);   // yards, when they are put in it

// Their key frame at this moment, or a new one that has them stay as they are
size_t frameFor(FightPlan& plan, const PlanSheet& sheet, const Names& who, double t);
void moveBy(Move& move, Spot by);
void setShape(Move& move, Shape shape, size_t people);
void turnBy(Move& move, size_t people, double degrees);      // clockwise, around their middle
// The moment of a key frame. When its people go back moves along.
void setMoveTime(FightPlan& plan, size_t frame, Moment at);
// "There by" or "sets off at", without them walking at another time
void setThereBy(const PlanSheet& sheet, FightPlan& plan, size_t frame, bool thereBy);
void setBack(FightPlan& plan, size_t frame, std::optional<double> after);   // seconds after its moment; none: they stay there
void removeMove(FightPlan& plan, size_t frame);
// An enemy that has no key frame stands somewhere
void standAt(FightPlan& plan, const std::string& enemy, Spot spot);
void looksLike(FightPlan& plan, const std::string& id, uint32_t body, double t);   // an enemy, from then on

// The same moment, counted from the start of the fight or from a cast
Moment freeMoment(const FightPlan& plan, const Moment& moment);
Moment tiedTo(const FightPlan& plan, const Moment& moment, const std::string& cast);
Moment atSeconds(const FightPlan& plan, const Moment& moment, double seconds);   // another time, still tied to the same
bool waitsFor(const FightPlan& plan, const Moment& moment, std::string_view cast);   // directly or through others

void setDeath(FightPlan& plan, const std::string& player, double t);
void removeDeath(FightPlan& plan, const std::string& player);

// ---- World markers --------------------------------------------------------------------------------------------------

std::vector<size_t> markersAt(const FightPlan& plan, double t);      // of FightPlan::markers, those on the floor then
std::optional<size_t> markerAt(const FightPlan& plan, WorldMarker::Is is, double t);
// There whenever the fight is in this room. One that is there already is put here instead. Which one it is.
size_t putMarker(FightPlan& plan, WorldMarker::Is is, Spot spot, double t);
// It is where it was until now, and here from now on
size_t moveMarkerFrom(FightPlan& plan, size_t marker, Spot spot, double t);

// ---- Groups and stages ----------------------------------------------------------------------------------------------

// Whether a group can have this name
bool nameIsFree(const FightPlan& plan, const std::string& name);
// These people are this group, from the stage at that moment on
void setGroup(FightPlan& plan, const std::string& name, Names people, double t);
// The groups for the two sides of a raid that splits up
inline constexpr const char* kSides[] = {"left", "right"};
// Half of the healers, the melee and the ranged on each, unless both have people already; tanks stay with the boss
void splitSides(FightPlan& plan, double t);
// With a tank each, for two bosses: whoever is on a side stays there, and it goes for the stage at `t`
void splitWithTanks(FightPlan& plan, double t);
// Somebody comes into a group or leaves it, from the stage at that moment on. Of the two sides everybody has one.
void putInGroup(FightPlan& plan, const std::string& group, const std::string& player, bool in, double t);
// These two change places: each does from now on what the other had to do
void swapPeople(FightPlan& plan, const std::string& one, const std::string& other);
void renameGroup(FightPlan& plan, const std::string& was, const std::string& now);
int stageOf(const FightPlan& plan, double t);   // -1 before the first
// Another stage from here on. `first` names the one before it when there are none yet.
void addStage(FightPlan& plan, const std::string& name, const std::string& first, double t);
// Where it is fought then: the room, and the game's map
std::pair<uint16_t, uint16_t> roomAt(const FightPlan& plan, double t);
void removeStage(FightPlan& plan, size_t stage);   // not the first
// It begins then, and all that follows comes that much earlier or later. What the stage before it doesn't get to any more
// goes. Not the first.
void moveStage(FightPlan& plan, size_t stage, double to);
// How long the fight is; never shorter than what is planned in it
void setLength(FightPlan& plan, double seconds);

// ---- Casts and their jobs -------------------------------------------------------------------------------------------

// What is tied to the cast goes along, and so do the key frames of its jobs
void moveCast(FightPlan& plan, const std::string& cast, Moment at);
void setCastSeconds(FightPlan& plan, const std::string& cast, double seconds);
// The cast goes, with its jobs, their key frames, and the copy of the boss that was there for it. What was tied to it
// keeps its time.
void removeCast(FightPlan& plan, const std::string& cast);

void castBy(FightPlan& plan, const std::string& cast, const std::string& enemy);
void castByCopy(FightPlan& plan, const std::string& cast, Spot at);   // of the boss, there while it casts
void aimAtPlayer(FightPlan& plan, const std::string& cast, const std::string& player);   // who gets its first job
void aimAtFloor(FightPlan& plan, const std::string& cast, Spot spot);   // nobody is needed
void aimAtNobody(FightPlan& plan, const std::string& cast);

std::string addJob(FightPlan& plan, const std::string& cast, Job job, Names who);   // and aims at it when it goes at people; its id
// One more of what a cast can bring, as those of the kind that it has. The boss and everyone are needed only once.
std::string addSlot(FightPlan& plan, const std::string& cast, Does does);
Names alwaysFor(const Cast& cast, Does does);  // who has such a job without anybody saying so
bool atPeople(Does does);                    // the cast goes at whoever has such a job
bool canBecome(Does was, Does now);
// It and all like it, whenever the spell is cast, are of another kind, and their key frames are due when that is
void setDoes(FightPlan& plan, const PlanSheet& sheet, const std::string& job, Does does);
void renameAlike(FightPlan& plan, const PlanSheet& sheet, const std::string& job, const std::string& name);
Moment dueFor(const FightPlan& plan, const Job& job);   // when whoever has it has to be there
void removeJob(FightPlan& plan, const std::string& job);
void giveJob(FightPlan& plan, const std::string& job, Names who);   // nobody: nobody yet
// Somebody named could be kept from it
bool hasStandIns(const Job& job);
// Steps in after those who do already, or no longer
void standIn(FightPlan& plan, const std::string& job, const std::string& player);
void giveToWhoever(FightPlan& plan, const std::string& job, Names pool);   // the game picks one of them
void showWithAnother(FightPlan& plan, const std::string& job);
// Whoever was picked for a job by itself, and not by the planner, since `was` is somebody the caster can reach: with the
// raid in two rooms, the boss of one doesn't pick from the other. `sheet` is that of `was`.
void pickWithinReach(FightPlan& plan, const FightPlan& was, const PlanSheet& sheet);

// The first `turns` times a spell is cast say who does it the other times too, in turns
// and with `spots`, where
void fillIn(FightPlan& plan, const PlanSheet& sheet, uint32_t spell, size_t turns, bool spots);
// Or the other times are like this cast, `later`: only those after it
void fillLike(FightPlan& plan, const PlanSheet& sheet, const std::string& cast, bool later, bool spots);
// The casts a stage has in common with another: each spell's first with its first, and so on
std::vector<std::pair<size_t, size_t>> inBoth(const FightPlan& plan, size_t stage, size_t like);   // of FightPlan::casts
// A stage that comes again: whoever does what in `like`, and where, goes for the casts it has in common with that, and
// the groups are the people they are there
void sameAs(FightPlan& plan, size_t stage, size_t like);
void showWithOthers(FightPlan& plan, const PlanSheet& sheet, uint32_t spell);

// ---- One step of the plan, see Step ---------------------------------------------------------------------------------

void ignoreCast(FightPlan& plan, const std::string& cast, bool ignored, bool everyTime);
void setNote(FightPlan& plan, const PlanSheet& sheet, const Step& step, std::string note);
const Cast* lastTime(const FightPlan& plan, const std::string& cast);   // the one of the same spell before it
// Who does what for this cast, and where, is what it was the last time; it gets the jobs it doesn't have
void asLastTime(FightPlan& plan, const std::string& cast);
std::string oneMore(FightPlan& plan, const std::string& job);   // like this one; its id
void lookedAt(FightPlan& plan, const PlanSheet& sheet, const Step& step);   // nothing in it is rough any more
void lookedAtAll(FightPlan& plan, const PlanSheet& sheet, uint32_t spell = 0);   // nor in any step, or in those of a spell
// These people are there at that moment, or for their job. Whoever has something to do between key frames goes back to
// that once the cast they were sent there for is over.
void sendTo(FightPlan& plan, const PlanSheet& sheet, const Names& who, const Moment& at, Spot spot);
void sendTogether(FightPlan& plan, const PlanSheet& sheet, const Names& jobs, Spot spot);   // stacked, each with a key frame of their own

// An assignment: these jobs, when they are all of one cast; else none
Names assignment(const FightPlan& plan, const Names& who);
// Where its people are to be, on average
Spot middleOf(const FightPlan& plan, const PlanSheet& sheet, const Names& jobs);
// All of it somewhere else, turned clockwise around its middle
void moveAssignment(FightPlan& plan, const PlanSheet& sheet, const Names& jobs, Spot by, double degrees);
// It goes to as many as had it the last time, who didn't have it then, have had it the least and have nothing else to do.
// Without a spot of its own it is where it was the last time.
void giveToFree(FightPlan& plan, const PlanSheet& sheet, const Names& jobs);

// ---- Again ----------------------------------------------------------------------------------------------------------

// A key frame, or a cast with its jobs, to put somewhere else
struct Clip {
    std::optional<Move> move;
    double lasts = 0;                        // seconds until it is over
    std::optional<Cast> cast;
    std::vector<Job> jobs;
    Groups assigned;
    std::optional<Enemy> copy;               // of the boss, that casts it
    std::vector<Enemy> adds;                 // that come with it
    Names picked;                            // of its jobs, what is put on another cast,
    std::vector<Move> moves;                 // with their key frames, whose moments are seconds after the cast begins
};
std::optional<Clip> copyOf(const FightPlan& plan, const PlanSheet& sheet, const Picked& picked, double t);
// The cast a clip's assignments go to: the one that is picked, or the one at that moment, when it is the same spell; else none
std::string castFor(const FightPlan& plan, const Clip& clip, const Picked& picked, double t);
// To that cast, or else as another cast
Picked paste(FightPlan& plan, const PlanSheet& sheet, const Clip& clip, double t, const Picked& onto = {});
// Its jobs to this cast, each to the one of that kind that is there already, or as a new one; which they are now
Names pasteJobs(FightPlan& plan, const Clip& clip, const std::string& cast);

struct Stretch {
    double from = 0;
    double to = 0;
    double every = 0;                        // seconds from one time to the next
    int times = 1;
};
struct InStretch {
    std::vector<size_t> casts;               // of FightPlan::casts, by time
    std::vector<size_t> moves;               // of FightPlan::moves
    std::vector<Move> home;                  // back to where these people were when it began
};
InStretch inStretch(const FightPlan& plan, const PlanSheet& sheet, double from, double to);
// All of it again, with jobs, copies of the boss and debuffs of its own, and with its stages
void repeat(FightPlan& plan, const PlanSheet& sheet, const Stretch& stretch);

}  // namespace fight_plan

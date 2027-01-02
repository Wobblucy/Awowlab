#pragma once
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// A fight somebody plotted: who is in it, where each group stands and when, what the boss casts and at whom. Kept as
// JSON in an .awplan file, which holds no game art, so it can be handed around. PlanFight.h turns one into a pull the
// replay plays.
namespace fight_plan {

// Yards from the middle of the arena
struct Spot {
    double east = 0;
    double north = 0;

    bool operator==(const Spot&) const = default;
};

// Seconds into the fight, or seconds after a cast of the plan begins (before it, when negative), so everything tied to
// a cast moves along when the cast does
struct Moment {
    std::string cast;                // empty: from the start of the fight
    double seconds = 0;

    bool operator==(const Moment&) const = default;
};

// A place on the floor, or a unit to stay with, `spot` being the way from it
struct Place {
    std::string unit;                // empty: `spot` is the place
    Spot spot;

    bool operator==(const Place&) const = default;
};

enum class Shape : uint8_t { Stack, Spread, Line, Ring };

constexpr size_t kLongestNote = 240;     // bytes
// As much of a note as a file may have, without half a letter at its end
std::string cutNote(std::string note);
constexpr double kLongestFight = 3600;   // seconds

struct Player {
    std::string id;
    std::string name;
    uint16_t spec = 0;

    bool operator==(const Player&) const = default;
};

// What an enemy looks like from a moment on
struct EnemyBody {
    Moment from;
    uint32_t body = 0;               // the game's number for how a creature looks
    double size = 1;                 // times its size in the game

    bool operator==(const EnemyBody&) const = default;
};

struct Enemy {
    std::string id;
    std::string name;
    uint32_t npc = 0;                // the game's number for it, which finds its model
    bool boss = false;
    bool friendly = false;           // fights on the raid's side
    Spot at;
    Moment from;
    std::optional<Moment> until;     // when it dies or leaves
    std::vector<std::pair<Moment, double>> health;   // percent, in a straight line from one to the next
    std::vector<EnemyBody> bodies;   // by time; before the first, and with none, as its `npc` looks

    bool operator==(const Enemy&) const = default;
};

// How many may stand together when something lands, see PlanCrowds.h
struct Crowd {
    struct Size {
        uint32_t fewest = 1;
        uint32_t most = 1;           // 0: any number above

        bool operator==(const Size&) const = default;
    };
    std::vector<Size> sizes;         // any of these will do; none: it doesn't matter
    double within = 6;               // yards: who is this close to somebody stands with them, and with whoever they stand with

    bool operator==(const Crowd&) const = default;
};

struct Cast {
    std::string id;                  // what moments call it; may be empty
    std::string by;
    uint32_t spell = 0;
    std::string name;
    Moment at;                       // when it begins
    double seconds = 0;              // how long the cast takes
    std::vector<Place> targets;      // players, enemies, jobs and spots; most casts have one
    double shows = 0;                // seconds it is drawn for once cast; 0: not drawn
    bool fromCaster = false;         // drawn from the caster towards the target, as a beam or a cone, not on the target
    double radius = 0;               // yards, for whoever has no art for it
    // Several targets: to each of them, from the first to the second and on through them all, or in the middle between them
    enum class Goes : uint8_t { Each, Chain, Middle };
    Goes goes = Goes::Each;
    // Who it hits, besides those it is aimed at: whoever is in it, or whoever isn't. Not said means nothing for a circle.
    enum class Hits : uint8_t { NotSaid, Inside, Outside };
    Hits hits = Hits::NotSaid;
    std::vector<std::string> spares; // names as in Move::who that it doesn't hit, or who are meant to be there
    std::optional<Spot> drifts;      // on the floor: where it has moved to by the time it is over
    double width = 0;                // yards, of the line it goes in; 0: it isn't one. It goes from the caster through each
                                     // target, see PlanAreas.h,
    double arc = 0;                  // degrees, of the cone it goes in instead of a line; `length`, `turns` and `rays` are as for one
    double length = 0;               // so many yards; 0: through the whole room
    std::vector<double> turns;       // or it goes both ways across the targets, degrees clockwise from north: the first
                                     // target's, the second's, and so on, then over again
    uint32_t rays = 0;               // so many lines out of each target, or the caster when there is none, evenly around;
                                     // `turns` has where the first one goes, `width` and `length` are of one
    double spins = 0;                // degrees that its lines have turned by when it is over, clockwise
    Crowd crowd;                     // how everybody has to stand when it lands
    uint32_t nth = 0;                // which of the spell's casts in its stage it is, to find it in a pull; 0: not said
    bool ignored = false;            // whoever made the plan wants nobody to do anything for it
    std::string note;                // what they have to say about it

    bool goesOut() const { return width > 0 || arc > 0; }   // a line or a cone, not a circle
    bool atCaster() const { return fromCaster || targets.empty(); }     // where its art is
    bool operator==(const Cast&) const = default;
};

// What a cast brings: a debuff on somebody, who are where they want it by the time it goes off; a spot to stand on before
// the cast begins, for it to go there; a spot to be hit on when it lands; where the boss is held for it, where an add
// that comes with it is held, where everyone stands when it lands, a knock that throws everyone away, and who stops it. The linked ones of a cast have lines between them,
// each to the next and the last to the first, that mustn't cross, see PlanLinks.h.
enum class Does : uint8_t { Other, Debuff, Bait, Soak, Linked, Boss, Add, Everyone, Knock, Kick };
// A cast has one of these at the most
constexpr bool isOnce(Does does) { return does == Does::Boss || does == Does::Everyone || does == Does::Knock; }

// Somebody a cast needs, whoever that will be: the plan says where the job goes, FightPlan::assigned who has it. Its id
// can be used wherever a group's can, and be what a cast is aimed at. Several of a kind are counted: soak 1, soak 2.
struct Job {
    std::string id;
    Does does = Does::Other;
    std::string name;                // what tells it from the cast's other jobs, such as "left"; may be empty
    std::string cast;                // Cast::id
    std::vector<std::string> whoever;   // the game picks one of these, `assigned` has an example; empty: it is given out
    std::vector<std::string> instead;   // who steps in, first to last, for one of them who is dead or has something the game gave out
    uint32_t debuff = 0;             // tells who had it in a pull; 0: not said
    double lasts = 0;                // how long they have it before it goes off; 0: not said
    double rest = 0;                 // seconds before the same player can do this again; 0: right away
    Crowd crowd;                     // of a debuff: with how many they have to be when it goes off

    bool operator==(const Job&) const = default;
};

// A debuff or buff on somebody
struct Mark {
    std::vector<std::string> on;     // names as in Move::who
    uint32_t spell = 0;
    std::string name;
    std::string by;                  // empty: the first boss
    Moment at;
    double seconds = 0;
    bool buff = false;
    bool shows = false;              // drawn on them while they have it
    double radius = 0;

    bool operator==(const Mark&) const = default;
};

// Key frame: from `at` on, these people make their way there and stay, until the next one that names them. One with an
// end is an exception: up to then it counts before the ones without. When it is over they stay where it left them, unless
// a later one has sent them elsewhere by then or this one says that they go back.
struct Move {
    std::vector<std::string> who;    // players, enemies and groups
    Moment at;
    bool thereBy = false;            // `at` is when the last of them is there, not when they set off
    std::optional<Moment> until;
    bool back = false;               // once it is over, to where they would be without it
    Place to;
    Shape shape = Shape::Stack;
    double size = 0;                 // yards: how far out a stack, spread or ring goes, how long a line is
    double turn = 0;                 // degrees, clockwise from north, for a line or a ring
    std::vector<Spot> places;        // each one's own way from `to`, before any shape: as somebody arranged them
    double speed = 7;                // yards a second
    double spread = 0;               // seconds from the first of them to the last: nobody marches in step
    uint32_t number = 0;             // who comes first is made from this, so other key frames can come and go
    double thrown = 0;               // yards: nobody walks, everybody is knocked this far away from `to`, wherever they
                                     // stand, and lands at `until`. The shape and the speed mean nothing then.
    double close = 0;                // yards within which somebody counts as there in a pull; 0: not said
    bool rough = false;              // from a pull somebody had, and nobody has looked at it yet
    std::string note;                // as a cast's

    bool operator==(const Move&) const = default;
};

struct Death {
    std::string who;
    Moment at;
    std::optional<Moment> back;      // battle res

    bool operator==(const Death&) const = default;
};

// One of the raid's markers on the floor of one of the boss's rooms, and there whenever the fight is. The game has one of each,
// so the same one put down later takes its place.
struct WorldMarker {
    enum class Is : uint8_t { Star, Circle, Diamond, Triangle, Moon, Square, Cross, Skull };   // as on the game's marker bar
    static constexpr size_t kKinds = 8;
    Is is = Is::Star;
    Spot spot;
    uint16_t room = 1;               // as in FightStage
    Moment at;                       // from the start: as soon as the fight is there
    std::optional<Moment> until;

    bool operator==(const WorldMarker&) const = default;
};

using Groups = std::map<std::string, std::vector<std::string>>;

// Whom a role follows whenever nothing else has it somewhere, so that nobody has to be moved each time the boss is. A key
// frame without an end counts until the one they follow leaves the place it had then.
struct Between {
    enum class Is : uint8_t {
        Front,                       // holds the boss, turned away from the ranged
        Behind,                      // stacked at its back
        Loose                        // spread out in range, and only walks when the boss gets too far away or too close
    };
    Is is = Is::Behind;
    double yards = 0;                // from it; for Loose the farthest
    std::string with;                // an enemy, while it is there; otherwise the nearest boss

    bool operator==(const Between&) const = default;
};
using Betweens = std::map<std::string, Between, std::less<>>;   // by role: tanks, healers, melee or ranged

// From here on some groups are other people, and it may go on in another room. The other groups stay as they were.
struct FightStage {
    std::string name;
    double phase = 0;                // as raid notes count them, 2.5 for an intermission; 0: not said
    Moment at;
    Groups groups;
    uint16_t room = 1;               // which of the boss's own floors it is fought on, from 1
    uint16_t map = 0;                // the game's map there; 0: the plan's

    bool operator==(const FightStage&) const = default;
};

struct FightPlan {
    std::string name;
    std::string names;               // finds who is who on the PC it was written on, see PlanNames.h
    uint32_t encounter = 0;
    std::string encounterName;
    uint16_t difficulty = 16;
    double seconds = 0;              // how long it goes on
    uint16_t map = 0;
    double middleX = 0;              // where the arena's middle is in the game's own coordinates
    double middleY = 0;

    std::vector<Player> players;
    std::vector<Enemy> enemies;
    Groups groups;                   // besides the ones everyone has, see membersOf
    std::vector<FightStage> stages;  // by time
    std::vector<Job> jobs;
    Groups assigned;                 // who has each job; nobody: missing or empty
    std::vector<Cast> casts;
    std::vector<Mark> marks;
    std::vector<Move> moves;
    std::vector<Death> deaths;
    std::vector<WorldMarker> markers;
    Betweens between;                // a role that isn't in it stays where its key frames leave it. A file without any has the usual ones.

    bool operator==(const FightPlan&) const = default;
};

// The plan in this JSON, checked: every name in it is somebody, every moment can be worked out. Otherwise what is
// wrong and where, such as "moves[3].who: nobody is called 'rdsp'".
std::expected<FightPlan, std::string> readPlan(std::string_view json);

std::string_view nameOf(WorldMarker::Is is);     // as in the file

// The file of a plan, an entry on each line. Reading it gives the same plan again. What a file needn't say isn't in it.
std::string writePlan(const FightPlan& plan);

// The groups every plan has: everyone, tanks, healers, melee and ranged
std::span<const std::string_view> ownGroups();

// What it means when a file doesn't say
constexpr int kFormat = 1;
std::string_view nameOf(Does does);              // as a file has it; nothing for Other
std::string_view nameOf(Between::Is is);
double usualYards(Between::Is is);
const Betweens& usualBetween();                  // tanks in front, melee behind, healers and ranged loose
double usualSize(Shape shape);
constexpr double kFlies = 1.5;                   // seconds, for a knock that doesn't say when they land
uint32_t usualNumber(size_t place);              // of the key frame at this place in the list

// Who and when, for a plan that stays as it is meanwhile
class PlanLookup {
public:
    explicit PlanLookup(const FightPlan& plan);

    const Cast* castCalled(std::string_view id) const;
    double secondsOf(const Moment& moment) const;

    // The ids behind these names so many seconds into the fight, each once, in the order the plan lists players and
    // enemies in a group. Every plan has the groups everyone, tanks, healers, melee and ranged, made from the players'
    // specs. Before the first stage that sets a group it is the people it has there. A job is whoever has it.
    std::vector<std::string> membersOf(const std::vector<std::string>& names, double seconds) const;

    // The jobs among these names, also those in their groups
    std::vector<const Job*> jobsOf(const std::vector<std::string>& names, double seconds) const;

    const Job* jobCalled(std::string_view id) const;

    // The people of a group or a job in the stage with this index, -1 before the first; null for any other name
    const std::vector<std::string>* groupIn(int stage, const std::string& name) const;

private:
    int stageAt(double seconds) const;
    void add(const std::vector<std::string>& names, int stage, std::unordered_set<std::string_view>& seen,
             std::vector<std::string>& ids) const;

    const FightPlan& plan_;
    std::unordered_map<std::string_view, const Cast*> casts_;
    std::unordered_map<std::string_view, const Job*> jobs_;
    std::vector<double> stages_;     // when each begins
};

// The same for a single question
double secondsOf(const FightPlan& plan, const Moment& moment);
// Whether somebody has the job of stopping it, so that it never lands
bool isKicked(const FightPlan& plan, const Cast& cast);
std::vector<std::string> membersOf(const FightPlan& plan, const std::vector<std::string>& names, double seconds = 0);

// Which way one of its lines goes that has a way of its own, in radians clockwise from north
double turnOf(const Cast& cast, size_t target, size_t ray);

}  // namespace fight_plan

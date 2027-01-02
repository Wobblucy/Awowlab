#include "Core/Plan/FightPlan.h"
#include "Core/SpecJobs.h"

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>

#include <algorithm>
#include <numbers>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <unordered_set>

namespace fight_plan {

std::string cutNote(std::string note) {
    if (note.size() <= kLongestNote) return note;
    size_t end = kLongestNote;
    while (end > 0 && (static_cast<unsigned char>(note[end]) & 0xC0) == 0x80) --end;
    note.resize(end);
    return note;
}

namespace {

using Json = rapidjson::Value;

constexpr double kLongest = kLongestFight;                // seconds
constexpr size_t kMost = 5000;                   // of any list in the file
constexpr double kFarthest = 2000;               // yards from the middle
constexpr double kLongestSpread = 60;            // seconds
constexpr double kSameMoment = 1e-6;             // seconds: two ways to add up to the same time
constexpr size_t kMostPeople = 300;              // players and enemies
constexpr size_t kMostStages = 50;
constexpr size_t kMostMarkers = 400;
constexpr uint16_t kMostRooms = 99;
constexpr double kFarthestClose = 200;           // yards
constexpr int kDeepest = 20;                     // groups in groups in groups
// What a plan may ask of the replay, far above any real fight: this many people for this many seconds, casts included
constexpr double kMostSeconds = 200'000;
constexpr double kMostEvents = 50'000;           // casts and debuffs, one for each they are on
constexpr double kMostSteps = 1e10;              // looks at a key frame while working out who walks where
constexpr double kMostLookups = 1e7;             // names and casts to follow until all is found

struct Wrong : std::runtime_error {
    using std::runtime_error::runtime_error;
};

[[noreturn]] void wrong(const std::string& where, const std::string& what) {
    throw Wrong(where + ": " + what);
}

const Json* member(const Json& object, const char* name) {
    const auto it = object.FindMember(name);
    return it == object.MemberEnd() ? nullptr : &it->value;
}

double number(const Json& json, const std::string& where, double least, double most) {
    if (!json.IsNumber()) wrong(where, "should be a number");
    const double value = json.GetDouble();
    if (!(value >= least && value <= most)) {
        wrong(where, "should be from " + std::to_string(static_cast<int64_t>(least)) + " to " +
                         std::to_string(static_cast<int64_t>(most)));
    }
    return value;
}

double numberIn(const Json& object, const char* name, const std::string& where, double least, double most, double otherwise) {
    const Json* json = member(object, name);
    return json ? number(*json, where + "." + name, least, most) : otherwise;
}

uint32_t idIn(const Json& object, const char* name, const std::string& where, bool needed) {
    const Json* json = member(object, name);
    if (!json && !needed) return 0;
    if (!json) wrong(where, std::string("has no ") + name);
    if (!json->IsUint()) wrong(where + "." + name, "should be a whole number");
    return json->GetUint();
}

// A key frame is known by its number, so no two have the same. Those the file gives a number keep it.
void numberEach(std::vector<Move>& moves, const std::vector<bool>& numbered) {
    std::unordered_set<uint32_t> taken;
    std::vector<Move*> again;
    for (const bool given : {true, false}) {
        for (size_t i = 0; i < moves.size(); ++i) {
            if (numbered[i] == given && !taken.insert(moves[i].number).second) again.push_back(&moves[i]);
        }
    }
    uint32_t next = static_cast<uint32_t>(moves.size());
    for (Move* move : again) {
        while (!taken.insert(next).second) ++next;
        move->number = next;
    }
}

std::string text(const Json& json, const std::string& where) {
    if (!json.IsString()) wrong(where, "should be text");
    return {json.GetString(), json.GetStringLength()};
}

std::string textIn(const Json& object, const char* name, const std::string& where, bool needed = false) {
    const Json* json = member(object, name);
    if (!json && !needed) return {};
    if (!json) wrong(where, std::string("has no ") + name);
    std::string value = text(*json, where + "." + name);
    if (needed && value.empty()) wrong(where + "." + name, "is empty");
    return value;
}

std::string noteIn(const Json& object, const std::string& where) {
    // One that is too long is no reason to keep the whole plan from somebody
    return cutNote(textIn(object, "note", where));
}

bool flagIn(const Json& object, const char* name, const std::string& where) {
    const Json* json = member(object, name);
    if (json && !json->IsBool()) wrong(where + "." + name, "should be true or false");
    return json && json->GetBool();
}

// A misspelled name would otherwise go unnoticed
void onlyThese(const Json& object, const std::string& where, std::initializer_list<std::string_view> names) {
    if (!object.IsObject()) wrong(where, "should be an object");
    // Not GetObject(), which Windows' headers turn into something else
    for (auto entry = object.MemberBegin(); entry != object.MemberEnd(); ++entry) {
        const std::string_view name(entry->name.GetString(), entry->name.GetStringLength());
        if (std::ranges::find(names, name) == names.end()) wrong(where, "doesn't know '" + std::string(name) + "'");
    }
}

template <typename Read>
void eachOf(const Json& json, const std::string& where, Read read) {
    if (!json.IsArray()) wrong(where, "should be a list");
    if (json.Size() > kMost) wrong(where, "is too long");
    for (rapidjson::SizeType i = 0; i < json.Size(); ++i) read(json[i], where + "[" + std::to_string(i) + "]");
}

template <typename Read>
void each(const Json& object, const char* name, const std::string& where, Read read) {
    const Json* json = member(object, name);
    if (json) eachOf(*json, where.empty() ? name : where + "." + name, read);
}

Spot spotOf(const Json& json, const std::string& where) {
    if (!json.IsArray() || json.Size() != 2) wrong(where, "should be [yards east, yards north]");
    return {number(json[0], where, -kFarthest, kFarthest), number(json[1], where, -kFarthest, kFarthest)};
}

// 12.5, or {"cast": "domain2", "plus": -3}
Moment momentOf(const Json& json, const std::string& where) {
    if (json.IsNumber()) return {{}, number(json, where, 0, kLongest)};
    if (!json.IsObject()) wrong(where, "should be seconds, or a cast and seconds after it");
    onlyThese(json, where, {"cast", "plus"});
    return {textIn(json, "cast", where, true), numberIn(json, "plus", where, -kLongest, kLongest, 0)};
}

Moment momentIn(const Json& object, const char* name, const std::string& where) {
    const Json* json = member(object, name);
    if (!json) wrong(where, std::string("has no ") + name);
    return momentOf(*json, where + "." + name);
}

std::optional<Moment> maybeMoment(const Json& object, const char* name, const std::string& where) {
    if (!member(object, name)) return std::nullopt;
    return momentIn(object, name, where);
}

// [3, -10], "tank1", or {"unit": "boss", "plus": [0, -5]}
Place placeOf(const Json& json, const std::string& where) {
    if (json.IsArray()) return {{}, spotOf(json, where)};
    if (json.IsString()) return {text(json, where), {}};
    if (!json.IsObject()) wrong(where, "should be a place or a unit");
    onlyThese(json, where, {"unit", "plus"});
    const Json* plus = member(json, "plus");
    return {textIn(json, "unit", where, true), plus ? spotOf(*plus, where + ".plus") : Spot{}};
}

// One place, or a list of them. Two numbers are one place.
std::vector<Place> placesOf(const Json& json, const std::string& where) {
    if (!json.IsArray() || (!json.Empty() && json[0].IsNumber())) return {placeOf(json, where)};
    std::vector<Place> places;
    eachOf(json, where, [&](const Json& one, const std::string& at) { places.push_back(placeOf(one, at)); });
    if (places.empty()) wrong(where, "is empty");
    return places;
}

// "tank1", or ["tank1", "melee"]
std::vector<std::string> namesOf(const Json& json, const std::string& where) {
    if (json.IsString()) return {text(json, where)};
    std::vector<std::string> names;
    eachOf(json, where, [&](const Json& one, const std::string& at) { names.push_back(text(one, at)); });
    if (names.empty()) wrong(where, "is empty");
    return names;
}

std::vector<std::string> namesIn(const Json& object, const char* name, const std::string& where) {
    const Json* json = member(object, name);
    if (!json) wrong(where, std::string("has no ") + name);
    return namesOf(*json, where + "." + name);
}

Shape shapeIn(const Json& object, const std::string& where) {
    const std::string name = textIn(object, "shape", where);
    if (name.empty() || name == "stack") return Shape::Stack;
    if (name == "spread") return Shape::Spread;
    if (name == "line") return Shape::Line;
    if (name == "ring") return Shape::Ring;
    wrong(where + ".shape", "should be stack, spread, line or ring");
}

Does doesIn(const Json& object, const std::string& where) {
    const std::string name = textIn(object, "does", where);
    if (name.empty()) return Does::Other;
    for (const Does does : {Does::Debuff, Does::Bait, Does::Soak, Does::Linked, Does::Boss, Does::Add, Does::Everyone, Does::Knock, Does::Kick}) {
        if (name == nameOf(does)) return does;
    }
    wrong(where + ".does", "should be debuff, bait, soak, linked, boss, add, everyone, knock or kick");
}

constexpr std::string_view kOwnGroups[] = {"everyone", "tanks", "healers", "melee", "ranged"};

bool isIn(const Player& player, std::string_view group) {
    if (group == "everyone") return true;
    const spec_jobs::Spec* spec = spec_jobs::find(player.spec);
    if (!spec) return false;
    if (group == "tanks") return spec->job == spec_jobs::Job::Tank;
    if (group == "healers") return spec->job == spec_jobs::Job::Healer;
    if (spec->job != spec_jobs::Job::Damage) return false;
    // Raid leaders put evokers with the ranged, unlike the add-on the table follows
    const bool melee = spec->melee && spec->wowClass != spec_jobs::kEvoker;
    return group == (melee ? "melee" : "ranged");
}

class Checker {
public:
    explicit Checker(const FightPlan& plan) : plan_(plan), lookup_(plan) {}

    void run() {
        effort();
        for (const Player& p : plan_.players) takeName("players", p.id);
        for (const Enemy& e : plan_.enemies) takeName("enemies", e.id);
        units_ = names_;
        for (const std::string_view group : kOwnGroups) takeName("a group every plan has", std::string(group));
        for (const auto& [group, members] : plan_.groups) takeGroup("groups", group);
        for (size_t i = 0; i < plan_.stages.size(); ++i) {
            for (const auto& [group, members] : plan_.stages[i].groups) takeGroup(stageAt(i) + ".groups", group);
        }
        for (const Job& job : plan_.jobs) {
            takeName("jobs", job.id);
            groups_.insert(job.id);
        }
        groups("groups", plan_.groups);
        for (size_t i = 0; i < plan_.stages.size(); ++i) groups(stageAt(i) + ".groups", plan_.stages[i].groups);
        jobs();
        for (int stage = -1; stage < static_cast<int>(plan_.stages.size()); ++stage) circles(stage);
        std::unordered_set<std::string> casts;
        for (size_t i = 0; i < plan_.casts.size(); ++i) {
            const Cast& c = plan_.casts[i];
            const std::string where = "casts[" + std::to_string(i) + "]";
            if (!c.id.empty() && !casts.insert(c.id).second) wrong(where + ".id", "'" + c.id + "' is there twice");
            unit(where + ".by", c.by);
            for (const std::string& name : c.spares) known(where + ".spares", name);
            for (const Place& target : c.targets) {
                if (!lookup_.jobCalled(target.unit)) place(where + ".target", target);
            }
            moment(where + ".at", c.at);
        }
        for (size_t i = 0; i < plan_.stages.size(); ++i) {
            moment(stageAt(i) + ".at", plan_.stages[i].at);
            if (i > 0 && lookup_.secondsOf(plan_.stages[i].at) <= lookup_.secondsOf(plan_.stages[i - 1].at)) {
                wrong(stageAt(i) + ".at", "should be later than the stage before");
            }
        }
        for (size_t i = 0; i < plan_.enemies.size(); ++i) {
            const Enemy& e = plan_.enemies[i];
            const std::string where = "enemies[" + std::to_string(i) + "]";
            moment(where + ".from", e.from);
            if (e.until) moment(where + ".until", *e.until);
            double last = -1;
            for (const auto& [at, percent] : e.health) {
                moment(where + ".health", at);
                const double seconds = lookup_.secondsOf(at);
                if (seconds <= last) wrong(where + ".health", "should go forward in time");
                last = seconds;
            }
            last = -1;
            for (const EnemyBody& body : e.bodies) {
                moment(where + ".bodies", body.from);
                const double seconds = lookup_.secondsOf(body.from);
                if (seconds <= last) wrong(where + ".bodies", "should go forward in time");
                last = seconds;
            }
        }
        for (const auto& [role, between] : plan_.between) {
            if (!between.with.empty() && !std::ranges::contains(plan_.enemies, between.with, &Enemy::id)) wrong("between." + role + ".with", "no enemy is called '" + between.with + "'");
        }
        for (size_t i = 0; i < plan_.marks.size(); ++i) {
            const Mark& m = plan_.marks[i];
            const std::string where = "marks[" + std::to_string(i) + "]";
            for (const std::string& name : m.on) known(where + ".on", name);
            if (!m.by.empty()) unit(where + ".by", m.by);
            moment(where + ".at", m.at);
        }
        for (size_t i = 0; i < plan_.moves.size(); ++i) {
            const Move& m = plan_.moves[i];
            const std::string where = "moves[" + std::to_string(i) + "]";
            for (const std::string& name : m.who) known(where + ".who", name);
            place(where + ".to", m.to);
            moment(where + (m.thereBy ? ".by" : ".at"), m.at);
            if (m.until) after(where + ".until", *m.until, m.at);
        }
        for (size_t i = 0; i < plan_.deaths.size(); ++i) {
            const Death& d = plan_.deaths[i];
            const std::string where = "deaths[" + std::to_string(i) + "]";
            unit(where + ".who", d.who);
            moment(where + ".at", d.at);
            if (d.back) after(where + ".back", *d.back, d.at);
        }
        for (size_t i = 0; i < plan_.markers.size(); ++i) {
            const WorldMarker& m = plan_.markers[i];
            const std::string where = "markers[" + std::to_string(i) + "]";
            moment(where + ".at", m.at);
            if (m.until) after(where + ".until", *m.until, m.at);
        }
        size();
    }

private:
    static std::string stageAt(size_t i) { return "stages[" + std::to_string(i) + "]"; }

    void takeName(const std::string& where, const std::string& name) {
        if (!names_.insert(name).second) wrong(where, "'" + name + "' is taken");
    }
    // The same group may be in many stages, but nobody else may have its name
    void takeGroup(const std::string& where, const std::string& name) {
        if (groups_.insert(name).second) takeName(where, name);
    }
    void groups(const std::string& where, const Groups& groups) const {
        for (const auto& [group, members] : groups) {
            for (const std::string& name : members) known(where + "." + group, name);
        }
    }
    void jobs() const {
        for (size_t i = 0; i < plan_.jobs.size(); ++i) {
            const Job& job = plan_.jobs[i];
            const std::string where = "jobs[" + std::to_string(i) + "]";
            if (!lookup_.castCalled(job.cast)) wrong(where + ".cast", "no cast is called '" + job.cast + "'");
            for (const std::string& name : job.whoever) known(where + ".whoever", name);
            for (const std::string& name : job.instead) known(where + ".instead", name);
        }
        groups("assigned", plan_.assigned);
        for (const auto& [job, people] : plan_.assigned) {
            if (!lookup_.jobCalled(job)) wrong("assigned", "no job is called '" + job + "'");
            for (const std::string& name : people) {
                if (lookup_.jobCalled(name)) wrong("assigned." + job, "'" + name + "' is a job, not somebody");
            }
        }
    }
    void known(const std::string& where, const std::string& name) const {
        if (!names_.contains(name)) wrong(where, "nobody is called '" + name + "'");
    }
    void unit(const std::string& where, const std::string& name) const {
        known(where, name);
        if (units_.contains(name)) return;
        wrong(where, "'" + name + (lookup_.jobCalled(name) ? "' is a job, not somebody" : "' is a group, not somebody"));
    }
    void place(const std::string& where, const Place& place) const {
        if (!place.unit.empty()) unit(where, place.unit);
    }
    void moment(const std::string& where, const Moment& moment) const {
        std::unordered_set<std::string_view> seen;
        for (const Moment* m = &moment; !m->cast.empty();) {
            const Cast* cast = lookup_.castCalled(m->cast);
            if (!cast) wrong(where, "no cast is called '" + m->cast + "'");
            if (!seen.insert(cast->id).second) wrong(where, "'" + m->cast + "' waits for itself");
            m = &cast->at;
        }
        const double seconds = lookup_.secondsOf(moment);
        constexpr double kRounding = 1e-6;       // adding up tenths through several casts
        if (seconds < -kRounding || seconds > plan_.seconds + kRounding) wrong(where, "is outside the fight");
    }
    void after(const std::string& where, const Moment& later, const Moment& earlier) const {
        moment(where, later);
        if (lookup_.secondsOf(later) <= lookup_.secondsOf(earlier)) wrong(where, "should be later than when it begins");
    }
    // How many groups deep each one goes, 0 while that is being found out
    using Depths = std::unordered_map<std::string, int>;

    void circles(int stage) const {
        Depths depths;
        for (const std::string& group : groups_) depthOf(group, stage, 1, depths);
    }
    int depthOf(const std::string& group, int stage, int above, Depths& depths) const {
        const auto [known, isNew] = depths.try_emplace(group, 0);
        const std::string where = (lookup_.jobCalled(group) ? "assigned." : "groups.") + group;
        if (!isNew && known->second == 0) wrong(where, "is part of itself");
        if (!isNew) return known->second;
        int depth = 1;
        for (const std::string& name : *lookup_.groupIn(stage, group)) {
            if (above > kDeepest) wrong(where, "has too many groups inside one another");
            if (groups_.contains(name)) depth = (std::max)(depth, 1 + depthOf(name, stage, above + 1, depths));
        }
        // Its groups may have been looked at before, so nothing above noticed
        if (depth > kDeepest) wrong(where, "has too many groups inside one another");
        return depths[group] = depth;
    }

    // Before anything that goes through all of it: a file made to be slow is turned away, not worked through
    void effort() const {
        if (plan_.players.size() + plan_.enemies.size() > kMostPeople) {
            wrong("the plan", "has more than " + std::to_string(kMostPeople) + " players and enemies");
        }
        const auto count = [](const auto& list, auto of) {
            double sum = 0;
            for (const auto& one : list) sum += static_cast<double>(of(one));
            return sum;
        };
        const auto inGroups = [&](const Groups& groups) { return count(groups, [](const auto& g) { return g.second.size(); }); };
        const double tied = count(plan_.casts, [](const Cast& c) { return !c.at.cast.empty(); });
        const double frames = static_cast<double>(plan_.casts.size() + plan_.moves.size() + plan_.marks.size());
        const double moments = frames + count(plan_.enemies, [](const Enemy& e) { return e.health.size() + e.bodies.size(); });
        const double names = inGroups(plan_.groups) + inGroups(plan_.assigned) +
                             count(plan_.stages, [&](const FightStage& stage) { return inGroups(stage.groups); });
        if (tied * moments + names * frames > kMostLookups) wrong("the plan", "has too much in it");
    }

    // What acting it out takes, once all names are known
    void size() const {
        const double people = static_cast<double>(plan_.players.size() + plan_.enemies.size());
        const auto howMany = [&](const std::vector<std::string>& names, const Moment& at) {
            return static_cast<double>(lookup_.membersOf(names, lookup_.secondsOf(at)).size());
        };
        double seconds = people * plan_.seconds, events = 0, ordered = people, rounds = 1;
        for (const Cast& c : plan_.casts) {
            double at = 0;
            for (const Place& target : c.targets) at += (std::max)(1.0, target.unit.empty() ? 0.0 : howMany({target.unit}, c.at));
            seconds += at * (c.seconds + c.shows);
            events += (std::max)(1.0, at);
        }
        if (seconds > kMostSeconds) wrong("the plan", "is too long for so many people and casts");
        const double casts = events;
        for (const Mark& m : plan_.marks) events += howMany(m.on, m.at);
        if (events > kMostEvents) wrong("the plan", "has too many casts and debuffs for so many people");
        std::map<double, double> together;       // key frames that say when people are there, by that moment
        for (const Move& m : plan_.moves) {
            ordered += howMany(m.who, m.at);
            // Finding out when to leave has everybody walk again from there. Nobody leaves for two moments at once, so
            // over the whole plan that is once for each of them, but for key frames at the same moment.
            if (m.thereBy) rounds = (std::max)(rounds, people + ++together[lookup_.secondsOf(m.at)]);
        }
        if (plan_.seconds * 10 * (ordered * rounds + static_cast<double>(plan_.enemies.size() + 1) * casts) > kMostSteps) {
            wrong("the plan", "has too many key frames and casts for so long a fight");
        }
    }

    const FightPlan& plan_;
    const PlanLookup lookup_;
    std::unordered_set<std::string> names_;
    std::unordered_set<std::string> units_;
    std::unordered_set<std::string> groups_;     // and jobs
};

// {"sizes": ["1", "2-3", "8+"], "within": 6}
Crowd crowdIn(const Json& json, const std::string& where) {
    onlyThese(json, where, {"sizes", "within"});
    Crowd crowd;
    crowd.within = numberIn(json, "within", where, 0.5, 100, crowd.within);
    each(json, "sizes", where, [&](const Json& one, const std::string& at) {
        const std::string text = one.IsString() ? std::string(one.GetString(), one.GetStringLength()) : std::string();
        const char* end = text.data() + text.size();
        Crowd::Size size;
        auto [rest, error] = std::from_chars(text.data(), end, size.fewest);
        bool good = error == std::errc();
        size.most = size.fewest;
        if (good && rest != end) {
            if (*rest == '+' && rest + 1 == end) {
                size.most = 0;
            } else {
                const auto second = std::from_chars(rest + 1, end, size.most);
                good = *rest == '-' && second.ec == std::errc() && second.ptr == end && size.most > size.fewest;
            }
        }
        if (!good || size.fewest < 1 || size.fewest > 100 || size.most > 100) wrong(at, "should be a number of people, such as \"1\", \"2-3\" or \"8+\"");
        if (crowd.sizes.size() == 8) wrong(where + ".sizes", "is too long");
        crowd.sizes.push_back(size);
    });
    if (crowd.sizes.empty()) wrong(where, "has no sizes");
    return crowd;
}

// `maybeNobody`: an empty list is fine too
Groups groupsOf(const Json& json, const std::string& where, bool maybeNobody = false) {
    if (!json.IsObject()) wrong(where, "should be an object");
    Groups groups;
    for (auto entry = json.MemberBegin(); entry != json.MemberEnd(); ++entry) {
        const std::string name(entry->name.GetString(), entry->name.GetStringLength());
        if (groups.contains(name)) wrong(where + "." + name, "is there twice");
        const bool nobody = maybeNobody && entry->value.IsArray() && entry->value.Empty();
        groups[name] = nobody ? std::vector<std::string>() : namesOf(entry->value, where + "." + name);
    }
    return groups;
}

FightPlan planOf(const Json& json) {
    if (!json.IsObject()) wrong("the plan", "should be an object");
    // Before anything else in it: what a newer AwowLab writes isn't a mistake
    const Json* format = member(json, "format");
    if (!format || !format->IsInt()) wrong("the plan", "has no format");
    if (format->GetInt() > kFormat) wrong("the plan", "was made by a newer AwowLab");
    onlyThese(json, "the plan", {"format", "name", "names", "encounter", "encounterName", "difficulty", "seconds", "map", "middle",
                                 "players", "enemies", "groups", "stages", "casts", "jobs", "assigned", "marks", "moves",
                                 "deaths", "markers", "between"});

    FightPlan plan;
    plan.name = textIn(json, "name", "the plan");
    plan.names = textIn(json, "names", "the plan");
    plan.encounter = idIn(json, "encounter", "the plan", true);
    plan.encounterName = textIn(json, "encounterName", "the plan", true);
    plan.difficulty = static_cast<uint16_t>(numberIn(json, "difficulty", "the plan", 0, 1000, 16));
    plan.seconds = numberIn(json, "seconds", "the plan", 1, kLongest, 0);
    if (plan.seconds == 0) wrong("the plan", "has no seconds");
    plan.map = static_cast<uint16_t>(numberIn(json, "map", "the plan", 0, 65535, 0));
    if (const Json* middle = member(json, "middle")) {
        if (!middle->IsArray() || middle->Size() != 2) wrong("middle", "should be two numbers");
        plan.middleX = number((*middle)[0], "middle", -20000, 20000);
        plan.middleY = number((*middle)[1], "middle", -20000, 20000);
    }

    each(json, "players", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"id", "name", "spec"});
        Player p;
        p.id = textIn(one, "id", where, true);
        p.name = textIn(one, "name", where);
        if (p.name.empty()) p.name = p.id;
        const uint32_t spec = idIn(one, "spec", where, true);
        if (spec > UINT16_MAX || !spec_jobs::find(static_cast<uint16_t>(spec))) wrong(where + ".spec", "no such spec");
        p.spec = static_cast<uint16_t>(spec);
        plan.players.push_back(std::move(p));
    });
    each(json, "enemies", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"id", "name", "npc", "boss", "friend", "at", "from", "until", "health", "bodies"});
        Enemy e;
        e.id = textIn(one, "id", where, true);
        e.name = textIn(one, "name", where);
        if (e.name.empty()) e.name = e.id;
        e.npc = idIn(one, "npc", where, false);
        e.boss = flagIn(one, "boss", where);
        e.friendly = flagIn(one, "friend", where);
        if (const Json* at = member(one, "at")) e.at = spotOf(*at, where + ".at");
        if (const auto from = maybeMoment(one, "from", where)) e.from = *from;
        e.until = maybeMoment(one, "until", where);
        each(one, "health", where, [&](const Json& pair, const std::string& at) {
            if (!pair.IsArray() || pair.Size() != 2) wrong(at, "should be [when, percent]");
            e.health.emplace_back(momentOf(pair[0], at), number(pair[1], at, 0, 100));
        });
        each(one, "bodies", where, [&](const Json& body, const std::string& at) {
            onlyThese(body, at, {"at", "body", "size"});
            e.bodies.push_back({momentIn(body, "at", at), idIn(body, "body", at, true), numberIn(body, "size", at, 0.05, 50, 1)});
        });
        plan.enemies.push_back(std::move(e));
    });
    if (const Json* groups = member(json, "groups")) plan.groups = groupsOf(*groups, "groups");
    each(json, "stages", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"name", "phase", "at", "groups", "room", "map"});
        FightStage stage;
        stage.name = textIn(one, "name", where);
        stage.phase = numberIn(one, "phase", where, 0, 100, 0);
        stage.at = momentIn(one, "at", where);
        if (const Json* groups = member(one, "groups")) stage.groups = groupsOf(*groups, where + ".groups");
        stage.room = static_cast<uint16_t>(numberIn(one, "room", where, 1, kMostRooms, 1));
        stage.map = static_cast<uint16_t>(numberIn(one, "map", where, 0, 65535, 0));
        if (plan.stages.size() == kMostStages) wrong("stages", "is too long");
        plan.stages.push_back(std::move(stage));
    });
    each(json, "casts", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"id", "by", "spell", "name", "at", "seconds", "target", "shows", "drawn", "radius", "goes", "hits", "spares", "drifts", "width", "arc", "length", "turns", "rays", "spins", "crowd", "nth", "ignored", "note"});
        Cast c;
        c.id = textIn(one, "id", where);
        c.by = textIn(one, "by", where, true);
        c.spell = idIn(one, "spell", where, true);
        c.name = textIn(one, "name", where);
        c.at = momentIn(one, "at", where);
        c.seconds = numberIn(one, "seconds", where, 0, 120, 0);
        if (const Json* target = member(one, "target")) c.targets = placesOf(*target, where + ".target");
        c.shows = numberIn(one, "shows", where, 0, kLongest, 0);
        const std::string drawn = textIn(one, "drawn", where);
        if (!drawn.empty() && drawn != "caster" && drawn != "target") wrong(where + ".drawn", "should be caster or target");
        if (drawn == "target" && c.targets.empty()) wrong(where + ".drawn", "there is no target");
        c.fromCaster = drawn == "caster";
        c.radius = numberIn(one, "radius", where, 0, 200, 0);
        const std::string goes = textIn(one, "goes", where);
        if (!goes.empty() && goes != "chain" && goes != "middle") wrong(where + ".goes", "should be chain or middle");
        c.goes = goes.empty() ? Cast::Goes::Each : goes == "chain" ? Cast::Goes::Chain : Cast::Goes::Middle;
        const std::string hits = textIn(one, "hits", where);
        if (!hits.empty() && hits != "inside" && hits != "outside") wrong(where + ".hits", "should be inside or outside");
        c.hits = hits.empty() ? Cast::Hits::NotSaid : hits == "inside" ? Cast::Hits::Inside : Cast::Hits::Outside;
        if (member(one, "spares")) c.spares = namesIn(one, "spares", where);
        if (const Json* drifts = member(one, "drifts")) c.drifts = spotOf(*drifts, where + ".drifts");
        c.width = numberIn(one, "width", where, 0, 200, 0);
        c.arc = numberIn(one, "arc", where, 0, 360, 0);
        if (c.arc > 0 && c.width > 0) wrong(where + ".arc", "is of a cone, which has no width");
        c.length = numberIn(one, "length", where, 0, 500, 0);
        each(one, "turns", where, [&](const Json& turn, const std::string& at) { c.turns.push_back(number(turn, at, -360, 360)); });
        c.rays = static_cast<uint32_t>(numberIn(one, "rays", where, 0, 24, 0));
        if (c.rays > 0 && !c.goesOut()) wrong(where + ".rays", "should have a width");
        c.spins = numberIn(one, "spins", where, -3600, 3600, 0);
        if (const Json* crowd = member(one, "crowd")) c.crowd = crowdIn(*crowd, where + ".crowd");
        c.nth = idIn(one, "nth", where, false);
        c.ignored = flagIn(one, "ignored", where);
        c.note = noteIn(one, where);
        plan.casts.push_back(std::move(c));
    });
    each(json, "jobs", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"id", "does", "name", "cast", "whoever", "instead", "debuff", "lasts", "rest", "crowd"});
        Job job;
        job.id = textIn(one, "id", where, true);
        job.does = doesIn(one, where);
        job.name = textIn(one, "name", where);
        job.cast = textIn(one, "cast", where, true);
        if (member(one, "whoever")) job.whoever = namesIn(one, "whoever", where);
        if (member(one, "instead")) job.instead = namesIn(one, "instead", where);
        job.debuff = idIn(one, "debuff", where, false);
        job.lasts = numberIn(one, "lasts", where, 0, kLongest, 0);
        job.rest = numberIn(one, "rest", where, 0, kLongest, 0);
        if (const Json* crowd = member(one, "crowd")) job.crowd = crowdIn(*crowd, where + ".crowd");
        plan.jobs.push_back(std::move(job));
    });
    if (const Json* assigned = member(json, "assigned")) plan.assigned = groupsOf(*assigned, "assigned", true);
    each(json, "marks", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"on", "spell", "name", "by", "at", "seconds", "buff", "shows", "radius"});
        Mark m;
        m.on = namesIn(one, "on", where);
        m.spell = idIn(one, "spell", where, true);
        m.name = textIn(one, "name", where);
        m.by = textIn(one, "by", where);
        m.at = momentIn(one, "at", where);
        m.seconds = numberIn(one, "seconds", where, 0, kLongest, 0);
        if (m.seconds == 0) wrong(where, "has no seconds");
        m.buff = flagIn(one, "buff", where);
        m.shows = flagIn(one, "shows", where);
        m.radius = numberIn(one, "radius", where, 0, 200, 0);
        plan.marks.push_back(std::move(m));
    });
    std::vector<bool> numbered;
    each(json, "moves", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"who", "at", "by", "until", "back", "to", "shape", "size", "turn", "places", "speed", "spread", "number",
                         "thrown", "close", "rough", "note"});
        Move m;
        m.who = namesIn(one, "who", where);
        m.thereBy = member(one, "by") != nullptr;
        if (m.thereBy && member(one, "at")) wrong(where, "has both at and by");
        m.at = momentIn(one, m.thereBy ? "by" : "at", where);
        m.until = maybeMoment(one, "until", where);
        m.back = flagIn(one, "back", where);
        const Json* to = member(one, "to");
        if (!to) wrong(where, "has no to");
        m.to = placeOf(*to, where + ".to");
        m.shape = shapeIn(one, where);
        m.size = numberIn(one, "size", where, 0, 200, usualSize(m.shape));
        m.turn = numberIn(one, "turn", where, -360, 360, 0);
        each(one, "places", where, [&](const Json& spot, const std::string& at) { m.places.push_back(spotOf(spot, at)); });
        m.speed = numberIn(one, "speed", where, 0.1, 1000, m.speed);
        m.spread = numberIn(one, "spread", where, 0, kLongestSpread, 0);
        m.number = member(one, "number") ? idIn(one, "number", where, true) : usualNumber(plan.moves.size());
        numbered.push_back(member(one, "number") != nullptr);
        m.thrown = numberIn(one, "thrown", where, 0, 200, 0);
        m.close = numberIn(one, "close", where, 0, kFarthestClose, 0);
        m.rough = flagIn(one, "rough", where);
        m.note = noteIn(one, where);
        plan.moves.push_back(std::move(m));
    });
    numberEach(plan.moves, numbered);
    each(json, "deaths", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"who", "at", "back"});
        plan.deaths.push_back({textIn(one, "who", where, true), momentIn(one, "at", where), maybeMoment(one, "back", where)});
    });
    each(json, "markers", "", [&](const Json& one, const std::string& where) {
        onlyThese(one, where, {"marker", "to", "room", "at", "until"});
        if (plan.markers.size() == kMostMarkers) wrong("markers", "is too long");
        const std::string name = textIn(one, "marker", where, true);
        WorldMarker m;
        size_t kind = 0;
        while (kind < WorldMarker::kKinds && nameOf(static_cast<WorldMarker::Is>(kind)) != name) ++kind;
        if (kind == WorldMarker::kKinds) wrong(where + ".marker", "no marker is called '" + name + "'");
        m.is = static_cast<WorldMarker::Is>(kind);
        const Json* to = member(one, "to");
        if (!to) wrong(where, "has no to");
        m.spot = spotOf(*to, where + ".to");
        m.room = static_cast<uint16_t>(numberIn(one, "room", where, 1, kMostRooms, 1));
        if (const auto at = maybeMoment(one, "at", where)) m.at = *at;
        m.until = maybeMoment(one, "until", where);
        plan.markers.push_back(std::move(m));
    });
    plan.between = usualBetween();
    if (const Json* between = member(json, "between")) {
        plan.between.clear();
        if (!between->IsObject()) wrong("between", "should be an object");
        for (auto entry = between->MemberBegin(); entry != between->MemberEnd(); ++entry) {
            const std::string role(entry->name.GetString(), entry->name.GetStringLength()), where = "between." + role;
            if (!usualBetween().contains(role)) wrong(where, "should be tanks, healers, melee or ranged");
            if (plan.between.contains(role)) wrong(where, "is there twice");
            if (!entry->value.IsObject()) wrong(where, "should be an object");
            onlyThese(entry->value, where, {"is", "yards", "with"});
            const std::string name = textIn(entry->value, "is", where, true);
            Between one;
            bool found = false;
            for (const Between::Is is : {Between::Is::Front, Between::Is::Behind, Between::Is::Loose}) {
                if (name == nameOf(is)) one.is = is, found = true;
            }
            if (!found) wrong(where + ".is", "should be front, behind or loose");
            one.yards = numberIn(entry->value, "yards", where, 1, 100, usualYards(one.is));
            one.with = textIn(entry->value, "with", where, false);
            plan.between[role] = one;
        }
    }
    Checker(plan).run();
    return plan;
}

}  // namespace

std::string_view nameOf(WorldMarker::Is is) {
    constexpr std::string_view names[] = {"star", "circle", "diamond", "triangle", "moon", "square", "cross", "skull"};
    return names[static_cast<size_t>(is)];
}

std::string_view nameOf(Does does) {
    switch (does) {
        case Does::Debuff: return "debuff";
        case Does::Bait: return "bait";
        case Does::Soak: return "soak";
        case Does::Linked: return "linked";
        case Does::Boss: return "boss";
        case Does::Add: return "add";
        case Does::Everyone: return "everyone";
        case Does::Knock: return "knock";
        case Does::Kick: return "kick";
        case Does::Other: break;
    }
    return {};
}

std::string_view nameOf(Between::Is is) {
    return is == Between::Is::Front ? "front" : is == Between::Is::Behind ? "behind" : "loose";
}

double usualYards(Between::Is is) { return is == Between::Is::Loose ? 30 : 8; }

const Betweens& usualBetween() {
    static const Betweens usual{{"tanks", {Between::Is::Front, 8}}, {"healers", {Between::Is::Loose, 30}},
                                {"melee", {Between::Is::Behind, 8}}, {"ranged", {Between::Is::Loose, 30}}};
    return usual;
}

double usualSize(Shape shape) {
    switch (shape) {
        case Shape::Stack: return 2.5;
        case Shape::Spread: return 12;
        case Shape::Line: return 20;
        case Shape::Ring: return 15;
    }
    return 0;
}

std::span<const std::string_view> ownGroups() { return kOwnGroups; }

uint32_t usualNumber(size_t place) { return static_cast<uint32_t>(place); }

std::expected<FightPlan, std::string> readPlan(std::string_view json) {
    if (json.starts_with("\xEF\xBB\xBF")) json.remove_prefix(3);   // some editors put it before the text
    rapidjson::Document document;
    document.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseFullPrecisionFlag>(json.data(), json.size());
    if (document.HasParseError()) {
        const size_t line = 1 + std::ranges::count(json.substr(0, document.GetErrorOffset()), '\n');
        return std::unexpected("line " + std::to_string(line) + ": " + rapidjson::GetParseError_En(document.GetParseError()));
    }
    try {
        return planOf(document);
    } catch (const Wrong& what) {
        return std::unexpected(std::string(what.what()));
    }
}

PlanLookup::PlanLookup(const FightPlan& plan) : plan_(plan) {
    for (const Cast& c : plan.casts) {
        if (!c.id.empty()) casts_.try_emplace(c.id, &c);
    }
    for (const Job& job : plan.jobs) jobs_.try_emplace(job.id, &job);
    for (const FightStage& stage : plan.stages) stages_.push_back(secondsOf(stage.at));
}

const Cast* PlanLookup::castCalled(std::string_view id) const {
    const auto it = casts_.find(id);
    return it == casts_.end() ? nullptr : it->second;
}

double PlanLookup::secondsOf(const Moment& moment) const {
    double seconds = moment.seconds;
    const Moment* from = &moment;
    // As many steps as there are casts is enough for a plan that was checked
    for (size_t i = 0; i <= plan_.casts.size() && !from->cast.empty(); ++i) {
        const Cast* cast = castCalled(from->cast);
        if (!cast) break;
        from = &cast->at;
        seconds += from->seconds;
    }
    return seconds;
}

const Job* PlanLookup::jobCalled(std::string_view id) const {
    const auto it = jobs_.find(id);
    return it == jobs_.end() ? nullptr : it->second;
}

const std::vector<std::string>* PlanLookup::groupIn(int stage, const std::string& name) const {
    static const std::vector<std::string> nobody;
    const auto in = [&](const Groups& groups) {
        const auto it = groups.find(name);
        return it == groups.end() ? nullptr : &it->second;
    };
    for (int i = stage; i >= 0; --i) {
        if (const auto* people = in(plan_.stages[i].groups)) return people;
    }
    if (const auto* people = in(plan_.groups)) return people;
    for (size_t i = static_cast<size_t>(stage + 1); i < plan_.stages.size(); ++i) {
        if (const auto* people = in(plan_.stages[i].groups)) return people;
    }
    if (!jobCalled(name)) return nullptr;
    const auto* people = in(plan_.assigned);
    return people ? people : &nobody;
}

void PlanLookup::add(const std::vector<std::string>& names, int stage, std::unordered_set<std::string_view>& seen,
                     std::vector<std::string>& ids) const {
    for (const std::string& name : names) {
        if (!seen.insert(name).second) continue;
        if (const auto* people = groupIn(stage, name)) {
            add(*people, stage, seen, ids);
        } else if (std::ranges::find(kOwnGroups, name) != std::end(kOwnGroups)) {
            for (const Player& p : plan_.players) {
                if (isIn(p, name) && seen.insert(p.id).second) ids.push_back(p.id);
            }
        } else {
            ids.push_back(name);
        }
    }
}

int PlanLookup::stageAt(double seconds) const {
    int stage = -1;
    for (const double begins : stages_) stage += begins <= seconds + kSameMoment;
    return stage;
}

std::vector<std::string> PlanLookup::membersOf(const std::vector<std::string>& names, double seconds) const {
    std::unordered_set<std::string_view> seen;
    std::vector<std::string> ids;
    add(names, stageAt(seconds), seen, ids);
    return ids;
}

std::vector<const Job*> PlanLookup::jobsOf(const std::vector<std::string>& names, double seconds) const {
    std::vector<const Job*> jobs;
    if (jobs_.empty()) return jobs;
    std::unordered_set<std::string_view> seen;
    std::vector<std::string> ids;
    add(names, stageAt(seconds), seen, ids);
    for (const std::string_view name : seen) {
        if (const Job* job = jobCalled(name)) jobs.push_back(job);
    }
    return jobs;
}

double secondsOf(const FightPlan& plan, const Moment& moment) {
    return PlanLookup(plan).secondsOf(moment);
}

bool isKicked(const FightPlan& plan, const Cast& cast) {
    return std::ranges::any_of(plan.jobs, [&](const Job& job) {
        const auto who = plan.assigned.find(job.id);
        return job.does == Does::Kick && !cast.id.empty() && job.cast == cast.id && who != plan.assigned.end() && !who->second.empty();
    });
}

std::vector<std::string> membersOf(const FightPlan& plan, const std::vector<std::string>& names, double seconds) {
    return PlanLookup(plan).membersOf(names, seconds);
}

double turnOf(const Cast& cast, size_t target, size_t ray) {
    const double first = cast.turns.empty() ? 0 : cast.turns[target % cast.turns.size()] * std::numbers::pi / 180;
    return first + (cast.rays > 0 ? 2 * std::numbers::pi * static_cast<double>(ray) / static_cast<double>(cast.rays) : 0);
}

}  // namespace fight_plan

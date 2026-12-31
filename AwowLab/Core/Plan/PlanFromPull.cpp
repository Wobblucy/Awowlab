#include "Core/Plan/PlanFromPull.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanLinks.h"
#include "Core/Plan/PlanMoments.h"
#include "Core/SpecJobs.h"
#include "Core/StringInterner.h"
#include "Database/EventTypes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace fight_plan {

namespace {

// Seconds and yards throughout
constexpr double kStale = 2.5;           // a place noted longer ago than this isn't where somebody is
constexpr double kOneWave = 0.3;         // a debuff that comes on several within this came on them together
constexpr double kOneHit = 0.5;          // and so with being hit
constexpr double kSameDelay = 0.5;       // what a cast brings comes this evenly after it
constexpr double kAddDelay = 2;          // adds are first seen when somebody gets to them
constexpr double kSoonAfter = 2.5;       // a cast brings nothing later than this after its end,
constexpr double kAddsAfter = 10;        // but adds take their time
constexpr double kStepsIn = 5;           // and so do people who come to stand in something
constexpr double kMostly = 0.6;          // of the times, for something to be a rule
constexpr double kEveryone = 0.7;        // of the raid alive: then nobody has to do anything about it
constexpr double kShortest = 2, kLongest = 20;   // a debuff somebody takes somewhere lasts this long
constexpr double kNextStack = 3;         // seconds at most until the next stack, while somebody stands in what gives them
constexpr double kStays = 4;             // who stands in something for this long means to
constexpr double kStill = 3;             // yards somebody moves while standing
constexpr double kWentAway = 8;          // yards from where a debuff came to where it went off, for who took it there
constexpr double kOneSpot = 4;           // yards between people who stand in the same thing
constexpr double kTogether = 12;         // yards from their middle, for people who share a hit
constexpr double kGatherIn = 10;         // seconds after a cast at most, for the hit people come together for
constexpr double kReach = 8;             // yards from one to the next of them
constexpr double kByTheBoss = 15;        // yards from it: a tank there does what tanks do
constexpr double kHeldFor = 8;           // seconds a big add is there at least
constexpr size_t kHeldHits = 5;          // that all of its kind land
constexpr size_t kMarked = 3;             // people a creature marks at once, for it to be more than its usual attacks
constexpr size_t kCrowd = 4;             // adds that come together: from this many on nobody has one of them
constexpr double kLinksAfter = 15;       // seconds after a cast at most, for the lines it brings: a mark often comes first
constexpr double kAllAtOnce = 0.15;      // seconds within which all the lines of a ring go
constexpr size_t kFewestLinked = 6;      // fewer could stand without crossings by chance
constexpr double kWalk = 7;              // yards a second
constexpr double kFastest = 60;
constexpr double kMoved = 5;             // yards before the boss counts as standing somewhere else
constexpr double kFlung = 15;            // yards a second, twice what anybody runs,
constexpr double kFlight = 0.5;          // over this long
constexpr double kStraight = 20;         // degrees that most fly beside the way straight out, for it to be a knock
constexpr double kRoomBeside = 10;       // seconds between a stage and the room it is in
constexpr double kBackAfter = 4;         // seconds from the landing until most are where they want to be again
constexpr double kThrowsAfter = 2;       // seconds between the end of a cast and what it throws, at the most
constexpr double kBarely = 0.5;          // seconds of a stage that are none of it

using Point = PullSketch::Point;
using Track = PullSketch::Track;
using Task = PullSketch::Task;

double seconds(int32_t ms) { return ms / 1000.0; }
double apart(Spot a, Spot b) { return std::hypot(a.east - b.east, a.north - b.north); }
Spot tenths(Spot s) { return {tenth(s.east), tenth(s.north)}; }

Spot middleOf(const std::vector<Spot>& spots) {
    Spot sum;
    for (const Spot& s : spots) sum = {sum.east + s.east, sum.north + s.north};
    const double count = (std::max)(1.0, static_cast<double>(spots.size()));
    return {sum.east / count, sum.north / count};
}

double median(std::vector<double> values) {
    if (values.empty()) return 0;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::ranges::nth_element(values, middle);
    return *middle;
}

// Where it was held: the way there and other detours don't count
std::optional<Spot> usualPlace(const Track& track) {
    std::vector<double> east, north;
    for (size_t i = track.size() / 3; i < track.size(); ++i) {
        east.push_back(track[i].at.east);
        north.push_back(track[i].at.north);
    }
    if (east.empty()) return std::nullopt;
    return Spot{median(std::move(east)), median(std::move(north))};
}

const char* groupOf(Role role) {
    switch (role) {
        case Role::Tank: return "tanks";
        case Role::Healer: return "healers";
        case Role::Melee: return "melee";
        case Role::Ranged: return "ranged";
    }
    return "everyone";
}

// What a boss does, under all the spells the game makes one ability of
struct Cast {
    size_t by = 0;
    double begins = 0;
    double ends = 0;
    std::string name;
    std::vector<uint32_t> spells;
    std::vector<Task> tasks;
};

struct Debuff {
    double from = 0;
    std::optional<double> until;
    size_t who = 0;
    uint32_t spell = 0;
    uint32_t from_ = 0;                  // the kind of creature that put it there
    bool fromBoss = false;
    size_t place = 0;                    // in the log
};

// Somebody gets one stack after another of something
struct Climb {
    double from = 0, until = 0;
    size_t who = 0;
};

struct Hit {
    double t = 0;
    size_t who = 0;
    uint32_t spell = 0;
};

const PullSketch::Thrown* throwAt(const PullSketch& sketch, double t) {
    const auto it = std::ranges::find_if(sketch.thrown, [&](const PullSketch::Thrown& one) { return t >= one.from && t < one.until; });
    return it == sketch.thrown.end() ? nullptr : &*it;
}

// Things that begin together, as places in their list
struct Wave {
    double t = 0;
    std::vector<size_t> ones;
};

template <typename List, typename When>
std::vector<Wave> wavesOf(const List& list, double window, When when) {
    std::vector<Wave> waves;
    for (size_t i = 0; i < list.size(); ++i) {
        const double t = when(list[i]);
        if (waves.empty() || t - waves.back().t > window) waves.push_back({t, {}});
        waves.back().ones.push_back(i);
    }
    return waves;
}

// Which cast brings something, for each time it came
struct Link {
    std::string name;
    std::vector<std::optional<size_t>> cast;
};

class Reader {
public:
    Reader(const ExtractedData& data, const PullInfo& info) : data_(data), info_(info), hostile_(data.hostileActorGuids()) {
        out_.encounter = info.encounter;
        out_.boss = info.boss;
        out_.difficulty = info.difficulty;
        out_.seconds = info.seconds;
    }

    PullSketch read() {
        readRaid();
        readPlaces();
        readThrows();
        readDeaths();
        readCasts();
        readDebuffs();
        readHits();
        linkTasks();
        debuffTasks();
        standTasks();
        turnTasks();
        soakTasks();
        gatherTasks();
        holdTasks();
        castTasks();
        throwTasks();
        readStages();
        finish();
        return std::move(out_);
    }

private:
    // ---- What the log has -------------------------------------------------------------------------------------------

    const BossAbility& ability(uint32_t spell) {
        const auto known = abilities_.find(spell);
        return known != abilities_.end() ? known->second : abilities_.emplace(spell, info_.ability(spell)).first->second;
    }
    const std::string& nameOf(uint32_t spell) { return ability(spell).name; }

    void readRaid() {
        for (const CombatantInfoEvent& one : data_.combatantInfoEvents) {
            if (one.spec_id == 0 || !spec_jobs::find(one.spec_id) || std::ranges::contains(out_.people, one.player_guid, &PullSketch::Person::guid)) continue;
            const auto name = data_.guidToNameMap.find(one.player_guid);
            std::string called = name == data_.guidToNameMap.end() ? std::string() : name->second;
            // Name-Realm, and a region after that
            if (const size_t dash = called.find('-'); dash != std::string::npos && dash > 0) called.resize(dash);
            out_.people.push_back({one.player_guid, std::move(called), one.spec_id, {}});
        }
        std::ranges::stable_sort(out_.people, {}, [](const PullSketch::Person& p) { return std::pair(roleOf(p.spec), std::string_view(p.guid)); });
        for (size_t i = 0; i < out_.people.size(); ++i) players_[out_.people[i].guid] = i;
    }

    std::optional<size_t> player(std::string_view guid) const {
        const auto it = players_.find(guid);
        return it == players_.end() ? std::nullopt : std::optional(it->second);
    }
    bool isEnemy(std::string_view guid) const {
        if (guid.empty() || guid.starts_with("Player-") || guid.starts_with("Pet-")) return false;
        return hostile_.empty() || hostile_.contains(guid);
    }

    void readPlaces() {
        struct Raw {
            double t, x, y;
        };
        std::unordered_map<std::string_view, std::vector<Raw>> raw;
        std::vector<std::tuple<double, size_t, uint16_t>> maps;      // when, who, where
        double x = 0, y = 0, count = 0;
        for (const ActorEvent& one : data_.actorEvents) {
            const bool somebody = player(one.source_guid).has_value();
            if (!somebody && !isEnemy(one.source_guid)) continue;
            raw[one.source_guid].push_back({seconds(one.timestamp_ms), one.x_loc, one.y_loc});
            if (somebody && one.map_id != 0) maps.emplace_back(seconds(one.timestamp_ms), *player(one.source_guid), one.map_id);
            if (!somebody || one.timestamp_ms < 0) continue;
            x += one.x_loc;
            y += one.y_loc;
            ++count;
            if (out_.map == 0) out_.map = one.map_id;
        }
        out_.places = count > 0;
        readRooms(std::move(maps));
        // Where nobody has measured the arena, its middle is where people were on the whole
        out_.middleX = info_.middle ? info_.middle->east : std::round(x / (std::max)(count, 1.0));
        out_.middleY = info_.middle ? info_.middle->north : std::round(y / (std::max)(count, 1.0));
        for (auto& [guid, places] : raw) {
            std::ranges::stable_sort(places, {}, &Raw::t);
            Track track;
            track.reserve(places.size());
            for (const Raw& r : places) track.push_back({r.t, {out_.middleY - r.y, r.x - out_.middleX}});
            if (const auto who = player(guid)) out_.people[*who].track = std::move(track);
            else tracks_[guid] = std::move(track);
        }
    }

    // The raid is in another room once most of it is on another map
    void readRooms(std::vector<std::tuple<double, size_t, uint16_t>> maps) {
        std::ranges::stable_sort(maps, {}, [](const auto& one) { return std::get<0>(one); });
        std::vector<uint16_t> on(out_.people.size(), out_.map);
        uint16_t now = out_.map;
        for (const auto& [t, who, map] : maps) {
            if (t < 0 || on[who] == map) continue;
            on[who] = map;
            if (map == now || static_cast<double>(std::ranges::count(on, map)) < kMostly * alive(t)) continue;
            now = map;
            out_.rooms.push_back({t, map});
        }
    }

    // A knock moves everybody at once, faster than they can run. One of them alone may have jumped.
    void readThrows() {
        for (double t = 0; t < out_.seconds; t += kFlight / 2) {
            size_t known = 0, flung = 0;
            for (const PullSketch::Person& person : out_.people) {
                const auto was = whereWas(person.track, t), is = whereWas(person.track, t + kFlight);
                if (!was || !is) continue;
                ++known;
                flung += apart(*was, *is) >= kFlung * kFlight;
            }
            if (flung < kCrowd || static_cast<double>(flung) < kMostly * static_cast<double>(known)) continue;
            if (!out_.thrown.empty() && t - out_.thrown.back().until <= kFlight) out_.thrown.back().until = t + kFlight;
            else out_.thrown.push_back({t, t + kFlight});
        }
    }

    void readDeaths() {
        for (const DeathEvent& death : data_.deathEvents) {
            const double t = seconds(death.timestamp_ms);
            if (const auto who = player(death.actor_guid)) {
                deaths_.emplace_back(t, *who);
                const auto back = std::ranges::find_if(data_.resurrectEvents, [&](const ResurrectEvent& r) { return r.actor_guid == death.actor_guid && seconds(r.timestamp_ms) >= t; });
                out_.people[*who].dead.emplace_back(t, back == data_.resurrectEvents.end() ? info_.seconds + 1 : seconds(back->timestamp_ms));
            } else gone_.try_emplace(death.actor_guid, t);
        }
        for (const ResurrectEvent& back : data_.resurrectEvents) {
            if (player(back.actor_guid)) rises_.push_back(seconds(back.timestamp_ms));
        }
    }
    int alive(double t) const {
        return static_cast<int>(out_.people.size()) - static_cast<int>(std::ranges::count_if(deaths_, [&](const auto& d) { return d.first <= t; })) +
               static_cast<int>(std::ranges::count_if(rises_, [&](double r) { return r <= t; }));
    }
    bool diedAround(size_t who, double t) const {
        return std::ranges::any_of(deaths_, [&](const auto& d) { return d.second == who && std::abs(d.first - t) < 1; });
    }

    // An enemy that gets into the plan
    size_t unitOf(std::string_view guid, bool boss) {
        if (const auto known = units_.find(guid); known != units_.end()) return known->second;
        PullSketch::Unit unit;
        unit.npc = data_.npcIdOf(guid);
        unit.boss = boss;
        const auto name = data_.guidToNameMap.find(std::string(guid));
        unit.name = name != data_.guidToNameMap.end() ? name->second : npcName(unit.npc);
        if (const auto track = tracks_.find(guid); track != tracks_.end()) unit.track = track->second;
        if (const auto gone = gone_.find(guid); gone != gone_.end()) unit.until = gone->second;
        units_[guid] = out_.units.size();
        out_.units.push_back(std::move(unit));
        return out_.units.size() - 1;
    }
    // WarcraftLogs names one of a kind only
    std::string npcName(uint32_t npc) {
        if (npcNames_.empty()) {
            for (const auto& [guid, name] : data_.guidToNameMap) {
                if (!guid.starts_with("Player-")) npcNames_.try_emplace(data_.npcIdOf(guid), name);
            }
        }
        const auto it = npcNames_.find(npc);
        return it == npcNames_.end() ? std::string() : it->second;
    }

    static double beginOf(const SpellCastEvent& cast) {
        return seconds(cast.start_timestamp_ms > 0 ? cast.start_timestamp_ms : cast.end_timestamp_ms);
    }

    void readCasts() {
        std::set<uint32_t> bosses;       // as creature ids: an import has its own numbers in the list
        for (const uint32_t id : data_.bossNpcIds) {
            const auto real = data_.actorIdToNpcId.find(static_cast<int32_t>(id));
            bosses.insert(real == data_.actorIdToNpcId.end() ? id : real->second);
        }
        if (bosses.empty()) bosses.insert(info_.npc);

        struct Raw {
            const SpellCastEvent* cast;
            double begins;
        };
        std::vector<Raw> raw;
        for (const SpellCastEvent& cast : data_.spellCastEvents) {
            const double begins = beginOf(cast);
            if (cast.spell_id <= 1 || begins < 0 || begins > info_.seconds || !isEnemy(cast.actor_guid)) continue;
            if (!bosses.contains(data_.npcIdOf(cast.actor_guid))) continue;
            if (cast.cancelled) continue;
            raw.push_back({&cast, begins});
        }
        std::ranges::stable_sort(raw, {}, &Raw::begins);
        std::unordered_map<std::string, size_t> last;
        for (const Raw& r : raw) {
            const std::string& name = nameOf(r.cast->spell_id);
            if (name.empty()) continue;
            const double ends = (std::max)(r.begins, seconds(r.cast->end_timestamp_ms));
            auto known = last.find(name);
            // One ability is often several spells: the one it casts and those that do something
            if (known == last.end() || r.begins > casts_[known->second].ends + kOneWave) {
                known = last.insert_or_assign(name, casts_.size()).first;
                casts_.push_back({unitOf(r.cast->actor_guid, true), r.begins, ends, name, {}, {}});
            }
            Cast& cast = casts_[known->second];
            cast.ends = (std::max)(cast.ends, ends);
            if (!std::ranges::contains(cast.spells, r.cast->spell_id)) cast.spells.push_back(r.cast->spell_id);
        }
    }

    bool isBoss(std::string_view guid) const {
        const auto it = units_.find(guid);
        return it != units_.end() && out_.units[it->second].boss;
    }

    void readDebuffs() {
        std::map<std::pair<uint32_t, size_t>, Debuff> on;
        std::map<std::pair<uint32_t, size_t>, Climb> climbing;
        size_t place = 0;
        for (const AuraEvent& aura : data_.auraEvents) {
            if (aura.aura_type != AuraType::DEBUFF || aura.timestamp_ms < 0 || aura.spell_id <= 1) continue;
            if (aura.source_guid.starts_with("Player-") || aura.source_guid.starts_with("Pet-")) continue;
            const auto who = player(aura.target_guid);
            if (!who || nameOf(aura.spell_id).empty()) continue;
            const std::pair key(aura.spell_id, *who);
            const double t = seconds(aura.timestamp_ms);
            if (aura.event_type == AuraEventType::Applied || aura.event_type == AuraEventType::AppliedDose) {
                const auto [climb, first] = climbing.try_emplace(key, Climb{t, t, *who});
                if (!first && t - climb->second.until > kNextStack) {
                    climbs_[nameOf(aura.spell_id)].push_back(climb->second);
                    climb->second.from = t;
                }
                climb->second.until = t;
            }
            if (aura.event_type == AuraEventType::Applied) {
                on[key] = {t, std::nullopt, *who, aura.spell_id, data_.npcIdOf(aura.source_guid), isBoss(aura.source_guid), place++};
            } else if (aura.event_type == AuraEventType::Removed) {
                const auto it = on.find(key);
                if (it == on.end()) continue;
                it->second.until = t;
                debuffs_[nameOf(aura.spell_id)].push_back(it->second);
                on.erase(it);
            }
        }
        for (const auto& [key, still] : on) debuffs_[nameOf(key.first)].push_back(still);
        for (const auto& [key, climb] : climbing) climbs_[nameOf(key.first)].push_back(climb);
        for (auto& [name, list] : climbs_) std::ranges::stable_sort(list, {}, &Climb::from);
        for (auto& [name, list] : debuffs_) std::ranges::sort(list, {}, [](const Debuff& d) { return std::pair(d.from, d.place); });
    }

    void readHits() {
        std::unordered_map<uint32_t, bool> enemies;
        for (const CombatEvent& hit : data_.combatEvents) {
            if (hit.event_type != CombatEventType::DamageDealt || hit.timestamp_ms < 0) continue;
            const auto who = player(guidInterner().lookup(hit.target_guid_id));
            if (!who) continue;
            const std::string_view from = guidInterner().lookup(hit.source_guid_id);
            if (from.starts_with("Player-") || from.starts_with("Pet-")) continue;
            const double t = seconds(hit.timestamp_ms);
            if (hit.spell_id <= 1) {
                if (isEnemy(from) && !isBoss(from)) ++swings_[data_.npcIdOf(from)][roleOf(out_.people[*who].spec) == Role::Tank];
            } else if ((hit.flags & CombatEventFlags::Periodic) == 0 && !nameOf(hit.spell_id).empty()) {
                hits_[nameOf(hit.spell_id)].push_back({t, *who, hit.spell_id});
            }
        }
        for (auto& [name, list] : hits_) std::ranges::stable_sort(list, {}, &Hit::t);
    }

    // ---- What it means ----------------------------------------------------------------------------------------------

    // The boss's cast that brings what came at these times: most of them came the same time after it began or ended,
    // and most of its casts brought it. Of several the one it came closest to.
    std::optional<Link> cause(const std::vector<Wave>& waves, double soon, double even = kSameDelay) const {
        std::map<std::string, std::vector<size_t>> kinds;
        for (size_t i = 0; i < casts_.size(); ++i) kinds[casts_[i].name].push_back(i);
        std::optional<Link> best;
        double closest = 0;
        for (const auto& [name, list] : kinds) {
            for (const bool fromEnd : {false, true}) {
                std::vector<std::pair<double, size_t>> delays(waves.size(), {0, casts_.size()});
                std::vector<double> known;
                for (size_t w = 0; w < waves.size(); ++w) {
                    for (const size_t c : list) {
                        if (casts_[c].begins <= waves[w].t + kOneWave) delays[w] = {waves[w].t - (fromEnd ? casts_[c].ends : casts_[c].begins), c};
                    }
                    if (delays[w].second < casts_.size()) known.push_back(delays[w].first);
                }
                if (known.empty()) continue;
                const double usual = median(known);
                Link link{name, std::vector<std::optional<size_t>>(waves.size())};
                std::set<size_t> bringing;
                size_t explained = 0;
                for (size_t w = 0; w < waves.size(); ++w) {
                    const auto [delay, c] = delays[w];
                    if (c == casts_.size() || std::abs(delay - usual) > even || waves[w].t > casts_[c].ends + soon) continue;
                    link.cast[w] = c;
                    bringing.insert(c);
                    ++explained;
                }
                if (static_cast<double>(explained) < kMostly * static_cast<double>(waves.size())) continue;
                if (static_cast<double>(bringing.size()) < kMostly * static_cast<double>(list.size())) continue;
                if (best && std::abs(usual) >= closest) continue;
                closest = std::abs(usual);
                best = std::move(link);
            }
        }
        return best;
    }

    // The groups these people are from, when the game could have picked any of them; none when it is always a tank
    std::vector<std::string> poolOf(const std::set<size_t>& people) const {
        std::set<Role> roles;
        for (const size_t p : people) roles.insert(roleOf(out_.people[p].spec));
        if (roles.empty() || (roles.size() == 1 && roles.contains(Role::Tank))) return {};
        if (roles.size() == 4) return {"everyone"};
        std::vector<std::string> pool;
        for (const Role role : roles) pool.emplace_back(groupOf(role));
        return pool;
    }

    // Where somebody stood. When they are thrown away with what happens, that is where they were before; while they fly
    // they stand nowhere.
    std::optional<Spot> was(size_t who, double t) const {
        const PullSketch::Thrown* throws = throwAt(out_, t);
        if (throws && t > throws->from + kOneHit) return std::nullopt;
        return whereWas(out_.people[who].track, throws ? throws->from : t);
    }

    // Lines between people that mustn't cross. The game links them in the order it puts the debuff on them, each to the
    // next and the last to the first, and it links people who stand across from each other. So a debuff is of that sort
    // when the ring in that order is all knots as it comes, has none left as it goes, and goes from all of them at once.
    void linkTasks() {
        const auto spotsAt = [&](const std::vector<Debuff>& list, const Wave& wave, auto when) {
            std::vector<Spot> spots;
            for (const size_t i : wave.ones) {
                if (const auto at = was(list[i].who, when(list[i]))) spots.push_back(*at);
            }
            return spots;
        };
        for (const auto& [name, list] : debuffs_) {
            const std::vector<Wave> waves = wavesOf(list, kOneWave, [](const Debuff& d) { return d.from; });
            const auto isRing = [&](const Wave& wave) {
                if (wave.ones.size() < kFewestLinked) return false;
                double first = 1e9, last = 0;
                for (const size_t i : wave.ones) {
                    if (!list[i].until) return false;
                    first = (std::min)(first, *list[i].until);
                    last = (std::max)(last, *list[i].until);
                }
                if (last - first > kAllAtOnce) return false;
                const std::vector<Spot> came = spotsAt(list, wave, [](const Debuff& d) { return d.from; });
                const std::vector<Spot> went = spotsAt(list, wave, [](const Debuff& d) { return *d.until; });
                return came.size() == wave.ones.size() && went.size() == came.size() && crossingsOf(came).size() >= came.size() && crossingsOf(went).size() <= 1;
            };
            if (std::ranges::none_of(waves, isRing)) continue;
            const auto link = cause(waves, kLinksAfter);
            if (!link) continue;
            linked_.insert(name);
            std::set<size_t> all;
            for (const Debuff& d : list) all.insert(d.who);
            const std::vector<std::string> pool = poolOf(all);
            for (size_t w = 0; w < waves.size(); ++w) {
                if (!link->cast[w]) continue;
                Cast& cast = casts_[*link->cast[w]];
                for (const size_t i : waves[w].ones) {
                    const Debuff& d = list[i];
                    Task task{.does = Does::Linked, .name = name == cast.name ? std::string() : name, .person = d.who, .pool = pool, .debuff = d.spell};
                    if (d.until) {
                        task.lasts = tenth(*d.until - d.from);
                        task.by = *d.until - cast.begins;
                        task.until = task.by + 1;
                        if (!diedAround(d.who, *d.until)) task.spot = was(d.who, *d.until);
                    }
                    cast.tasks.push_back(std::move(task));
                }
            }
        }
    }

    // A debuff on a few of them: each took it somewhere, and that is where they were when it ran out. When they mostly
    // were there already, it was for them to stand right before the cast.
    void debuffTasks() {
        for (const auto& [name, list] : debuffs_) {
            if (linked_.contains(name)) continue;
            const std::vector<Wave> waves = wavesOf(list, kOneWave, [](const Debuff& d) { return d.from; });
            std::vector<double> lasts;
            for (const Debuff& d : list) {
                if (d.until) lasts.push_back(*d.until - d.from);
            }
            const double usual = median(lasts);
            const auto wide = [&](const Wave& wave) {
                std::set<size_t> people;
                for (const size_t i : wave.ones) people.insert(list[i].who);
                return static_cast<double>(people.size()) >= (std::max)(2.0, kEveryone * alive(wave.t));
            };
            if (lasts.empty() || usual < kShortest || usual > kLongest) continue;
            if (2 * std::ranges::count_if(waves, wide) >= static_cast<std::ptrdiff_t>(waves.size())) continue;
            // One that ends when somebody does something about it, and that mostly comes on far fewer people than it can,
            // is what they get for being in the wrong place. Only when many get it at once was it for them to go somewhere.
            const auto even = std::ranges::count_if(lasts, [&](double s) { return std::abs(s - usual) <= kSameDelay; });
            const size_t most = std::ranges::max(waves, {}, [](const Wave& w) { return w.ones.size(); }).ones.size();
            const auto stray = [&](const Wave& wave) { return 2 * wave.ones.size() < most; };
            const bool strays = static_cast<double>(even) < kMostly * static_cast<double>(lasts.size()) &&
                                2 * std::ranges::count_if(waves, stray) > static_cast<std::ptrdiff_t>(waves.size());
            auto link = cause(waves, kSoonAfter);
            if (!link) link = ownCasts(name, list, waves);
            // Once is no rule, unless it is plainly the same thing
            if (!link || (waves.size() == 1 && link->name != name && !list.front().fromBoss)) continue;
            linked_.insert(name);

            // Who put it there may make it something else to do
            std::map<uint32_t, std::map<size_t, std::vector<const Debuff*>>> kinds;     // by cast
            for (size_t w = 0; w < waves.size(); ++w) {
                if (!link->cast[w] || wide(waves[w]) || (strays && stray(waves[w]))) continue;
                for (const size_t i : waves[w].ones) kinds[list[i].from_][*link->cast[w]].push_back(&list[i]);
            }
            for (const auto& [npc, byCast] : kinds) {
                debuffTask(kinds.size() > 1 ? kindName(npc, kinds) : name == link->name ? std::string() : name, byCast);
            }
        }
    }

    // What a creature of the boss's puts on people without the boss casting anything. When it always takes as many of them,
    // three or more, and they mostly go somewhere with it, it is as good as a cast of the boss's own. What adds do as they
    // like isn't.
    std::optional<Link> ownCasts(const std::string& name, const std::vector<Debuff>& list, const std::vector<Wave>& waves) {
        const size_t many = waves.front().ones.size();
        if (out_.units.empty() || waves.size() < 2 || many < kMarked || std::ranges::contains(casts_, name, &Cast::name)) return std::nullopt;
        if (std::ranges::any_of(waves, [&](const Wave& w) { return w.ones.size() != many; })) return std::nullopt;
        if (std::ranges::any_of(list, [&](const Debuff& d) { return d.fromBoss || d.from_ == 0 || d.from_ != list.front().from_; })) return std::nullopt;
        std::vector<double> ways;
        for (const Debuff& d : list) {
            const auto came = was(d.who, d.from), went = d.until ? was(d.who, *d.until) : std::nullopt;
            if (came && went) ways.push_back(apart(*came, *went));
        }
        if (ways.empty() || median(ways) <= kWentAway) return std::nullopt;
        Link link{name, {}};
        for (const Wave& wave : waves) {
            link.cast.push_back(casts_.size());
            casts_.push_back({0, wave.t, wave.t, name, {list.front().spell}, {}});
        }
        return link;
    }

    // Creatures of one name that do it are told apart by a letter: those with the most people first
    template <typename Kinds>
    std::string kindName(uint32_t npc, const Kinds& kinds) {
        const std::string name = npcName(npc);
        const auto count = [](const auto& byCast) {
            size_t sum = 0;
            for (const auto& [cast, list] : byCast) sum += list.size();
            return sum;
        };
        const size_t mine = count(kinds.at(npc));
        int before = 0, same = 0;
        for (const auto& [other, byCast] : kinds) {
            if (npcName(other) != name) continue;
            ++same;
            const size_t its = count(byCast);
            before += its > mine || (its == mine && other < npc);
        }
        if (same < 2) return name;
        return (name.empty() ? "" : name + " ") + static_cast<char>('A' + (std::min)(before, 25));
    }

    // Two melee and two others every time: more than luck when the game would hardly pick that way by itself
    bool meleeApart(const std::map<size_t, std::vector<const Debuff*>>& byCast) const {
        constexpr double kLuck = 0.02;
        double melee = 0, others = 0;
        for (const auto& person : out_.people) {
            const Role role = roleOf(person.spec);
            (role == Role::Melee ? melee : others) += role != Role::Tank;
        }
        std::optional<std::pair<size_t, size_t>> split;
        for (const auto& [cast, list] : byCast) {
            std::set<size_t> people;
            for (const Debuff* d : list) people.insert(d->who);
            if (std::ranges::any_of(people, [&](size_t p) { return roleOf(out_.people[p].spec) == Role::Tank; })) return false;
            const size_t close = static_cast<size_t>(std::ranges::count_if(people, [&](size_t p) { return roleOf(out_.people[p].spec) == Role::Melee; }));
            const std::pair now{close, people.size() - close};
            if (split && *split != now) return false;
            split = now;
        }
        if (!split || split->first == 0 || split->second == 0) return false;
        const auto ways = [](double of, size_t pick) {
            double n = 1;
            for (size_t i = 0; i < pick; ++i) n *= (std::max)(of - static_cast<double>(i), 0.0) / static_cast<double>(i + 1);
            return n;
        };
        const double once = ways(melee, split->first) * ways(others, split->second) / (std::max)(ways(melee + others, split->first + split->second), 1.0);
        return std::pow(once, static_cast<double>(byCast.size()) - 1) < kLuck;
    }

    void debuffTask(const std::string& called, const std::map<size_t, std::vector<const Debuff*>>& byCast) {
        std::set<size_t> all;
        std::vector<double> ways, fromBoss;
        for (const auto& [c, list] : byCast) {
            for (const Debuff* d : list) {
                all.insert(d->who);
                if (!d->until) continue;
                const auto came = was(d->who, d->from), went = was(d->who, *d->until);
                if (came && went) ways.push_back(apart(*came, *went));
                const auto boss = whereWas(out_.units[casts_[c].by].track, *d->until);
                if (went && boss) fromBoss.push_back(apart(*went, *boss));
            }
        }
        const bool tanks = std::ranges::all_of(all, [&](size_t p) { return roleOf(out_.people[p].spec) == Role::Tank; });
        if (tanks && median(fromBoss) < kByTheBoss) return;
        const bool bait = !ways.empty() && median(ways) <= kWentAway;
        const bool split = meleeApart(byCast);
        const auto poolFor = [&](size_t who) {
            if (!split) return poolOf(all);
            const auto close = [&](size_t p) { return roleOf(out_.people[p].spec) == Role::Melee; };
            std::set<size_t> alike;
            for (const size_t p : all) {
                if (close(p) == close(who)) alike.insert(p);
            }
            return poolOf(alike);
        };
        for (const auto& [c, list] : byCast) {
            Cast& cast = casts_[c];
            std::map<size_t, const Debuff*> longest;     // the game may make several of one
            for (const Debuff* d : list) {
                const Debuff*& one = longest[d->who];
                if (!one || d->until.value_or(1e9) > one->until.value_or(1e9)) one = d;
            }
            std::vector<Task> tasks;
            for (const auto& [who, debuff] : longest) {
                Task task{.does = bait ? Does::Bait : Does::Debuff, .name = called, .person = who, .pool = poolFor(who), .debuff = debuff->spell};
                const double ends = debuff->until.value_or(cast.ends);
                if (debuff->until) task.lasts = std::round((ends - debuff->from) * 10) / 10;
                if (bait) {
                    task.by = 0;
                    task.until = (std::max)(cast.ends, ends) - cast.begins;
                    task.spot = was(who, cast.begins);
                } else if (debuff->until && !diedAround(who, ends)) {
                    task.by = ends - cast.begins;
                    task.until = task.by + 1;
                    task.spot = was(who, ends);
                }
                tasks.push_back(std::move(task));
            }
            takeOver(cast, std::move(tasks));
        }
    }

    // Two debuffs that are on the same people until the same moment are one thing to do
    static void takeOver(Cast& cast, std::vector<Task> tasks) {
        const auto same = [](const Task& a, const Task& b) { return a.debuff != 0 && a.person == b.person && a.spot.has_value() == b.spot.has_value() && std::abs(a.by - b.by) < 1; };
        const size_t before = cast.tasks.size();
        for (Task& task : tasks) {
            const auto known = cast.tasks.begin() + static_cast<std::ptrdiff_t>(before);
            if (std::none_of(cast.tasks.begin(), known, [&](const Task& t) { return same(t, task); })) cast.tasks.push_back(std::move(task));
        }
    }

    struct Stay {
        double from, until;
        size_t who;
        Spot at;
    };

    // The place somebody didn't leave all this time
    std::optional<Spot> stoodAt(size_t who, double from, double until) const {
        std::vector<Spot> spots;
        for (int i = 0; i < 9; ++i) {
            if (const auto at = was(who, from + 0.5 + i * (until - from - 1) / 8)) spots.push_back(*at);
        }
        if (spots.size() < 6 || std::ranges::any_of(spots, [&](const Spot& s) { return apart(s, spots.front()) > kStill; })) return std::nullopt;
        return middleOf(spots);
    }

    // A debuff that grows for as long as somebody stands in something, and stays on them when they leave. The same few
    // places every time are for people to stand in, and as it grows they take turns: each turn is a job.
    void turnTasks() {
        for (const auto& [name, list] : climbs_) {
            if (linked_.contains(name)) continue;
            std::vector<Stay> stays;
            std::vector<Wave> rounds;        // a turn begins soon after the cast, or while or soon after somebody has theirs
            size_t lasting = 0;
            double last = 0;
            for (const Climb& climb : list) {
                if (climb.until - climb.from < kStays) continue;
                if (++lasting == 1 || climb.from - last > kGatherIn) rounds.push_back({climb.from, {}});
                last = (std::max)(last, climb.until);
                const auto at = stoodAt(climb.who, climb.from, climb.until);
                if (!at) continue;
                rounds.back().ones.push_back(stays.size());
                stays.push_back({climb.from, climb.until, climb.who, *at});
            }
            if (stays.size() < 2 || static_cast<double>(stays.size()) < kMostly * static_cast<double>(lasting)) continue;

            size_t again = 0;                // turns in a place that somebody takes in another round too
            for (const Wave& round : rounds) {
                again += std::ranges::count_if(round.ones, [&](size_t s) {
                    return std::ranges::any_of(rounds, [&](const Wave& other) {
                        return &other != &round && std::ranges::any_of(other.ones, [&](size_t o) { return apart(stays[o].at, stays[s].at) <= kOneSpot; });
                    });
                });
            }
            if (rounds.size() < 2 || static_cast<double>(again) < kMostly * static_cast<double>(stays.size())) continue;
            const auto link = cause(rounds, kGatherIn);
            if (!link) continue;
            for (size_t r = 0; r < rounds.size(); ++r) {
                if (!link->cast[r]) continue;
                Cast& cast = casts_[*link->cast[r]];
                for (const size_t s : rounds[r].ones) {
                    cast.tasks.push_back({.does = Does::Soak, .name = name == cast.name ? std::string() : name, .person = stays[s].who,
                                          .by = stays[s].from - cast.begins, .until = stays[s].until - cast.begins, .spot = stays[s].at});
                }
            }
        }
    }

    // A debuff somebody has for as long as they stand in something. When that is mostly people who come to it soon after
    // a cast and stay, they are meant to; when it is people who run through, they aren't.
    void standTasks() {
        for (const auto& [name, list] : debuffs_) {
            if (linked_.contains(name)) continue;
            std::vector<Stay> stays;
            double all = 0, stood = 0;
            for (const Debuff& d : list) {
                if (!d.until) continue;
                const double lasts = *d.until - d.from;
                all += lasts;
                if (lasts < kStays) continue;
                const auto at = stoodAt(d.who, d.from, *d.until);
                if (!at) continue;
                stays.push_back({d.from, *d.until, d.who, *at});
                stood += lasts;
            }
            if (stays.size() < 2 || stood < kMostly * all) continue;

            std::map<std::string, std::vector<size_t>> kinds;
            for (size_t i = 0; i < casts_.size(); ++i) kinds[casts_[i].name].push_back(i);
            std::vector<std::pair<size_t, size_t>> best;     // cast, stay
            for (const auto& [kind, casts] : kinds) {
                std::vector<std::pair<size_t, size_t>> after;
                std::set<size_t> bringing;
                for (size_t s = 0; s < stays.size(); ++s) {
                    std::optional<size_t> last;
                    for (const size_t c : casts) {
                        if (casts_[c].ends <= stays[s].from + kOneWave) last = c;
                    }
                    if (!last || stays[s].from - casts_[*last].ends > kStepsIn) continue;
                    after.emplace_back(*last, s);
                    bringing.insert(*last);
                }
                if (static_cast<double>(bringing.size()) < kMostly * static_cast<double>(casts.size())) continue;
                if (static_cast<double>(after.size()) >= kMostly * static_cast<double>(stays.size()) && after.size() > best.size()) best = std::move(after);
            }
            std::map<size_t, std::vector<size_t>> byCast;
            for (const auto& [c, s] : best) byCast[c].push_back(s);
            for (auto& [c, left] : byCast) {
                std::ranges::stable_sort(left, {}, [&](size_t s) { return stays[s].from; });
                while (!left.empty()) {
                    // Whoever stands there first; those who come to help or to take over are another matter
                    const Stay first = stays[left.front()];
                    casts_[c].tasks.push_back({.does = Does::Soak, .person = first.who, .by = first.from - casts_[c].begins,
                                               .until = (std::max)(first.until, first.from + 1) - casts_[c].begins, .spot = first.at});
                    std::erase_if(left, [&](size_t s) { return apart(stays[s].at, first.at) <= kOneSpot || stays[s].who == first.who; });
                }
            }
        }
    }

    // People hit at once while they stand together and others don't, right when a cast ends or a debuff it brought runs
    // out. The game's data may say that it is one, or that it is something else.
    void soakTasks() {
        for (const auto& [name, list] : hits_) {
            auto said = PullInfo::Soak::Unknown;
            for (const Hit& hit : list) {
                if (said == PullInfo::Soak::Unknown) said = info_.soak(hit.spell);
            }
            if (said == PullInfo::Soak::No) continue;
            const std::vector<Wave> waves = wavesOf(list, kOneHit, [](const Hit& h) { return h.t; });
            struct Burst {
                std::vector<std::pair<size_t, Spot>> people;
                bool everyone = false;
            };
            std::vector<Burst> bursts;
            int together = 0, wide = 0;
            for (const Wave& wave : waves) {
                Burst burst;
                std::set<size_t> people;
                for (const size_t i : wave.ones) people.insert(list[i].who);
                for (const size_t p : people) {
                    if (const auto at = was(p, wave.t)) burst.people.emplace_back(p, *at);
                }
                burst.everyone = alive(wave.t) - static_cast<int>(people.size()) < 2;
                wide += burst.everyone;
                together += !burst.everyone && burst.people.size() >= 3 && farthest(burst.people) <= kTogether;
                bursts.push_back(std::move(burst));
            }
            const int count = static_cast<int>(bursts.size());
            if (said != PullInfo::Soak::Yes && (together < 2 || together < 0.75 * count || wide * 2 >= count)) continue;

            std::vector<std::optional<size_t>> from(waves.size());
            if (const auto link = cause(waves, kSoonAfter)) {
                from = link->cast;
            } else {
                size_t explained = 0;
                for (size_t w = 0; w < waves.size(); ++w) {
                    from[w] = debuffEnding(waves[w].t);
                    explained += from[w].has_value();
                }
                if (static_cast<double>(explained) < kMostly * static_cast<double>(waves.size())) continue;
            }
            for (size_t w = 0; w < waves.size(); ++w) {
                if (!from[w] || bursts[w].people.empty() || (bursts[w].everyone && said != PullInfo::Soak::Yes)) continue;
                Cast& cast = casts_[*from[w]];
                const double by = waves[w].t - cast.begins;
                std::vector<std::pair<size_t, Spot>> left = bursts[w].people;
                // Whoever brings it has their own job
                std::erase_if(left, [&](const auto& one) {
                    return std::ranges::any_of(cast.tasks, [&](const Task& t) { return t.debuff != 0 && t.person == one.first && std::abs(t.by - by) <= kOneHit; });
                });
                if (left.empty()) continue;
                // Most of the raid in one place is everyone
                if (static_cast<double>(left.size()) >= kEveryone * alive(waves[w].t) && farthest(left) <= kTogether) {
                    std::vector<Spot> spots;
                    for (const auto& one : left) spots.push_back(one.second);
                    cast.tasks.push_back(gathering(spots, by));
                    continue;
                }
                for (const auto& [who, at] : left) cast.tasks.push_back({.does = Does::Soak, .person = who, .by = by, .until = by + 1, .spot = at});
            }
        }
    }

    // Everybody in the place these were hit in, as wide as nearly all of them stood
    static Task gathering(const std::vector<Spot>& spots, double by) {
        const Spot middle = middleOf(spots);
        std::vector<double> out;
        for (const Spot& s : spots) out.push_back(apart(s, middle));
        std::ranges::sort(out);
        return {.does = Does::Everyone, .by = by, .until = by + 1, .spot = middle, .size = std::ceil(out[(out.size() - 1) * 9 / 10])};
    }

    // How much of the raid stands in one place
    double inOnePlace(double t) const {
        std::vector<Spot> spots;
        for (size_t p = 0; p < out_.people.size(); ++p) {
            if (const auto at = was(p, t)) spots.push_back(*at);
        }
        size_t most = 0;
        for (const Spot& middle : spots) {
            most = (std::max)(most, static_cast<size_t>(std::ranges::count_if(spots, [&](Spot s) { return apart(s, middle) <= kReach; })));
        }
        return static_cast<double>(most) / (std::max)(1, alive(t));
    }

    // A hit that nearly everybody takes says nothing by itself. When they come together for it each time, out of having
    // been apart when the cast began, that is what the cast is about.
    void gatherTasks() {
        for (const auto& [name, list] : hits_) {
            const std::vector<Wave> waves = wavesOf(list, kOneHit, [](const Hit& h) { return h.t; });
            if (waves.size() < 2) continue;
            const auto link = cause(waves, kGatherIn);
            if (!link) continue;
            size_t came = 0;
            std::vector<std::pair<size_t, Task>> tasks;
            for (size_t w = 0; w < waves.size(); ++w) {
                if (!link->cast[w]) continue;
                const Cast& cast = casts_[*link->cast[w]];
                std::set<size_t> hit;
                for (const size_t i : waves[w].ones) hit.insert(list[i].who);
                if (static_cast<double>(hit.size()) < kEveryone * alive(waves[w].t)) continue;
                std::vector<Spot> spots;
                for (const size_t p : hit) {
                    if (const auto at = was(p, waves[w].t)) spots.push_back(*at);
                }
                if (spots.empty()) continue;
                const double by = waves[w].t - cast.begins;
                tasks.emplace_back(*link->cast[w], gathering(spots, by));
                came += inOnePlace(waves[w].t) >= kEveryone && inOnePlace(cast.begins) < kEveryone;
            }
            if (tasks.size() < 2 || static_cast<double>(came) < kMostly * static_cast<double>(waves.size())) continue;
            for (auto& [c, task] : tasks) {
                if (std::ranges::contains(casts_[c].tasks, Does::Everyone, &Task::does)) continue;
                casts_[c].tasks.push_back(std::move(task));
            }
        }
    }

    static double farthest(const std::vector<std::pair<size_t, Spot>>& people) {
        std::vector<Spot> spots;
        for (const auto& one : people) spots.push_back(one.second);
        const Spot middle = middleOf(spots);
        double most = 0;
        for (const Spot& s : spots) most = (std::max)(most, apart(s, middle));
        return most;
    }

    std::optional<size_t> debuffEnding(double t) const {
        for (size_t c = 0; c < casts_.size(); ++c) {
            for (const Task& task : casts_[c].tasks) {
                if (task.does == Does::Debuff && task.spot && std::abs(casts_[c].begins + task.by - t) <= kOneHit) return c;
            }
        }
        return std::nullopt;
    }

    // A few big adds that mostly hit tanks: somebody holds each of them somewhere
    void holdTasks() {
        struct Big {
            std::string_view guid;
            double seen;
        };
        std::map<uint32_t, std::vector<Big>> kinds;
        for (const auto& [guid, track] : tracks_) {
            if (isBoss(guid) || track.empty() || track.back().t < 0) continue;
            const auto hits = swings_.find(data_.npcIdOf(guid));
            if (hits == swings_.end()) continue;
            const size_t all = hits->second[0] + hits->second[1];
            if (all < kHeldHits || static_cast<double>(hits->second[1]) < kEveryone * static_cast<double>(all)) continue;
            const double seen = (std::max)(0.0, track.front().t);
            if (track.back().t - seen >= kHeldFor) kinds[hits->first].push_back({guid, seen});
        }
        for (auto& [npc, list] : kinds) {
            std::ranges::stable_sort(list, {}, [](const Big& b) { return std::pair(b.seen, b.guid); });
            const auto waves = wavesOf(list, kAddsAfter, [](const Big& b) { return b.seen; });
            if (std::ranges::any_of(waves, [](const Wave& w) { return w.ones.size() >= kCrowd; })) continue;
            const auto link = cause(waves, kAddsAfter, kAddDelay);
            if (!link) continue;
            for (size_t w = 0; w < waves.size(); ++w) {
                if (!link->cast[w]) continue;
                Cast& cast = casts_[*link->cast[w]];
                for (const size_t i : waves[w].ones) {
                    const size_t index = unitOf(list[i].guid, false);
                    PullSketch::Unit& unit = out_.units[index];
                    unit.after = link->cast[w];
                    unit.held = usualPlace(unit.track);
                    cast.tasks.push_back({.does = Does::Add, .name = npcName(npc), .unit = index, .by = list[i].seen - cast.begins, .spot = unit.held});
                }
            }
        }
    }

    // Where the boss stood for what goes out from there. And what hits everyone, when nothing in the log says what to do
    void castTasks() {
        for (Cast& cast : casts_) {
            const BossAbility& known = ability(spellOf(cast));
            if (known.onTheSpot) cast.tasks.push_back({.does = Does::Boss, .unit = cast.by, .by = 0, .spot = whereWas(out_.units[cast.by].track, cast.ends)});
            else if (known.forEveryone && cast.tasks.empty()) cast.tasks.push_back({.does = Does::Everyone, .by = cast.ends - cast.begins});
        }
    }

    // Everybody straight away from one point, the boss or the middle of the room, is a knock. Anything else that moves
    // them all at once (a new room, a pull) is not.
    void throwTasks() {
        for (const PullSketch::Thrown& one : out_.thrown) {
            Cast* cast = nullptr;
            const auto off = [&](const Cast& c) { return std::abs(c.ends - one.from); };
            for (Cast& c : casts_) {
                if (off(c) <= kThrowsAfter && (!cast || off(c) < off(*cast))) cast = &c;
            }
            if (!cast) continue;
            std::vector<std::pair<Spot, Spot>> ways;
            std::vector<double> yards;
            for (const PullSketch::Person& person : out_.people) {
                const auto was = whereWas(person.track, one.from), is = whereWas(person.track, one.until);
                if (!was || !is || apart(*was, *is) < kFlung * kFlight) continue;
                ways.emplace_back(*was, *is);
                yards.push_back(apart(*was, *is));
            }
            if (ways.size() < kCrowd) continue;
            const auto beside = [&](Spot from) {         // degrees, for most of them
                std::vector<double> angles;
                for (const auto& [was, is] : ways) {
                    if (apart(from, was) < 2) continue;  // from the very middle every way is out
                    const double turn = std::atan2(is.east - was.east, is.north - was.north) - std::atan2(was.east - from.east, was.north - from.north);
                    angles.push_back(std::abs(std::remainder(turn, 2 * std::numbers::pi)) * 180 / std::numbers::pi);
                }
                return angles.size() < kCrowd ? 180.0 : median(std::move(angles));
            };
            Task knock{.does = Does::Knock, .by = (std::max)(0.0, one.from - cast->begins), .until = one.until - cast->begins, .spot = Spot{}, .thrown = median(std::move(yards))};
            double best = beside({});
            if (const auto boss = whereWas(out_.units[cast->by].track, one.from); boss && beside(*boss) <= best + 2) {
                best = beside(*boss);
                knock.unit = cast->by;
                knock.spot = boss;
            }
            if (best <= kStraight) cast->tasks.push_back(std::move(knock));
        }
    }

    // ---- Stages -----------------------------------------------------------------------------------------------------

    void readStages() {
        if (!info_.set.empty()) out_.stages = info_.set;
        else if (!info_.signs.empty()) stagesBySigns();
        else if (info_.chapters.size() > 1) stagesByChapters();
        std::ranges::stable_sort(out_.stages, {}, &PullInfo::Stage::at);
        std::vector<PullInfo::Stage> kept;
        for (PullInfo::Stage& stage : out_.stages) {
            stage.at = (std::max)(0.0, stage.at);
            if (stage.at >= out_.seconds) continue;
            if (!kept.empty() && (kept.back().name == stage.name || stage.at - kept.back().at < 0.1)) continue;
            kept.push_back(std::move(stage));
        }
        // One stage from start to end says nothing
        out_.stages = kept.size() > 1 || !info_.set.empty() ? std::move(kept) : std::vector<PullInfo::Stage>();
    }

    void stagesBySigns() {
        using On = PullInfo::Sign::On;
        std::vector<PullInfo::Stage> found{info_.first};
        found.front().at = 0;
        for (const PullInfo::Sign& sign : info_.signs) {
            std::vector<double> times;
            if (sign.on == On::Cast || sign.on == On::CastStart) {
                for (const SpellCastEvent& cast : data_.spellCastEvents) {
                    if (cast.spell_id != sign.spell || !isEnemy(cast.actor_guid) || (sign.on == On::Cast && cast.cancelled)) continue;
                    times.push_back(sign.on == On::Cast ? seconds(cast.end_timestamp_ms) : beginOf(cast));
                }
            } else {
                const AuraEventType wanted = sign.on == On::Gained ? AuraEventType::Applied : AuraEventType::Removed;
                for (const AuraEvent& aura : data_.auraEvents) {
                    if (aura.spell_id == sign.spell && aura.event_type == wanted && isEnemy(aura.target_guid)) times.push_back(seconds(aura.timestamp_ms));
                }
            }
            std::ranges::sort(times);
            for (const double t : times) {
                PullInfo::Stage stage = sign.stage;
                stage.at = t + sign.plus;
                found.push_back(std::move(stage));
                if (sign.firstOnly) break;
            }
        }
        out_.stages = std::move(found);
    }

    void stagesByChapters() {
        struct Clue {
            double t;
            size_t chapter;
            bool cast;
        };
        const auto chapterOf = [&](const std::string& name) -> std::optional<size_t> {
            for (size_t i = 0; i < info_.chapters.size(); ++i) {
                if (info_.chapters[i].only.contains(name)) return i;
            }
            return std::nullopt;
        };
        std::vector<Clue> clues;
        for (const Cast& cast : casts_) {
            if (const auto chapter = chapterOf(cast.name)) clues.push_back({cast.begins, *chapter, true});
        }
        for (const auto& [name, list] : debuffs_) {
            if (const auto chapter = chapterOf(name)) clues.push_back({list.front().from, *chapter, false});
        }
        for (const auto& [name, list] : hits_) {
            if (const auto chapter = chapterOf(name)) clues.push_back({list.front().t, *chapter, false});
        }
        std::ranges::stable_sort(clues, {}, &Clue::t);
        const auto begin = [&](size_t chapter, double t) {
            out_.stages.push_back({t, info_.chapters[chapter].name, info_.chapters[chapter].phase});
        };
        std::optional<size_t> now;
        std::set<size_t> seen;
        double last = 0;                 // when the stage that is on last did something only it does
        for (const Clue& clue : clues) {
            if (now && clue.chapter == *now) {
                if (clue.cast) last = clue.t;
                continue;
            }
            // What lies on the floor or runs out later says nothing of a stage that was there before
            if (!clue.cast && seen.contains(clue.chapter)) continue;
            if (!now) {
                begin(0, 0);
                if (clue.chapter == 0) {
                    now = 0;
                    seen.insert(0);
                    last = clue.t;
                    continue;
                }
            }
            // It began with whatever the boss did first after that
            double at = clue.t;
            for (const Cast& cast : casts_) {
                if (cast.begins > last && cast.begins < clue.t && (!now || chapterOf(cast.name) != now)) {
                    at = cast.begins;
                    break;
                }
            }
            begin(clue.chapter, at);
            now = clue.chapter;
            seen.insert(clue.chapter);
            last = clue.t;
        }
    }

    // ---- All of it --------------------------------------------------------------------------------------------------

    uint32_t spellOf(const Cast& cast) {
        // The one the game's own texts are about, or else the one that takes longest to cast
        const auto worth = [&](uint32_t spell) {
            const BossAbility& a = ability(spell);
            return std::pair(a.needs != Needs::Unknown, a.seconds);
        };
        uint32_t best = cast.spells.front();
        for (const uint32_t spell : cast.spells) {
            if (worth(spell) > worth(best)) best = spell;
        }
        return best;
    }

    // Each time in the order that puts everybody's spot closest to where that number was the first time with all of them
    void putInOrder() {
        std::map<std::tuple<std::string, Does, std::string>, std::vector<size_t>> kinds;     // casts
        for (size_t c = 0; c < casts_.size(); ++c) {
            for (const Task& task : casts_[c].tasks) {
                std::vector<size_t>& casts = kinds[{casts_[c].name, task.does, task.name}];
                if (casts.empty() || casts.back() != c) casts.push_back(c);
            }
        }
        for (const auto& [kind, casts] : kinds) {
            if (std::get<Does>(kind) == Does::Linked) continue;     // they are linked in the order they are in
            const auto mine = [&](const Task& task) { return task.does == std::get<Does>(kind) && task.name == std::get<2>(kind); };
            std::vector<Spot> first;
            for (const size_t c : casts) {
                std::vector<Spot> spots;
                for (const Task& task : casts_[c].tasks) {
                    if (mine(task) && task.spot) spots.push_back(*task.spot);
                }
                if (spots.size() > first.size()) first = std::move(spots);
            }
            // Clockwise from the north
            std::ranges::stable_sort(first, {}, [](const Spot& s) {
                const double angle = std::atan2(s.east, s.north);
                return angle < 0 ? angle + 2 * std::numbers::pi : angle;
            });
            for (const size_t c : casts) {
                std::vector<Task>& tasks = casts_[c].tasks;
                std::vector<size_t> places;
                std::vector<Task> its;
                for (size_t i = 0; i < tasks.size(); ++i) {
                    if (!mine(tasks[i])) continue;
                    places.push_back(i);
                    its.push_back(tasks[i]);
                }
                std::vector<std::tuple<double, size_t, size_t>> ways;    // yards, whose, to which
                for (size_t i = 0; i < its.size(); ++i) {
                    for (size_t k = 0; its[i].spot && k < first.size(); ++k) ways.emplace_back(apart(*its[i].spot, first[k]), i, k);
                }
                std::ranges::sort(ways);
                std::vector<size_t> number(its.size(), first.size());
                std::set<size_t> taken;
                for (const auto& [way, i, k] : ways) {
                    if (number[i] < first.size() || !taken.insert(k).second) continue;
                    number[i] = k;
                }
                std::vector<size_t> order(its.size());
                std::iota(order.begin(), order.end(), size_t{0});
                std::ranges::stable_sort(order, {}, [&](size_t i) { return number[i]; });
                for (size_t i = 0; i < places.size(); ++i) tasks[places[i]] = std::move(its[order[i]]);
            }
        }
    }

    void finish() {
        putInOrder();
        // Some were found later than others
        std::vector<size_t> order(casts_.size()), place(casts_.size());
        std::iota(order.begin(), order.end(), size_t{0});
        std::ranges::stable_sort(order, {}, [&](size_t c) { return casts_[c].begins; });
        for (size_t i = 0; i < order.size(); ++i) place[order[i]] = i;
        for (PullSketch::Unit& unit : out_.units) {
            if (unit.after) unit.after = place[*unit.after];
        }
        for (const size_t c : order) {
            Cast& cast = casts_[c];
            out_.casts.push_back({cast.by, cast.begins, cast.ends - cast.begins, ability(spellOf(cast)), 0, std::move(cast.tasks)});
        }
        std::map<uint32_t, std::pair<int, uint32_t>> times;      // the stage a spell was last cast in, and how often
        for (PullSketch::Cast& cast : out_.casts) {
            int stage = -1;
            for (const PullInfo::Stage& s : out_.stages) stage += s.at <= cast.at + 1e-6;
            auto& [in, count] = times.try_emplace(cast.ability.spell, stage, 0).first->second;
            count = in == stage ? count + 1 : 1;
            in = stage;
            cast.nth = count;
        }

        std::vector<size_t> busy(out_.units.size(), 0);
        for (PullSketch::Unit& unit : out_.units) {
            if (!unit.track.empty()) unit.from = (std::max)(0.0, unit.track.front().t);
        }
        for (const PullSketch::Cast& cast : out_.casts) {
            ++busy[cast.by];
            PullSketch::Unit& unit = out_.units[cast.by];
            if (unit.track.empty() && busy[cast.by] == 1) unit.from = cast.at;
            unit.from = (std::min)(unit.from, cast.at);
        }
        // The boss with the most to do comes first
        std::vector<size_t> units(out_.units.size()), now(out_.units.size());
        for (size_t i = 0; i < units.size(); ++i) units[i] = i;
        std::ranges::stable_sort(units, std::ranges::greater{}, [&](size_t i) {
            const bool boss = out_.units[i].boss;
            return std::tuple(boss, boss ? busy[i] : 0);
        });
        std::vector<PullSketch::Unit> sorted;
        for (size_t i = 0; i < units.size(); ++i) {
            now[units[i]] = i;
            sorted.push_back(std::move(out_.units[units[i]]));
        }
        out_.units = std::move(sorted);
        for (PullSketch::Cast& cast : out_.casts) {
            cast.by = now[cast.by];
            for (Task& task : cast.tasks) {
                if (task.unit) task.unit = now[*task.unit];
            }
        }
        if (!out_.units.empty() && out_.units.front().boss && !info_.boss.empty()) out_.units.front().name = info_.boss;
    }

    const ExtractedData& data_;
    const PullInfo& info_;
    const std::unordered_set<std::string_view> hostile_;
    PullSketch out_;
    std::unordered_map<uint32_t, BossAbility> abilities_;
    std::map<std::string, size_t, std::less<>> players_;
    std::unordered_map<std::string_view, Track> tracks_;
    std::unordered_map<std::string_view, size_t> units_;
    std::unordered_map<uint32_t, std::string> npcNames_;
    std::vector<std::pair<double, size_t>> deaths_;
    std::vector<double> rises_;
    std::unordered_map<std::string_view, double> gone_;
    std::vector<Cast> casts_;
    std::map<std::string, std::vector<Debuff>> debuffs_;
    std::map<std::string, std::vector<Climb>> climbs_;
    std::map<std::string, std::vector<Hit>> hits_;
    std::map<uint32_t, std::array<size_t, 2>> swings_;       // by kind: of others than tanks, and of tanks
    std::set<std::string> linked_;
};

}  // namespace

std::optional<Spot> whereWas(const PullSketch::Track& track, double t) {
    const auto after = std::ranges::lower_bound(track, t, {}, &Point::t);
    const Point* b = after == track.end() || after->t - t > kStale ? nullptr : &*after;
    const Point* a = after == track.begin() || t - std::prev(after)->t > kStale ? nullptr : &*std::prev(after);
    if (a && b && b->t > a->t) {
        const double part = (t - a->t) / (b->t - a->t);
        return Spot{a->at.east + (b->at.east - a->at.east) * part, a->at.north + (b->at.north - a->at.north) * part};
    }
    if (!a && !b) return std::nullopt;
    return a ? a->at : b->at;
}

PullSketch sketchOf(const ExtractedData& data, const PullInfo& info) { return Reader(data, info).read(); }

FightPlan planFrom(const PullSketch& sketch, double from, double until, std::string name) {
    from = std::clamp(tenth(from), 0.0, sketch.seconds);
    until = std::clamp(tenth(until), from, sketch.seconds);
    const auto inside = [&](double t) { return t >= from - 1e-6 && t < until; };

    FightPlan plan;
    plan.name = std::move(name);
    plan.encounter = sketch.encounter;
    plan.encounterName = sketch.boss;
    plan.difficulty = sketch.difficulty;
    plan.seconds = (std::max)(1.0, tenth(until - from));
    plan.map = sketch.map;
    plan.middleX = sketch.middleX;
    plan.middleY = sketch.middleY;

    const auto playerId = [](size_t i) { return "p" + std::to_string(i + 1); };
    for (size_t i = 0; i < sketch.people.size(); ++i) {
        const PullSketch::Person& person = sketch.people[i];
        plan.players.push_back({playerId(i), person.name.empty() ? playerId(i) : person.name, person.spec});
    }

    for (const PullInfo::Stage& stage : sketch.stages) {
        // One that begins as the plan ends has nothing in it
        if (stage.at >= until - kBarely && stage.at > from) break;
        if (stage.at <= from) plan.stages.clear();
        plan.stages.push_back({stage.name, stage.phase, {{}, tenth((std::max)(0.0, stage.at - from))}, {}});
    }

    // Another room goes with the stage that begins then, or is one of its own
    for (const PullSketch::Room& room : sketch.rooms) {
        const double t = tenth((std::max)(0.0, room.at - from));
        if (room.at >= until - kBarely) break;
        if (plan.stages.empty()) plan.stages.push_back({plan.encounterName, 0, {}, {}});
        const auto beside = std::ranges::find_if(plan.stages, [&](const FightStage& stage) { return std::abs(stage.at.seconds - t) <= kRoomBeside; });
        size_t begins = static_cast<size_t>(beside - plan.stages.begin());
        if (beside == plan.stages.end()) {
            const auto next = std::ranges::find_if(plan.stages, [&](const FightStage& stage) { return stage.at.seconds > t; });
            begins = static_cast<size_t>(next - plan.stages.begin());
            const FightStage before = begins > 0 ? plan.stages[begins - 1] : plan.stages.front();
            plan.stages.insert(next, {before.name, before.phase, {{}, t}, {}});
        }
        for (size_t i = begins; i < plan.stages.size(); ++i) plan.stages[i].map = room.map == plan.map ? 0 : room.map;
    }

    // Casts first: what comes with one is tied to it
    std::vector<std::string> castIds(sketch.casts.size()), unitIds(sketch.units.size());
    std::vector<bool> used(sketch.units.size(), false);
    size_t count = 0;
    for (size_t i = 0; i < sketch.casts.size(); ++i) {
        if (!inside(sketch.casts[i].at)) continue;
        castIds[i] = "cast" + std::to_string(++count);
        used[sketch.casts[i].by] = true;
    }
    const auto momentOf = [&](double t, const std::optional<size_t>& after) {
        t = (std::max)(t, from);
        if (after && !castIds[*after].empty()) return Moment{castIds[*after], tenth(tenth(t - from) - tenth(sketch.casts[*after].at - from))};
        return Moment{{}, tenth(t - from)};
    };
    // Who wasn't seen by then stands where they are seen first
    const auto placeAt = [](const PullSketch::Track& track, double t) {
        std::optional<Spot> at = whereWas(track, t);
        if (at || track.empty()) return at;
        const auto next = std::ranges::lower_bound(track, t, {}, &Point::t);
        return std::optional(next != track.end() ? next->at : track.back().at);
    };
    int bosses = 0, adds = 0;
    for (size_t i = 0; i < sketch.units.size(); ++i) {
        const PullSketch::Unit& unit = sketch.units[i];
        const bool held = unit.after && !castIds[*unit.after].empty();
        // The boss itself is always there; the others when they do something
        if (i > 0 && (!(used[i] || held) || unit.from >= until || (unit.until && *unit.until <= from))) continue;
        Enemy enemy;
        if (unit.boss) enemy.id = ++bosses == 1 ? "boss" : "boss" + std::to_string(bosses);
        else enemy.id = "add" + std::to_string(++adds);
        unitIds[i] = enemy.id;
        enemy.name = unit.name.empty() ? enemy.id : unit.name;
        enemy.npc = unit.npc;
        enemy.boss = unit.boss;
        const double begins = (std::max)(unit.from, from);
        if (const auto at = unit.held ? unit.held : placeAt(unit.track, begins)) enemy.at = tenths(*at);
        if (begins > from + 1) enemy.from = momentOf(begins, unit.after);
        if (unit.until && *unit.until < until && *unit.until > begins + 0.2) enemy.until = momentOf(*unit.until, unit.after);
        plan.enemies.push_back(std::move(enemy));
    }

    // From then on they stay with the boss, as far from it as they did in the log
    plan.between = usualBetween();
    const auto usualAway = [&](Role role, Between& between) {
        constexpr double kFighting = 25;             // yards; whoever is farther away does something else
        std::vector<double> away;
        for (const PullSketch::Cast& cast : sketch.casts) {
            if (!inside(cast.at)) continue;
            for (const PullSketch::Person& person : sketch.people) {
                const auto at = roleOf(person.spec) == role ? whereWas(person.track, cast.at) : std::nullopt;
                double nearest = kFighting;
                for (const PullSketch::Unit& unit : sketch.units) {
                    const auto boss = at && unit.boss ? whereWas(unit.track, cast.at) : std::nullopt;
                    if (boss) nearest = (std::min)(nearest, apart(*boss, *at));
                }
                if (nearest < kFighting) away.push_back(nearest);
            }
        }
        if (away.size() >= 10) between.yards = std::clamp(std::round(median(std::move(away))), 3.0, 20.0);
    };
    usualAway(Role::Tank, plan.between["tanks"]);
    usualAway(Role::Melee, plan.between["melee"]);

    // Everybody where they were when it began, or where they landed
    std::vector<Spot> home(sketch.people.size());
    const PullSketch::Thrown* throws = throwAt(sketch, from);
    std::vector<size_t> unseen;
    std::vector<Spot> seen;
    for (size_t i = 0; i < sketch.people.size(); ++i) {
        if (const auto at = placeAt(sketch.people[i].track, throws ? throws->until : from)) seen.push_back(home[i] = *at);
        else unseen.push_back(i);
    }
    const auto newMove = [&](Names who, Spot to) {
        Move move;
        move.who = std::move(who);
        move.to.spot = tenths(to);
        move.size = usualSize(move.shape);
        move.number = nextNumber(plan);
        return move;
    };
    if (!seen.empty()) {
        const Spot middle = middleOf(seen);
        for (const size_t i : unseen) home[i] = middle;
        Move start = newMove({"everyone"}, middle);
        for (const Spot& at : home) start.places.push_back(tenths({at.east - start.to.spot.east, at.north - start.to.spot.north}));
        plan.moves.push_back(std::move(start));
    }

    struct Due {
        double by;
        size_t cast, task;
        std::string job;
    };
    std::vector<Due> dues;
    for (size_t i = 0; i < sketch.casts.size(); ++i) {
        if (castIds[i].empty()) continue;
        const PullSketch::Cast& was = sketch.casts[i];
        fight_plan::Cast cast;
        cast.id = castIds[i];
        cast.by = unitIds[was.by].empty() ? plan.enemies.front().id : unitIds[was.by];
        cast.spell = was.ability.spell;
        cast.name = was.ability.name;
        cast.at = momentOf(was.at, std::nullopt);
        cast.seconds = (std::min)(120.0, tenth(was.seconds));
        cast.shows = was.ability.shows;
        cast.fromCaster = true;
        cast.radius = was.ability.radius;
        cast.width = was.ability.width;
        cast.arc = was.ability.arc;
        cast.nth = was.nth;
        const std::string by = cast.by;
        plan.casts.push_back(std::move(cast));
        for (size_t t = 0; t < was.tasks.size(); ++t) {
            const Task& task = was.tasks[t];
            const Names who = task.person ? Names{playerId(*task.person)} : !task.unit || task.does == Does::Knock ? Names{"everyone"} : task.does == Does::Boss ? Names{by} : Names{unitIds[*task.unit]};
            if (who.front().empty()) continue;           // it was gone by then
            const std::string job = addJob(plan, castIds[i], {.does = task.does, .name = task.name, .whoever = task.pool, .debuff = task.debuff, .lasts = task.lasts}, who);
            if (task.spot && was.at + task.by <= until - 0.2) dues.push_back({was.at + task.by, i, t, job});
        }
        plan.casts.back().fromCaster = was.ability.fromCaster;
    }

    // A key frame for each spot, by the time they had to be there. They get the speed they had.
    struct Busy {                        // where somebody had to be last, and from when until when
        double by = 0, until = 0;
        Spot at;
        bool been = false;
    };
    std::vector<Busy> before(sketch.people.size());
    std::ranges::stable_sort(dues, {}, &Due::by);
    std::vector<Spot> stands(sketch.units.size());
    std::vector<double> since(sketch.units.size(), from);
    for (size_t i = 0; i < sketch.units.size(); ++i) {
        if (!unitIds[i].empty()) stands[i] = enemyCalled(plan, unitIds[i])->at;
    }
    // The boss gets to where it was for its casts; for some of them that is a job
    const auto follow = [&](size_t unit, Spot at, double t, Move& move) {
        const double way = apart(at, stands[unit]), time = t - since[unit];
        move.speed = std::clamp(std::ceil(way / (std::max)(0.2, time * 0.9) * 10) / 10, kWalk, kFastest);
        stands[unit] = at;
        since[unit] = t;
    };
    size_t next = 0;
    const auto bossUpTo = [&](double t) {
        for (; next < sketch.casts.size() && sketch.casts[next].at <= t; ++next) {
            const PullSketch::Cast& cast = sketch.casts[next];
            if (castIds[next].empty() || unitIds[cast.by].empty()) continue;
            if (std::ranges::contains(cast.tasks, Does::Boss, &Task::does)) continue;
            const auto at = whereWas(sketch.units[cast.by].track, cast.at);
            if (!at || apart(*at, stands[cast.by]) < kMoved) continue;
            Move move = newMove({unitIds[cast.by]}, *at);
            move.thereBy = true;
            move.at = {castIds[next], 0};
            move.rough = true;
            follow(cast.by, *at, cast.at, move);
            plan.moves.push_back(std::move(move));
        }
    };
    // Everybody in the places they had then, `by` seconds into the cast
    const auto gather = [&](size_t cast, double by, double since) {
        const double t = sketch.casts[cast].at + by;
        if (t > until - 0.2) return;
        std::vector<Spot> at;
        double speed = kWalk;
        for (const PullSketch::Person& person : sketch.people) {
            const auto is = whereWas(person.track, t), was = whereWas(person.track, sketch.casts[cast].at + since);
            if (is && was) speed = (std::max)(speed, apart(*was, *is) / ((by - since) * 0.75));
            at.push_back(is ? *is : home[at.size()]);
        }
        Move move = newMove({"everyone"}, middleOf(at));
        for (const Spot& spot : at) move.places.push_back(tenths({spot.east - move.to.spot.east, spot.north - move.to.spot.north}));
        move.thereBy = true;
        move.speed = (std::min)(kFastest, std::ceil(speed * 10) / 10);
        move.at = {castIds[cast], tenth(by)};
        move.rough = true;
        plan.moves.push_back(std::move(move));
    };
    for (const Due& due : dues) {
        bossUpTo(due.by);
        const Task& task = sketch.casts[due.cast].tasks[due.task];
        Spot spot = *task.spot;
        if (task.person) {
            // The key frame is at a tenth of a second, and somebody who runs is elsewhere by then
            const PullSketch::Track& track = sketch.people[*task.person].track;
            const double at = from + tenth(sketch.casts[due.cast].at - from) + tenth(task.by);
            const auto then = whereWas(track, due.by), written = whereWas(track, at);
            if (then && written && !throwAt(sketch, at) && apart(*then, spot) < 0.05) spot = *written;
        }
        Move move = newMove({due.job}, spot);
        move.thereBy = true;
        move.at = {castIds[due.cast], tenth(task.by)};
        move.rough = true;
        if (task.does == Does::Knock) {
            if (task.unit && !unitIds[*task.unit].empty()) move.to = {unitIds[*task.unit], {}};
            move.thereBy = false;
            move.thrown = tenth(task.thrown);
            move.until = Moment{castIds[due.cast], (std::max)(tenth(task.until), tenth(task.by + 0.2))};
            plan.moves.push_back(std::move(move));
            // Where they stood decides where they land, and then they have to get back
            gather(due.cast, task.by - 0.1, task.by - 0.1 - kBackAfter);
            gather(due.cast, task.until + kBackAfter, task.until);
            for (size_t who = 0; who < before.size(); ++who) {
                const double lands = due.by - task.by + task.until;
                if (const auto at = whereWas(sketch.people[who].track, lands)) before[who] = {lands, lands, *at, true};
            }
            continue;
        }
        if (task.unit) {
            if (task.does == Does::Boss) follow(*task.unit, *task.spot, due.by, move);
            plan.moves.push_back(std::move(move));
            continue;
        }
        move.until = Moment{castIds[due.cast], (std::max)(tenth(task.until), tenth(task.by + 0.5))};
        double speed = kWalk;
        for (size_t who = 0; who < before.size(); ++who) {
            if (task.person && *task.person != who) continue;
            Busy& last = before[who];
            const bool still = last.until > due.by - 0.2;    // they leave early for this one
            const double time = (std::max)(0.2, due.by - (last.been ? (still ? last.by : last.until) : from));
            const double way = apart(last.been ? last.at : home[who], *task.spot);
            speed = (std::max)(speed, way / (time * 0.9));
            last = {due.by, due.by - task.by + task.until, *task.spot, true};
        }
        move.speed = (std::min)(kFastest, std::ceil(speed * 10) / 10);
        if (!task.person) move.size = (std::max)(shapeSize(move.shape, before.size()), task.size);
        plan.moves.push_back(std::move(move));
    }
    bossUpTo(until);

    tidy(plan);
    return plan;
}

}  // namespace fight_plan

#include "Core/Plan/PlanForGame.h"
#include "Core/Plan/PlanNames.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>

namespace fight_plan {

namespace {

constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
constexpr char kVersion = '1';
constexpr uint32_t kSumRange = 1u << 24;     // the game counts in doubles, so 33 times this has to fit one
constexpr size_t kMostLabel = 60;            // bytes
constexpr size_t kMostSpots = 8;             // of one miss
constexpr size_t kMostAimed = 40;            // spots of one cast
constexpr size_t kMostEnemies = 120;
constexpr double kStep = 0.5;                // seconds between two looks at where an enemy is
constexpr double kStray = 0.75;              // yards a way may be off that is told with fewer points
constexpr int kSpotBits = 10;                // half yards, so up to 256 yards from the middle

uint32_t sumOf(std::string_view text) {
    uint64_t sum = 5381;
    for (const char c : text) sum = (sum * 33 + static_cast<unsigned char>(c)) % kSumRange;
    return static_cast<uint32_t>(sum);
}

// Six bits to a letter, the highest first
class Bits {
public:
    void put(uint32_t value, int bits) {
        while (bits-- > 0) {
            held_ = held_ << 1 | (value >> bits & 1);
            if (++count_ == 6) flush();
        }
    }
    void flag(bool on) { put(on, 1); }
    void nextLetter() {
        while (count_ != 0) put(0, 1);
    }
    // Small numbers are short: `bits` at a time, the lowest first, each followed by whether there is more
    void number(uint32_t value, int bits) {
        do {
            put(value & ((1u << bits) - 1), bits);
            value >>= bits;
            flag(value != 0);
        } while (value != 0);
    }
    void text(std::string_view says, size_t most = kMostLabel) {
        size_t length = (std::min)(says.size(), most);
        while (length > 0 && length < says.size() && (static_cast<unsigned char>(says[length]) & 0xC0) == 0x80) --length;
        number(static_cast<uint32_t>(length), 5);
        for (const char c : says.substr(0, length)) put(static_cast<unsigned char>(c), 8);
    }
    std::string take() {
        nextLetter();
        return std::move(letters_);
    }

private:
    void flush() {
        letters_ += kLetters[held_ & 63];
        held_ = 0;
        count_ = 0;
    }
    std::string letters_;
    uint32_t held_ = 0;
    int count_ = 0;
};

uint32_t halves(double value, int bits) {
    const int most = 1 << (bits - 1);
    return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(value * 2)), -most, most - 1) + most);
}

uint32_t halfSeconds(double seconds) { return static_cast<uint32_t>(std::lround((std::max)(seconds, 0.0) * 2)); }

// One line of what the players see
struct Entry {
    double at = 0;                           // when they have to be there
    std::optional<size_t> job;               // of FightPlan::jobs
    std::string label;
    std::vector<size_t> people;
    bool whoever = false;                    // the game picks one of them
    std::vector<size_t> instead;
    struct Example { size_t player; uint32_t spell; double before; };
    std::optional<Example> example;          // `whoever`: who has it when the plan plays, and how long before they have to be there
    std::vector<Spot> spots;                 // none: the plan doesn't say; one: the same for all; or one for each
};

class Writer {
public:
    Writer(const FightPlan& plan, const PlanSheet& sheet, const GameLooks& looks) : plan_(plan), sheet_(sheet), looks_(looks), lookup_(plan) {
        collect();
        for (const Step& step : sheet.steps()) {
            if (const std::string& note = noteOf(plan, sheet, step); !note.empty()) notes_.emplace_back(step.at, note);
        }
    }

    const std::vector<Entry>& entries() const { return entries_; }
    std::string write() const;

private:
    void collect();
    void addSpots(Entry& entry, const Move& move, double at) const;
    std::vector<size_t> playersOf(const std::vector<std::string>& names, double at) const;
    void putPeople(Bits& out, const std::vector<size_t>& people) const;
    static void putSpots(Bits& out, const std::vector<Spot>& spots);
    struct Shown { const Enemy* enemy; GameLook look; };
    std::vector<Shown> shownEnemies() const;
    void putEnemies(Bits& out, const std::vector<Shown>& shown) const;
    void putShows(Bits& out, const std::vector<Shown>& shown) const;
    void putMarkers(Bits& out, bool more) const;          // or an empty list, when more comes after it
    void putExamples(Bits& out, bool more) const;
    std::vector<std::pair<double, Spot>> stopsOf(const std::string& player) const;
    void putRests(Bits& out, bool withRests) const;       // or none for everybody
    void putNotes(Bits& out) const;
    bool hasExamples() const { return std::ranges::any_of(entries_, [](const Entry& e) { return e.example.has_value(); }); }
    std::string write(bool withShows, bool withRests) const;
    std::vector<std::pair<double, Spot>> wayOf(const std::string& id, double from, double until, double stray = kStray) const;

    const FightPlan& plan_;
    const PlanSheet& sheet_;
    const GameLooks& looks_;
    PlanLookup lookup_;
    std::vector<Entry> entries_;             // by time
    std::vector<std::pair<double, std::string>> notes_;      // what the plan says in a sentence, by time
};

std::vector<size_t> Writer::playersOf(const std::vector<std::string>& names, double at) const {
    std::vector<size_t> players;
    for (const std::string& id : lookup_.membersOf(names, at)) {
        const auto player = std::ranges::find(plan_.players, id, &Player::id);
        if (player != plan_.players.end()) players.push_back(static_cast<size_t>(player - plan_.players.begin()));
    }
    std::ranges::sort(players);
    return players;
}

void Writer::addSpots(Entry& entry, const Move& move, double at) const {
    if (move.thrown > 0) return;             // they land wherever it throws them
    if (entry.whoever || entry.people.empty()) {
        entry.spots = {sheet_.where(move.to, at)};
        return;
    }
    for (const size_t player : entry.people) entry.spots.push_back(sheet_.whereIs(plan_.players[player].id, at));
    const auto same = [&](Spot spot) { return std::hypot(spot.east - entry.spots[0].east, spot.north - entry.spots[0].north) < 0.5; };
    if (std::ranges::all_of(entry.spots, same)) entry.spots.resize(1);
}

void Writer::collect() {
    std::vector<bool> placed(plan_.jobs.size());
    const auto forJob = [&](size_t index, double at) {
        const Job& job = plan_.jobs[index];
        Entry entry{at, index, job.name};
        entry.whoever = !job.whoever.empty();
        entry.people = entry.whoever ? playersOf(job.whoever, at) : sheet_.jobs()[index].people;
        std::ranges::sort(entry.people);
        entry.instead = playersOf(job.instead, at);
        if (const auto& has = sheet_.jobs()[index].people; entry.whoever && !has.empty()) {
            // As PlanFight has them wear it
            const Cast* cast = lookup_.castCalled(job.cast);
            const double casts = cast ? lookup_.secondsOf(cast->at) : 0, ends = cast ? casts + cast->seconds : at;
            const double from = (std::max)(casts, job.lasts > 0 ? at - job.lasts : at > ends + 1 ? ends : at - 4);
            entry.example = {has.front(), job.debuff, (std::max)(at - from, 0.0)};
        }
        if (entry.label.empty() && job.does == Does::Add) entry.label = sheet_.jobs()[index].enemy;
        return entry;
    };
    for (size_t m = 0; m < plan_.moves.size(); ++m) {
        const Move& move = plan_.moves[m];
        const SheetFrame& frame = sheet_.frame(m);
        double at = (std::max)(frame.at, frame.walk.there);
        if (frame.until) at = (std::min)(at, *frame.until);
        std::vector<std::string> others;
        for (const std::string& name : move.who) {
            const std::vector<const Job*> jobs = lookup_.jobsOf({name}, frame.at);
            if (jobs.empty()) others.push_back(name);
            for (const Job* job : jobs) {
                const size_t index = static_cast<size_t>(job - plan_.jobs.data());
                placed[index] = true;
                Entry entry = forJob(index, at);
                addSpots(entry, move, at);
                entries_.push_back(std::move(entry));
            }
        }
        Entry entry{at};
        entry.people = playersOf(others, frame.at);
        if (entry.people.empty()) continue;  // an enemy on its way
        if (std::ranges::none_of(others, [&](const std::string& name) { return std::ranges::contains(plan_.players, name, &Player::id); })) {
            if (!std::ranges::all_of(others, [](const std::string& name) { return std::ranges::contains(ownGroups(), name); })) entry.label = sheet_.titleOf(others);
        }
        addSpots(entry, move, at);
        entries_.push_back(std::move(entry));
    }
    for (size_t j = 0; j < plan_.jobs.size(); ++j) {
        const Cast* cast = placed[j] ? nullptr : lookup_.castCalled(plan_.jobs[j].cast);
        if (cast) entries_.push_back(forJob(j, lookup_.secondsOf(cast->at) + cast->seconds));
    }
    std::ranges::stable_sort(entries_, {}, &Entry::at);
}

void Writer::putPeople(Bits& out, const std::vector<size_t>& people) const {
    const bool all = people.size() == plan_.players.size();
    out.flag(all);
    if (all) return;
    const int bits = std::bit_width(plan_.players.size());
    out.number(static_cast<uint32_t>(people.size()), 2);
    // Whichever is shorter: the number of each, or a yes or no for everybody
    if (people.size() * bits < plan_.players.size()) {
        for (const size_t player : people) out.put(static_cast<uint32_t>(player), bits);
    } else {
        for (size_t p = 0; p < plan_.players.size(); ++p) out.flag(std::ranges::contains(people, p));
    }
}

void Writer::putSpots(Bits& out, const std::vector<Spot>& spots) {
    out.put(spots.empty() ? 0 : spots.size() == 1 ? 1 : 2, 2);
    if (spots.empty()) return;
    uint32_t east = 1u << kSpotBits, north = east, reach = 0;
    std::vector<std::pair<uint32_t, uint32_t>> all;
    for (const Spot& spot : spots) {
        all.emplace_back(halves(spot.east, kSpotBits), halves(spot.north, kSpotBits));
        east = (std::min)(east, all.back().first);
        north = (std::min)(north, all.back().second);
    }
    out.put(east, kSpotBits);
    out.put(north, kSpotBits);
    if (spots.size() == 1) return;
    for (const auto& [e, n] : all) reach = (std::max)({reach, e - east, n - north});
    const int bits = std::bit_width(reach);
    out.put(bits, 4);
    for (const auto& [e, n] : all) {
        out.put(e - east, bits);
        out.put(n - north, bits);
    }
}

// Where it goes, with as few points as tell it: straight and evenly from one to the next
std::vector<std::pair<double, Spot>> Writer::wayOf(const std::string& id, double from, double until, double stray) const {
    std::vector<std::pair<double, Spot>> all;
    for (double t = from; t < until; t += kStep) all.emplace_back(t, sheet_.whereIs(id, t));
    all.emplace_back(until, sheet_.whereIs(id, until));
    std::vector<bool> keep(all.size());
    keep.front() = true;
    std::vector<std::pair<size_t, size_t>> open{{0, all.size() - 1}};
    while (!open.empty()) {
        const auto [first, last] = open.back();
        open.pop_back();
        const auto& [t0, a] = all[first];
        const auto& [t1, b] = all[last];
        size_t worst = 0;
        double most = stray;
        for (size_t i = first + 1; i < last; ++i) {
            const double part = (all[i].first - t0) / (t1 - t0);
            const double off = std::hypot(all[i].second.east - a.east - (b.east - a.east) * part, all[i].second.north - a.north - (b.north - a.north) * part);
            if (off > most) worst = i, most = off;
        }
        keep[last] = true;
        if (worst) open.insert(open.end(), {{first, worst}, {worst, last}});
    }
    // One that doesn't move needs a single point
    std::vector<std::pair<double, Spot>> way;
    for (size_t i = 0; i < all.size(); ++i) {
        if (keep[i]) way.push_back(all[i]);
    }
    while (way.size() > 1 && std::hypot(way.back().second.east - way[way.size() - 2].second.east, way.back().second.north - way[way.size() - 2].second.north) < 0.25) way.pop_back();
    return way;
}

// Where somebody comes by who goes along with the boss, and when. The game's end has them set off for each in time at a
// normal pace, so when they left is only said when that was earlier.
std::vector<std::pair<double, Spot>> Writer::stopsOf(const std::string& player) const {
    constexpr double kStands = 0.3, kWorthIt = 3, kCorner = 5;       // yards: from one look to the next, for a way at all, and off the straight one
    constexpr double kPace = 7, kLinger = 1;                          // yards a second, and seconds
    std::vector<std::pair<double, Spot>> stops;
    for (const auto& [from, until] : sheet_.restsOf(player)) {
        const double begins = (std::max)(0.0, std::floor(from / kStep) * kStep), end = (std::min)(until, plan_.seconds);
        std::optional<double> left;
        const auto arrive = [&](double t) {
            const auto way = wayOf(player, *left, t, kCorner);
            left.reset();
            for (size_t i = 1; i < way.size(); ++i) {
                const double yards = std::hypot(way[i].second.east - way[i - 1].second.east, way[i].second.north - way[i - 1].second.north);
                if (way.size() == 2 && yards < kWorthIt) return;
                if (i == 1 && way[1].first - yards / kPace > way[0].first + kLinger) stops.push_back(way[0]);
                stops.push_back(way[i]);
            }
        };
        Spot before = sheet_.whereIs(player, begins);
        for (double t = begins + kStep; t <= end; t += kStep) {
            const Spot at = sheet_.whereIs(player, t);
            const bool walks = std::hypot(at.east - before.east, at.north - before.north) > kStands;
            if (walks && !left) left = t - kStep;
            else if (!walks && left) arrive(t);
            before = at;
        }
        if (left && end > *left) arrive(end);
    }
    return stops;
}

void Writer::putNotes(Bits& out) const {
    out.nextLetter();
    out.number(static_cast<uint32_t>(notes_.size()), 3);
    uint32_t before = 0;
    for (const auto& [t, says] : notes_) {
        const uint32_t at = halfSeconds(t);
        out.number(at - before, 4);
        out.text(says, says.size());
        before = at;
    }
}

// Only in a plan that has any, or for what comes after them
void Writer::putRests(Bits& out, bool withRests) const {
    out.nextLetter();
    for (const Player& player : plan_.players) {
        const auto stops = withRests ? stopsOf(player.id) : std::vector<std::pair<double, Spot>>();
        out.number(static_cast<uint32_t>(stops.size()), 4);
        uint32_t before = 0;
        for (const auto& [t, spot] : stops) {
            // A walk's first look is rounded down, which can be before the end of the last one
            const uint32_t at = (std::max)(halfSeconds(t), before);
            out.number(at - before, 4);
            out.put(halves(spot.east, kSpotBits), kSpotBits);
            out.put(halves(spot.north, kSpotBits), kSpotBits);
            before = at;
        }
    }
}

// The bosses, the raid's friends, the adds that somebody holds or stops, and those the plan gives a look of their own
std::vector<Writer::Shown> Writer::shownEnemies() const {
    std::vector<Shown> shown;
    for (const Enemy& enemy : plan_.enemies) {
        const bool held = std::ranges::any_of(plan_.jobs, [&](const Job& job) {
            const auto who = plan_.assigned.find(job.id);
            return job.does == Does::Add && who != plan_.assigned.end() && std::ranges::contains(who->second, enemy.id);
        });
        const bool stopped = std::ranges::any_of(plan_.jobs, [&](const Job& job) {
            const Cast* cast = job.does == Does::Kick ? lookup_.castCalled(job.cast) : nullptr;
            return cast && cast->by == enemy.id;
        });
        const bool kept = enemy.boss || enemy.friendly || (shown.size() < kMostEnemies && (held || stopped || !enemy.bodies.empty()));
        if (!looks_ || !kept) continue;
        const EnemyBody body = enemy.bodies.empty() ? EnemyBody{} : enemy.bodies.front();
        auto look = looks_(enemy.npc, body.body);
        if (!look || look->display == 0) continue;
        look->height *= body.size;
        shown.push_back({&enemy, *look});
    }
    return shown;
}

void Writer::putEnemies(Bits& out, const std::vector<Shown>& shown) const {
    out.number(static_cast<uint32_t>(shown.size()), 2);
    for (const auto& [enemy, look] : shown) {
        out.number(look.display, 10);
        out.number(static_cast<uint32_t>(std::lround((std::max)(look.height, 0.0) * 10)), 6);
        out.flag(enemy->friendly);
        const double from = lookup_.secondsOf(enemy->from), until = enemy->until ? lookup_.secondsOf(*enemy->until) : plan_.seconds;
        out.number(halfSeconds(until), 5);
        const auto way = wayOf(enemy->id, (std::max)(from, 0.0), (std::max)({until, from, 0.0}));
        out.number(static_cast<uint32_t>(way.size()), 3);
        uint32_t before = 0;
        for (const auto& [t, spot] : way) {
            const uint32_t at = halfSeconds(t);
            out.number(at - before, 3);
            out.put(halves(spot.east, kSpotBits), kSpotBits);
            out.put(halves(spot.north, kSpotBits), kSpotBits);
            before = at;
        }
    }
}

// What is cast, for the view with models: it plays what the game has for the spell
void Writer::putShows(Bits& out, const std::vector<Shown>& shown) const {
    std::vector<const SheetCast*> casts;
    for (const SheetCast& one : sheet_.casts()) {
        if (one.cast->spell != 0) casts.push_back(&one);
    }
    const int bits = std::bit_width(shown.size());
    const auto enemyCalled = [&](const std::string& id) {        // from 1; 0: not one that is shown
        const auto it = std::ranges::find_if(shown, [&](const Shown& one) { return one.enemy->id == id; });
        return it == shown.end() ? 0u : static_cast<uint32_t>(it - shown.begin()) + 1;
    };
    std::vector<uint32_t> spells;                                // most are cast again and again
    for (const SheetCast* one : casts) {
        if (!std::ranges::contains(spells, one->cast->spell)) spells.push_back(one->cast->spell);
    }
    out.number(static_cast<uint32_t>(spells.size()), 4);
    for (const uint32_t spell : spells) out.number(spell, 10);
    out.number(static_cast<uint32_t>(casts.size()), 4);
    uint32_t before = 0;
    for (const SheetCast* one : casts) {
        const Cast& cast = *one->cast;
        const uint32_t at = halfSeconds(one->begins);
        out.number(at - before, 3);
        before = at;
        out.put(static_cast<uint32_t>(std::ranges::find(spells, cast.spell) - spells.begin()), std::bit_width(spells.size()));
        out.number(halfSeconds(cast.seconds), 3);
        out.number(halfSeconds(cast.shows), 3);
        out.put(enemyCalled(cast.by), bits);
        const uint32_t target = cast.targets.size() == 1 ? enemyCalled(cast.targets.front().unit) : 0;
        out.put(target, bits);
        if (target) continue;
        std::vector<Spot> spots;
        for (const Place& place : cast.targets) {
            if (spots.size() < kMostAimed) spots.push_back(sheet_.aimedAt(place, one->lands).at);
        }
        out.number(static_cast<uint32_t>(spots.size()), 3);
        putSpots(out, spots);
    }
}

// An addon from before there were any doesn't look this far. The game's end knows a room by when a marker is put down in it.
void Writer::putMarkers(Bits& out, bool more) const {
    std::vector<std::pair<const WorldMarker*, double>> put;
    for (const WorldMarker& marker : plan_.markers) {
        std::optional<double> first;         // that the fight is there
        const double at = lookup_.secondsOf(marker.at), until = marker.until ? lookup_.secondsOf(*marker.until) : plan_.seconds;
        if (sheet_.roomAt(at) == marker.room || (plan_.stages.empty() && marker.room == 1)) first = at;
        for (const FightStage& stage : plan_.stages) {
            const double begins = lookup_.secondsOf(stage.at);
            if (!first && stage.room == marker.room && begins >= at) first = begins;
        }
        if (first && *first < until) put.emplace_back(&marker, *first);
    }
    if (put.empty() && !hasExamples() && !more) return;
    out.nextLetter();
    out.number(static_cast<uint32_t>(put.size()), 3);
    for (const auto& [marker, at] : put) {
        out.put(static_cast<uint32_t>(marker->is), 3);
        out.put(halves(marker->spot.east, kSpotBits), kSpotBits);
        out.put(halves(marker->spot.north, kSpotBits), kSpotBits);
        out.number(halfSeconds(at), 5);
        out.flag(marker->until.has_value());
        if (marker->until) out.number(halfSeconds(lookup_.secondsOf(*marker->until)), 5);
    }
}

void Writer::putExamples(Bits& out, bool more) const {
    if (!hasExamples() && !more) return;
    std::vector<uint32_t> spells;
    for (const Entry& entry : entries_) {
        if (entry.example && !std::ranges::contains(spells, entry.example->spell)) spells.push_back(entry.example->spell);
    }
    out.nextLetter();
    out.number(static_cast<uint32_t>(spells.size()), 3);
    for (const uint32_t spell : spells) out.number(spell, 10);
    for (const Entry& entry : entries_) {
        if (!entry.whoever) continue;
        out.flag(entry.example.has_value());
        if (!entry.example) continue;
        out.put(static_cast<uint32_t>(entry.example->player), std::bit_width(plan_.players.size()));
        out.put(static_cast<uint32_t>(std::ranges::find(spells, entry.example->spell) - spells.begin()), std::bit_width(spells.size()));
        out.number(halfSeconds(entry.example->before), 4);
    }
}

// A long plan does without them
std::string Writer::write() const {
    const bool rests = std::ranges::any_of(plan_.players, [&](const Player& player) { return !sheet_.restsOf(player.id).empty(); });
    std::string text = write(true, rests);
    if (text.size() + 9 > kMostGameText) text = write(false, rests);
    if (text.size() + 9 > kMostGameText && rests) text = write(false, false);
    return text;
}

std::string Writer::write(bool withShows, bool withRests) const {
    Bits out;
    out.number(plan_.encounter, 6);
    out.number(plan_.difficulty, 5);
    out.number(halfSeconds(plan_.seconds), 5);
    out.text(plan_.encounterName);
    out.text(plan_.name);
    out.put(halves(plan_.middleX, 17), 17);
    out.put(halves(plan_.middleY, 17), 17);
    out.number(plan_.map, 6);

    out.number(static_cast<uint32_t>(plan_.stages.size()), 2);
    for (const FightStage& stage : plan_.stages) {
        out.number(halfSeconds(lookup_.secondsOf(stage.at)), 5);
        out.text(stage.name);
        // A room the game has no map of goes by its number among the boss's rooms
        out.number(stage.map ? stage.map : stage.room > 1 ? stage.room : plan_.map, 6);
    }
    out.number(static_cast<uint32_t>(plan_.players.size()), 5);
    for (const Player& player : plan_.players) {
        const bool known = !player.name.empty() && !isStandIn(player.name);
        out.number(player.spec, 6);
        out.flag(known);
        if (known) out.put(gameNameOf(player.name), 24);
    }

    // Only the casts that need somebody
    std::vector<const Cast*> casts;
    std::vector<std::pair<uint32_t, std::string>> spells;    // the game knows what those with a number are called
    const auto spellOf = [](const Cast& cast) { return std::pair(cast.spell, cast.spell ? std::string() : cast.name); };
    for (const SheetCast& cast : sheet_.casts()) {
        if (!std::ranges::any_of(entries_, [&](const Entry& e) { return e.job && !cast.cast->id.empty() && plan_.jobs[*e.job].cast == cast.cast->id; })) continue;
        casts.push_back(cast.cast);
        if (!std::ranges::contains(spells, spellOf(*cast.cast))) spells.push_back(spellOf(*cast.cast));
    }
    out.number(static_cast<uint32_t>(spells.size()), 4);
    for (const auto& [spell, name] : spells) {
        out.number(spell, 10);
        if (!spell) out.text(name);
    }
    out.number(static_cast<uint32_t>(casts.size()), 5);
    uint32_t before = 0;
    for (const Cast* cast : casts) {
        out.put(static_cast<uint32_t>(std::ranges::find(spells, spellOf(*cast)) - spells.begin()), std::bit_width(spells.size()));
        const uint32_t at = halfSeconds(lookup_.secondsOf(cast->at));
        out.number(at - before, 5);
        out.number(halfSeconds(cast->seconds), 3);
        before = at;
    }

    out.number(static_cast<uint32_t>(entries_.size()), 6);
    before = 0;
    for (const Entry& entry : entries_) {
        const uint32_t at = halfSeconds(entry.at);
        out.number(at - before, 4);
        before = at;
        out.flag(entry.job.has_value());
        if (entry.job) {
            const Job& job = plan_.jobs[*entry.job];
            out.put(static_cast<uint32_t>(job.does), 4);
            const auto cast = std::ranges::find(casts, job.cast, &Cast::id);
            out.put(static_cast<uint32_t>(cast - casts.begin()), std::bit_width(casts.size()));
            out.number(static_cast<uint32_t>(sheet_.jobs()[*entry.job].number), 2);
            out.flag(entry.whoever);
            out.flag(!entry.instead.empty());
            if (!entry.instead.empty()) putPeople(out, entry.instead);
        }
        out.flag(!entry.label.empty());
        if (!entry.label.empty()) out.text(entry.label);
        putPeople(out, entry.people);
        putSpots(out, entry.spots);
    }
    const std::vector<Shown> shown = shownEnemies();
    putEnemies(out, shown);
    out.flag(withShows);
    if (withShows) putShows(out, shown);
    const bool more = withRests || !notes_.empty();
    putMarkers(out, more);
    putExamples(out, more);
    if (more) putRests(out, withRests);
    if (!notes_.empty()) putNotes(out);
    return out.take();
}

std::string sealed(char kind, const std::string& letters) {
    Bits sum;
    sum.put(sumOf(letters), 24);
    return std::string("AWL") + kVersion + kind + letters + sum.take();
}

}  // namespace

uint32_t gameNameOf(std::string_view name) {
    std::string plain(name.substr(0, name.find('-')));
    for (char& c : plain) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return sumOf(plain);
}

std::expected<std::string, size_t> planForGame(const FightPlan& plan, const PlanSheet& sheet, const GameLooks& looks) {
    std::string text = sealed('P', Writer(plan, sheet, looks).write());
    if (text.size() > kMostGameText) return std::unexpected(text.size());
    return text;
}

std::string missesForGame(const FightPlan& plan, const PlanSheet& sheet, const std::vector<GameMiss>& misses, const GameLooks& looks) {
    const Writer writer(plan, sheet, looks);
    const std::string letters = writer.write();
    std::vector<std::pair<const GameMiss*, size_t>> told;    // with the plan's entry
    for (const GameMiss& miss : misses) {
        if (miss.times.empty()) continue;
        // A job somebody goes to several places for: the one that is planned where they were expected
        std::optional<size_t> best;
        double nearest = 0;
        for (size_t e = 0; e < writer.entries().size(); ++e) {
            const Entry& entry = writer.entries()[e];
            const Verdict& first = miss.times[0].verdict;
            if (entry.job != first.job || entry.spots.empty()) continue;
            double away = 1e9;
            for (const Spot& spot : entry.spots) away = (std::min)(away, std::hypot(spot.east - first.planned.east, spot.north - first.planned.north));
            if (!best || away < nearest - 0.5) best = e, nearest = away;
        }
        if (best) told.emplace_back(&miss, *best);
    }
    if (told.empty() || letters.size() + 9 > kMostGameText) return {};

    Bits out;
    out.put(sumOf(letters), 24);
    out.number(static_cast<uint32_t>(told.size()), 3);
    for (const auto& [miss, entry] : told) {
        const auto player = std::ranges::find_if(plan.players, [&](const Player& one) { return isCalled(miss->person, one.name); });
        out.number(miss->spec, 6);
        out.put(gameNameOf(miss->person), 24);
        // Which of the plan's players they are, for the spot that is theirs; none: somebody it doesn't know
        out.number(player == plan.players.end() ? 0 : static_cast<uint32_t>(player - plan.players.begin()) + 1, 5);
        out.number(static_cast<uint32_t>(entry), 6);
        out.number(static_cast<uint32_t>(miss->missedIn), 3);
        out.number(static_cast<uint32_t>(miss->judgedIn), 3);
        const size_t count = (std::min)(miss->times.size(), kMostSpots);
        out.number(static_cast<uint32_t>(count), 3);
        for (size_t i = 0; i < count; ++i) {
            const Verdict& one = miss->times[i].verdict;
            out.number(static_cast<uint32_t>(miss->times[i].ago), 3);
            out.flag(one.is == Verdict::Is::Late);
            if (one.is == Verdict::Is::Late) out.number(halfSeconds(one.late), 3);
            out.flag(one.was.has_value());
            if (!one.was) continue;
            out.put(halves(one.was->east, kSpotBits), kSpotBits);
            out.put(halves(one.was->north, kSpotBits), kSpotBits);
        }
    }
    return sealed('M', out.take());
}

}  // namespace fight_plan

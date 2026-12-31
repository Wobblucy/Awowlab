#include "Core/Plan/PlanPage.h"
#include "Core/Plan/PlanFile.h"

#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanDuties.h"
#include "Core/Plan/PlanFight.h"
#include "Core/Plan/PlanSheet.h"

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string_view>
#include <tuple>

namespace fight_plan {

namespace {

constexpr double kEvery = 0.5;                       // seconds between two places of somebody on their way
constexpr std::string_view kHere = "\"%PLAN%\"";

using Json = rapidjson::Writer<rapidjson::StringBuffer>;

std::string base64(std::string_view bytes) {
    constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    text.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const auto byte = [&](size_t k) { return k < bytes.size() ? static_cast<uint32_t>(static_cast<unsigned char>(bytes[k])) : 0u; };
        const uint32_t three = byte(i) << 16 | byte(i + 1) << 8 | byte(i + 2);
        text += kLetters[three >> 18 & 63];
        text += kLetters[three >> 12 & 63];
        text += i + 1 < bytes.size() ? kLetters[three >> 6 & 63] : '=';
        text += i + 2 < bytes.size() ? kLetters[three & 63] : '=';
    }
    return text;
}

void put(Json& json, const char* name, const std::string& text) {
    json.Key(name);
    json.String(text.data(), static_cast<rapidjson::SizeType>(text.size()));
}

// To a tenth, which is as exact as anybody looks
void put(Json& json, double value) {
    const double tenths = std::round(value * 10);
    if (std::fmod(tenths, 10) == 0) json.Int(static_cast<int>(tenths / 10));
    else json.Double(tenths / 10);
}

void put(Json& json, const char* name, double value) {
    json.Key(name);
    put(json, value);
}

void picture(Json& json, const char* name, const std::string& png) { put(json, name, "data:image/png;base64," + base64(png)); }

// Where a unit is every half second, in tenths of a yard: east and north, each since the one before. 0 for a moment it
// isn't there, and a number for how many moments nothing changes.
void putWay(Json& json, const PlanSheet& sheet, const std::string& id, int first, int moments) {
    json.StartArray();
    int east = 0, north = 0, same = 0;
    bool was = false;
    const auto rest = [&] {
        if (same > 0) json.Int(same);
        same = 0;
    };
    for (int i = first; i < moments; ++i) {
        const double t = i * kEvery;
        const bool there = sheet.isThere(id, t);
        const Spot at = there ? sheet.whereIs(id, t) : Spot{};
        const int e = static_cast<int>(std::lround(at.east * 10)), n = static_cast<int>(std::lround(at.north * 10));
        if (i > first && there == was && (!there || (e == east && n == north))) {
            ++same;
            continue;
        }
        rest();
        json.StartArray();
        if (there) {
            json.Int(e - east);
            json.Int(n - north);
            east = e;
            north = n;
        }
        json.EndArray();
        was = there;
    }
    rest();
    json.EndArray();
}

// What there is on the floor and until when, in one piece for as long as nothing changes about it
struct Shown {
    std::vector<int> looks;              // see putFloor
    std::string label, title;            // the number of a place, and what it is for when that isn't clear
    int from = 0, until = 0;             // moments
};

std::vector<Shown> onFloor(const FightPlan& plan, const PlanSheet& sheet, int first, int moments) {
    std::vector<Shown> done, open;
    for (int i = first; i <= moments; ++i) {
        std::vector<Shown> now;
        const double t = i * kEvery;
        if (i < moments) {
            const auto tenths = [](double value) { return static_cast<int>(std::lround(value * 10)); };
            for (const Area& area : areasAt(plan, sheet, t)) {
                const int kind = area.arc > 0 ? 2 : area.width > 0 ? 1 : 0;
                now.push_back({{kind, tenths(area.from.east), tenths(area.from.north), tenths(area.to.east), tenths(area.to.north), tenths(kind == 1 ? area.width : area.radius), tenths(area.arc),
                                area.safe ? 1 : 0, area.landed() ? 1 : 0}, {}, {}, i, i});
            }
            // Where somebody goes whom the game picks, or nobody was picked for yet
            for (size_t j = 0; j < sheet.jobs().size(); ++j) {
                const SheetJob& job = sheet.jobs()[j];
                if (!job.placed || !job.enemy.empty() || (job.job->whoever.empty() && !job.people.empty()) || !sheet.jobOn(j, t)) continue;
                const Spot at = sheet.where(sheet.placeOf(j, t), t);
                const std::string title = sheet.kindTitle(j);
                const bool several = std::ranges::any_of(sheet.jobs(), [&](const SheetJob& other) {
                    return other.job->cast == job.job->cast && hasSpot(other.job->does) && other.enemy.empty() && sheet.kindTitle(static_cast<size_t>(&other - sheet.jobs().data())) != title;
                });
                now.push_back({{3, tenths(at.east), tenths(at.north)}, job.number > 0 ? std::to_string(job.number) : std::string(), several || job.number == 0 ? title : std::string(), i, i});
            }
        }
        for (Shown& was : open) {
            const auto still = std::ranges::find_if(now, [&](const Shown& one) { return one.from == i && one.looks == was.looks && one.label == was.label && one.title == was.title; });
            if (still != now.end()) {
                still->from = was.from;
                continue;
            }
            was.until = i;
            done.push_back(std::move(was));
        }
        open = std::move(now);
    }
    std::ranges::stable_sort(done, {}, &Shown::from);
    return done;
}

void putFloor(Json& json, const std::vector<Shown>& all) {
    json.StartArray();
    for (const Shown& one : all) {
        json.StartArray();
        put(json, one.from * kEvery);
        put(json, one.until * kEvery);
        for (const int look : one.looks) json.Int(look);
        if (one.looks.front() == 3) {
            json.String(one.label.c_str());
            json.String(one.title.c_str());
        }
        json.EndArray();
    }
    json.EndArray();
}

// What the page itself says
void putTexts(Json& json) {
    json.Key("texts");
    json.StartObject();
    for (const char* key : {"page_everybody", "page_pick", "page_play", "page_pause", "page_leaves", "page_none", "page_made_with", "at_pull", "movement_only"}) {
        put(json, key, L(("planner." + std::string(key)).c_str()));
    }
    json.EndObject();
}

}  // namespace

std::string pageFor(const FightPlan& plan, const std::string& page, const PageArt& art, std::optional<size_t> stage) {
    const size_t here = page.find(kHere);
    if (here == std::string::npos) return {};
    const PlannedFight fight = playPlan(plan);
    const PlanSheet sheet(plan, fight);
    if (stage && *stage >= plan.stages.size()) stage.reset();
    const double from = stage && *stage > 0 ? secondsOf(plan, plan.stages[*stage].at) : 0;
    const double until = stage && *stage + 1 < plan.stages.size() ? secondsOf(plan, plan.stages[*stage + 1].at) : plan.seconds;
    const auto within = [&](double at) { return !stage || (at >= from - 0.05 && at < until - 0.05); };
    const int first = static_cast<int>(from / kEvery), moments = static_cast<int>(until / kEvery) + 1;

    rapidjson::StringBuffer buffer;
    Json json(buffer);
    json.StartObject();
    const std::string& name = plan.name.empty() ? plan.encounterName : plan.name;
    put(json, "name", name);
    put(json, "boss", plan.encounterName);
    put(json, "from", from);
    put(json, "seconds", until);
    put(json, "first", first * kEvery);
    put(json, "every", kEvery);
    putTexts(json);

    json.Key("rooms");
    json.StartObject();
    for (const auto& [room, floor] : art.floors) {
        if (stage && room != plan.stages[*stage].room && art.floors.contains(plan.stages[*stage].room)) continue;
        json.Key(std::to_string(room).c_str());
        json.StartObject();
        put(json, "east", plan.middleY - floor.y);
        put(json, "north", floor.x - plan.middleX);
        put(json, "high", floor.high);
        picture(json, "png", floor.png);
        json.EndObject();
    }
    json.EndObject();

    json.Key("stages");
    json.StartArray();
    for (const FightStage& one : plan.stages) {
        if (stage && &one != &plan.stages[*stage]) continue;
        json.StartObject();
        put(json, "name", one.name);
        put(json, "at", secondsOf(plan, one.at));
        json.Key("room");
        json.Int(one.room);
        json.EndObject();
    }
    json.EndArray();

    json.Key("players");
    json.StartArray();
    for (const Player& player : plan.players) {
        json.StartObject();
        put(json, "name", player.name);
        json.Key("role");
        json.Int(static_cast<int>(roleOf(player.spec)));
        json.Key("colour");
        json.Uint(art.colour ? art.colour(player.spec) : 0xFFFFFF);
        json.Key("way");
        putWay(json, sheet, player.id, first, moments);
        json.EndObject();
    }
    json.EndArray();

    json.Key("enemies");
    json.StartArray();
    for (const Enemy& enemy : plan.enemies) {
        json.StartObject();
        put(json, "name", enemy.name);
        json.Key("boss");
        json.Bool(enemy.boss);
        json.Key("friend");
        json.Bool(enemy.friendly);
        json.Key("way");
        putWay(json, sheet, enemy.id, first, moments);
        json.EndObject();
    }
    json.EndArray();

    json.Key("markers");
    json.StartArray();
    for (const WorldMarker& marker : plan.markers) {
        json.StartObject();
        json.Key("is");
        json.Int(static_cast<int>(marker.is));
        put(json, "east", marker.spot.east);
        put(json, "north", marker.spot.north);
        json.Key("room");
        json.Int(marker.room);
        put(json, "at", secondsOf(plan, marker.at));
        put(json, "until", marker.until ? secondsOf(plan, *marker.until) : plan.seconds + 1);
        json.EndObject();
    }
    json.EndArray();
    json.Key("floor");
    putFloor(json, onFloor(plan, sheet, first, moments));

    std::set<uint32_t> spells;
    json.Key("casts");
    json.StartArray();
    for (const SheetCast& cast : sheet.casts()) {
        if (!within(cast.begins)) continue;
        spells.insert(cast.cast->spell);
        json.StartObject();
        put(json, "title", cast.title);
        json.Key("spell");
        json.Uint(cast.cast->spell);
        put(json, "at", cast.begins);
        put(json, "lands", cast.lands);
        json.EndObject();
    }
    json.EndArray();

    // What there is to do, for everybody and for each of them
    std::vector<std::vector<Duty>> duties;
    for (size_t p = 0; p < plan.players.size(); ++p) duties.push_back(dutiesOf(plan, sheet, p));
    json.Key("steps");
    json.StartArray();
    for (size_t i = 0; i < sheet.steps().size(); ++i) {
        const Step& step = sheet.steps()[i];
        if (!within(step.at)) continue;
        if (step.state == Step::State::Ignored && noteOf(plan, sheet, step).empty()) continue;
        json.StartObject();
        put(json, "at", step.at);
        if (!step.casts.empty()) {
            const SheetCast& cast = sheet.casts()[step.casts.front()];
            put(json, "title", cast.title);
            json.Key("spell");
            json.Uint(cast.cast->spell);
        }
        if (const std::string& note = noteOf(plan, sheet, step); !note.empty()) put(json, "note", note);
        if (!step.jobs.empty() || !step.moves.empty()) put(json, "says", saysOf(plan, sheet, step));
        json.Key("yours");
        json.StartObject();
        for (size_t p = 0; p < duties.size(); ++p) {
            const auto mine = std::ranges::find(duties[p], i, &Duty::step);
            if (mine == duties[p].end()) continue;
            json.Key(std::to_string(p).c_str());
            json.StartObject();
            put(json, "at", mine->at);
            if (mine->leaves > 0.05 && mine->leaves < mine->at - 1) put(json, "leaves", mine->leaves);
            json.Key("says");
            json.StartArray();
            for (const std::string& words : wordsFor(plan, sheet, *mine, p)) json.String(words.c_str());
            json.EndArray();
            json.EndObject();
        }
        json.EndObject();
        json.EndObject();
    }
    json.EndArray();

    json.Key("icons");
    json.StartObject();
    for (const uint32_t spell : spells) {
        const std::string png = art.icon && spell ? art.icon(spell) : std::string();
        if (!png.empty()) picture(json, std::to_string(spell).c_str(), png);
    }
    json.EndObject();
    json.EndObject();

    // Nothing somebody typed can end the script it is in
    const auto safe = [](std::string_view text) {
        std::string plain;
        plain.reserve(text.size());
        for (const char c : text) {
            if (c == '<') plain += "\\u003c";
            else plain += c;
        }
        return plain;
    };
    std::string out = page;
    out.replace(here, kHere.size(), safe({buffer.GetString(), buffer.GetSize()}));
    // All of a plan comes along as it is in its file, for AwowLab to open
    if (const size_t end = out.find("</script>", here); !stage && end != std::string::npos) {
        out.insert(end + 9, "\n" + std::string(kPlanInPage) + safe(writePlan(plan)) + "</script>");
    }
    std::string title;
    for (const char c : name) title += c == '<' ? "&lt;" : c == '&' ? "&amp;" : std::string(1, c);
    if (const size_t at = out.find("%TITLE%"); at < here) out.replace(at, 7, title);
    return out;
}

}  // namespace fight_plan

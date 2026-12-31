#include "Core/Plan/FightPlan.h"

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <charconv>

namespace fight_plan {

namespace {

// The shortest text that reads back as the same number
std::string written(double value) {
    if (value == 0) return "0";                  // and never -0
    char text[32];
    return {text, std::to_chars(text, text + sizeof(text), value).ptr};
}

std::string written(const std::string& text) {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer>(buffer).String(text.data(), static_cast<rapidjson::SizeType>(text.size()));
    return {buffer.GetString(), buffer.GetSize()};
}

std::string written(Spot spot) {
    return "[" + written(spot.east) + ", " + written(spot.north) + "]";
}

// {"id": "beam1", "at": 6}, on one line
class Entry {
public:
    void add(const std::string& name, const std::string& value) {
        text_ += (text_.empty() ? "" : ", ") + written(name) + ": " + value;
    }
    void addIf(bool said, const char* name, const std::string& value) {
        if (said) add(name, value);
    }
    void addText(const char* name, const std::string& value) { addIf(!value.empty(), name, written(value)); }
    void addNumber(const char* name, double value, double usual = 0) { addIf(value != usual, name, written(value)); }
    std::string text() const { return "{" + text_ + "}"; }

private:
    std::string text_;
};

std::string written(const Moment& moment) {
    if (moment.cast.empty()) return written(moment.seconds);
    Entry entry;
    entry.addText("cast", moment.cast);
    entry.addNumber("plus", moment.seconds);
    return entry.text();
}

std::string written(const Place& place) {
    if (place.unit.empty()) return written(place.spot);
    if (place.spot == Spot{}) return written(place.unit);
    Entry entry;
    entry.addText("unit", place.unit);
    entry.add("plus", written(place.spot));
    return entry.text();
}

std::string written(const std::pair<Moment, double>& health) {
    return "[" + written(health.first) + ", " + written(health.second) + "]";
}

std::string written(const EnemyBody& b) {
    Entry entry;
    entry.add("at", written(b.from));
    entry.add("body", written(b.body));
    entry.addNumber("size", b.size, 1);
    return entry.text();
}

template <typename Values>
std::string listOf(const Values& values) {
    std::string list;
    for (const auto& value : values) list += (list.empty() ? "" : ", ") + written(value);
    return "[" + list + "]";
}

// One by itself, more as a list
template <typename Values>
std::string oneOrList(const Values& values) {
    return values.size() == 1 ? written(values.front()) : listOf(values);
}

std::string written(const Groups& groups) {
    Entry entry;
    for (const auto& [name, people] : groups) entry.add(name, oneOrList(people));
    return entry.text();
}

std::string written(const Crowd& crowd) {
    std::vector<std::string> sizes;
    for (const Crowd::Size& size : crowd.sizes) sizes.push_back(std::to_string(size.fewest) + (size.most == 0 ? "+" : size.most == size.fewest ? "" : "-" + std::to_string(size.most)));
    Entry entry;
    entry.add("sizes", listOf(sizes));
    entry.addNumber("within", crowd.within, Crowd{}.within);
    return entry.text();
}

const char* nameOf(Shape shape) {
    switch (shape) {
        case Shape::Stack: return "stack";
        case Shape::Spread: return "spread";
        case Shape::Line: return "line";
        case Shape::Ring: return "ring";
    }
    return "stack";
}

std::string written(const Player& p) {
    Entry entry;
    entry.addText("id", p.id);
    entry.addIf(p.name != p.id, "name", written(p.name));
    entry.add("spec", written(p.spec));
    return entry.text();
}

std::string written(const Enemy& e) {
    Entry entry;
    entry.addText("id", e.id);
    entry.addIf(e.name != e.id, "name", written(e.name));
    entry.addNumber("npc", e.npc);
    entry.addIf(e.boss, "boss", "true");
    entry.addIf(e.friendly, "friend", "true");
    entry.add("at", written(e.at));
    entry.addIf(e.from != Moment{}, "from", written(e.from));
    if (e.until) entry.add("until", written(*e.until));
    entry.addIf(!e.health.empty(), "health", listOf(e.health));
    entry.addIf(!e.bodies.empty(), "bodies", listOf(e.bodies));
    return entry.text();
}

std::string written(const FightStage& stage) {
    Entry entry;
    entry.addText("name", stage.name);
    entry.addNumber("phase", stage.phase);
    entry.add("at", written(stage.at));
    entry.addIf(!stage.groups.empty(), "groups", written(stage.groups));
    entry.addNumber("room", stage.room, 1);
    entry.addNumber("map", stage.map);
    return entry.text();
}

std::string written(const Cast& c) {
    Entry entry;
    entry.addText("id", c.id);
    entry.addText("by", c.by);
    entry.add("spell", written(c.spell));
    entry.addText("name", c.name);
    entry.add("at", written(c.at));
    entry.addNumber("seconds", c.seconds);
    entry.addIf(!c.targets.empty(), "target", oneOrList(c.targets));
    entry.addIf(c.fromCaster, "drawn", "\"caster\"");
    entry.addNumber("shows", c.shows);
    entry.addNumber("radius", c.radius);
    entry.addIf(c.goes != Cast::Goes::Each, "goes", c.goes == Cast::Goes::Chain ? "\"chain\"" : "\"middle\"");
    entry.addIf(c.hits != Cast::Hits::NotSaid, "hits", c.hits == Cast::Hits::Inside ? "\"inside\"" : "\"outside\"");
    entry.addIf(!c.spares.empty(), "spares", oneOrList(c.spares));
    if (c.drifts) entry.add("drifts", written(*c.drifts));
    entry.addNumber("width", c.width);
    entry.addNumber("arc", c.arc);
    entry.addNumber("length", c.length);
    entry.addIf(!c.turns.empty(), "turns", listOf(c.turns));
    entry.addNumber("rays", c.rays);
    entry.addNumber("spins", c.spins);
    entry.addIf(!c.crowd.sizes.empty(), "crowd", written(c.crowd));
    entry.addNumber("nth", c.nth);
    entry.addIf(c.ignored, "ignored", "true");
    entry.addText("note", c.note);
    return entry.text();
}

std::string written(const Job& job) {
    Entry entry;
    entry.addText("id", job.id);
    entry.addText("does", std::string(nameOf(job.does)));
    entry.addText("name", job.name);
    entry.addText("cast", job.cast);
    entry.addIf(!job.whoever.empty(), "whoever", oneOrList(job.whoever));
    entry.addIf(!job.instead.empty(), "instead", oneOrList(job.instead));
    entry.addNumber("debuff", job.debuff);
    entry.addNumber("lasts", job.lasts);
    entry.addNumber("rest", job.rest);
    entry.addIf(!job.crowd.sizes.empty(), "crowd", written(job.crowd));
    return entry.text();
}

std::string written(const Mark& m) {
    Entry entry;
    entry.add("on", oneOrList(m.on));
    entry.add("spell", written(m.spell));
    entry.addText("name", m.name);
    entry.addText("by", m.by);
    entry.add("at", written(m.at));
    entry.addNumber("seconds", m.seconds);
    entry.addIf(m.buff, "buff", "true");
    entry.addIf(m.shows, "shows", "true");
    entry.addNumber("radius", m.radius);
    return entry.text();
}

std::string written(const Move& m, size_t place) {
    Entry entry;
    entry.add("who", oneOrList(m.who));
    entry.add(m.thereBy ? "by" : "at", written(m.at));
    if (m.until) entry.add("until", written(*m.until));
    entry.addIf(m.back, "back", "true");
    entry.add("to", written(m.to));
    const bool sized = m.size != usualSize(m.shape);
    entry.addIf(sized || m.shape != Shape::Stack, "shape", written(std::string(nameOf(m.shape))));
    entry.addIf(sized, "size", written(m.size));
    entry.addNumber("turn", m.turn);
    entry.addIf(!m.places.empty(), "places", listOf(m.places));
    entry.addNumber("speed", m.speed, Move{}.speed);
    entry.addNumber("spread", m.spread);
    entry.addNumber("number", m.number, usualNumber(place));
    entry.addNumber("thrown", m.thrown);
    entry.addNumber("close", m.close);
    entry.addIf(m.rough, "rough", "true");
    entry.addText("note", m.note);
    return entry.text();
}

std::string written(const Death& d) {
    Entry entry;
    entry.addText("who", d.who);
    entry.add("at", written(d.at));
    if (d.back) entry.add("back", written(*d.back));
    return entry.text();
}

std::string written(const Between& b) {
    Entry entry;
    entry.addText("is", std::string(nameOf(b.is)));
    entry.addNumber("yards", b.yards, usualYards(b.is));
    entry.addIf(!b.with.empty(), "with", written(b.with));
    return entry.text();
}

std::string written(const WorldMarker& m) {
    Entry entry;
    entry.addText("marker", std::string(nameOf(m.is)));
    entry.add("to", written(m.spot));
    entry.addNumber("room", m.room, 1);
    entry.addIf(m.at != Moment{}, "at", written(m.at));
    if (m.until) entry.add("until", written(*m.until));
    return entry.text();
}

// The whole file: what the plan is about first, then its lists with an entry on each line
class File {
public:
    void add(const char* name, const std::string& value) { text_ += (text_.empty() ? "" : ",\n") + begun(name) + value; }

    template <typename Lines>
    void addLines(const char* name, const char* brackets, const Lines& lines) {
        if (lines.empty()) return;
        text_ += ",\n\n" + begun(name) + brackets[0];
        const char* before = "\n";
        for (const std::string& line : lines) {
            text_ += before + ("    " + line);
            before = ",\n";
        }
        text_ += std::string("\n  ") + brackets[1];
    }

    template <typename Values>
    void addList(const char* name, const Values& values) {
        std::vector<std::string> lines;
        for (const auto& value : values) lines.push_back(written(value));
        addLines(name, "[]", lines);
    }

    void addGroups(const char* name, const Groups& groups) {
        std::vector<std::string> lines;
        for (const auto& [group, people] : groups) lines.push_back(written(group) + ": " + oneOrList(people));
        addLines(name, "{}", lines);
    }

    void addBetween(const Betweens& between) {
        if (between == usualBetween()) return;
        if (between.empty()) add("between", "{}");
        std::vector<std::string> lines;
        for (const auto& [role, one] : between) lines.push_back(written(role) + ": " + written(one));
        addLines("between", "{}", lines);
    }

    std::string text() const { return "{\n" + text_ + "\n}\n"; }

private:
    static std::string begun(const char* name) { return "  " + written(std::string(name)) + ": "; }

    std::string text_;
};

}  // namespace

std::string writePlan(const FightPlan& plan) {
    File file;
    file.add("format", written(kFormat));
    if (!plan.name.empty()) file.add("name", written(plan.name));
    if (!plan.names.empty()) file.add("names", written(plan.names));
    file.add("encounter", written(plan.encounter));
    file.add("encounterName", written(plan.encounterName));
    file.add("difficulty", written(plan.difficulty));
    file.add("seconds", written(plan.seconds));
    if (plan.map != 0) file.add("map", written(plan.map));
    if (plan.middleX != 0 || plan.middleY != 0) file.add("middle", written(Spot{plan.middleX, plan.middleY}));
    file.addList("players", plan.players);
    file.addGroups("groups", plan.groups);
    file.addList("stages", plan.stages);
    file.addBetween(plan.between);
    file.addList("enemies", plan.enemies);
    file.addList("casts", plan.casts);
    file.addList("jobs", plan.jobs);
    file.addGroups("assigned", plan.assigned);
    file.addList("marks", plan.marks);
    std::vector<std::string> moves;
    for (size_t i = 0; i < plan.moves.size(); ++i) moves.push_back(written(plan.moves[i], i));
    file.addLines("moves", "[]", moves);
    file.addList("deaths", plan.deaths);
    file.addList("markers", plan.markers);
    return file.text();
}

}  // namespace fight_plan

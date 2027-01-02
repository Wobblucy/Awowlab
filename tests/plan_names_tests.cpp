// The promise to people: a plan's file never says who they are, unless they choose to.
#include <catch2/catch_test_macros.hpp>
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanFight.h"
#include "Core/Plan/PlanCheck.h"
#include "Core/Plan/PlanNames.h"
#include "Core/Plan/PlanPage.h"
#include "Core/Plan/PlanSheet.h"

#include <rapidjson/document.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace fight_plan;

namespace {

const std::vector<std::string> kPeople{"Testadin", "Fr\xC3\xB6stwyn", "\xEB\xB6\x88\xEA\xBD\x83\xEB\xB2\x95"};

struct Folder {
    std::filesystem::path path;
    explicit Folder(const char* name) : path(std::filesystem::temp_directory_path() / (std::string("awowlab_names_") + name)) {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~Folder() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

// Names where people have them, and in everything somebody can type
FightPlan namedPlan() {
    FightPlan plan;
    plan.name = "Testadin's plan";
    plan.encounter = 3541;
    plan.encounterName = "Test Boss";
    plan.seconds = 60;
    plan.players = {{"p1", kPeople[0], 66}, {"p2", kPeople[1], 64}, {"p3", kPeople[2], 65}};
    Enemy boss;
    boss.id = "boss";
    boss.name = "Test Boss";
    boss.boss = true;
    plan.enemies = {boss};
    plan.groups["With " + kPeople[1]] = {"p1", "p2"};
    Cast cast;
    cast.id = "c1";
    cast.by = "boss";
    cast.spell = 100;
    cast.name = "Test Spell";
    cast.at = {{}, 10};
    cast.seconds = 2;
    cast.note = kPeople[0] + " goes left, then " + kPeople[1];
    plan.casts = {cast};
    Move move;
    move.who = {"everyone"};
    move.note = "Behind " + kPeople[2];
    plan.moves = {move};
    Job job;
    job.id = "j1";
    job.does = Does::Soak;
    job.name = kPeople[2] + " left";
    job.cast = "c1";
    plan.jobs = {job};
    plan.assigned["j1"] = {"p3"};
    return plan;
}

bool holdsAName(const std::string& text) {
    for (const std::string& name : kPeople) {
        if (text.contains(name)) return true;
    }
    return text.contains("Frostwyn") || text.contains("testadin");
}

std::string bytesOf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

TEST_CASE("the check for names would notice one", "[fight-plan][plan-names]") {
    CHECK(holdsAName(writePlan(namedPlan())));
}

TEST_CASE("a plan's file holds no names, and this PC still knows them", "[fight-plan][plan-names]") {
    const Folder folder("kept");
    NameBook book(folder.path / "names");
    FightPlan plan = namedPlan();
    book.dress(plan);
    const auto text = book.textOf(plan);
    REQUIRE(text);
    const auto file = folder.path / "plan.awplan";
    REQUIRE(writePlanFile(file, *text, {}, &book));
    CHECK_FALSE(holdsAName(bytesOf(file)));

    // Another start of the app
    NameBook later(folder.path / "names");
    auto read = readPlan(bytesOf(file));
    REQUIRE(read);
    later.dress(*read);
    CHECK(read->name == plan.name);
    CHECK(read->jobs[0].name == plan.jobs[0].name);
    CHECK(read->casts[0].note == plan.casts[0].note);
    CHECK(read->moves[0].note == plan.moves[0].note);
    CHECK(read->groups == plan.groups);
    for (size_t i = 0; i < kPeople.size(); ++i) CHECK(read->players[i].name == kPeople[i]);

    // Somebody else's PC
    NameBook elsewhere(folder.path / "other");
    auto theirs = readPlan(bytesOf(file));
    REQUIRE(theirs);
    elsewhere.dress(*theirs);
    CHECK_FALSE(holdsAName(writePlan(*theirs)));
}

TEST_CASE("a note full of names is saved, opens again and comes back whole", "[fight-plan][plan-names]") {
    const Folder folder("notes");
    NameBook book(folder.path / "names");
    FightPlan plan = namedPlan();
    plan.players.clear();
    for (int i = 0; i < 12; ++i) plan.players.push_back({"p" + std::to_string(i + 1), std::string(1, static_cast<char>('A' + i)) + "xo", 250});
    plan.groups.clear();
    plan.assigned.clear();
    std::string& note = plan.casts[0].note;
    note.clear();
    while (note.size() + 4 <= kLongestNote) note += plan.players[note.size() / 4 % 12].name + " ";
    plan.moves[0].note = note;
    book.dress(plan);
    const auto text = book.textOf(plan);
    REQUIRE(text);
    auto read = readPlan(*text);
    REQUIRE(read);
    CHECK(read->casts[0].note.size() <= kLongestNote);
    CHECK_FALSE(read->casts[0].note.contains("Axo"));
    NameBook(folder.path / "names").dress(*read);
    CHECK(read->casts[0].note == note);
    CHECK(read->moves[0].note == note);
    CHECK(readPlan(book.shared(plan, false)));

    // A file from before, and no half letter at the end
    std::string old = writePlan(plan);
    const std::string longer = std::string(kLongestNote - 1, 'x') + "\xC3\xB6 and more";
    old.replace(old.find(note), note.size(), longer);
    const auto cut = readPlan(old);
    REQUIRE(cut);
    CHECK(cut->casts[0].note == std::string(kLongestNote - 1, 'x'));
}

TEST_CASE("a plan's file copied in Explorer has its own people", "[fight-plan][plan-names]") {
    const Folder folder("copied");
    NameBook book(folder.path / "names");
    FightPlan plan = namedPlan();
    book.dress(plan);
    const auto first = folder.path / "plan.awplan", second = folder.path / "plan - Copy.awplan";
    REQUIRE(writePlanFile(first, *book.textOf(plan), {}, &book));
    std::filesystem::copy_file(first, second);

    auto copy = *readPlan(bytesOf(second));
    book.dress(copy);
    const std::string key = copy.names;
    book.part(copy, second);
    CHECK(copy.names != key);
    CHECK(copy.players[0].name == kPeople[0]);
    copy.players[0].name = "Somebodyelse";
    REQUIRE(writePlanFile(second, *book.textOf(copy), bytesOf(second), &book));

    for (const auto& [file, name] : {std::pair(first, kPeople[0]), std::pair(second, std::string("Somebodyelse"))}) {
        NameBook later(folder.path / "names");
        auto read = *readPlan(bytesOf(file));
        later.dress(read);
        const std::string own = read.names;
        later.part(read, file);
        CHECK(read.names == own);                // nobody shares it any more
        CHECK(read.players[0].name == name);
    }
}

TEST_CASE("a plan that can't be saved is put somewhere else", "[fight-plan][plan-names]") {
    const Folder folder("rescued");
    const auto beside = rescuePlan(folder.path / "My plan.awplan", "text", {folder.path / "other"});
    REQUIRE(beside);
    CHECK(beside->parent_path() == folder.path);
    CHECK(bytesOf(*beside) == "text");
    // A file where its folder should be: nothing can be written there
    std::ofstream(folder.path / "file") << "x";
    const auto away = rescuePlan(folder.path / "file" / "My plan.awplan", "text", {folder.path / "other"});
    REQUIRE(away);
    CHECK(away->parent_path() == folder.path / "other");
    CHECK_FALSE(rescuePlan(folder.path / "file" / "My plan.awplan", "text", {}));
}

TEST_CASE("a shared copy has names only when asked for", "[fight-plan][plan-names]") {
    const Folder folder("shared");
    NameBook book(folder.path);
    FightPlan plan = namedPlan();
    book.dress(plan);
    REQUIRE(book.textOf(plan));
    const std::string without = book.shared(plan, false), with = book.shared(plan, true);
    CHECK_FALSE(holdsAName(without));
    REQUIRE(readPlan(without));
    CHECK(readPlan(without)->players.size() == 3);
    const auto named = readPlan(with);
    REQUIRE(named);
    for (size_t i = 0; i < kPeople.size(); ++i) CHECK(named->players[i].name == kPeople[i]);
    // The copy can't be traced to the plan here
    CHECK((plan.names.empty() || !without.contains(plan.names)));
}

TEST_CASE("a pasted list of names finds its players", "[fight-plan][plan-names]") {
    // Two tanks, a healer, a mage and a hunter
    const std::vector<Player> raid{{"a", "Tank 1", 73}, {"b", "Tank 2", 66}, {"c", "Healer 1", 257}, {"d", "Mage", 64}, {"e", "Hunter", 254}};
    const auto named = [&](std::string_view list) {
        std::string out;
        for (const Player& player : namedFrom(raid, list)) out += player.name + ":" + std::to_string(player.spec) + " ";
        return out;
    };
    CHECK(named("Ana\r\nBo\r\n\r\nCy\r\n") == "Ana:73 Bo:66 Cy:257 Mage:64 Hunter:254 ");
    CHECK(named("Ana, Bo") == "Ana:73 Bo:66 Healer 1:257 Mage:64 Hunter:254 ");
    // By class wherever one is said, and the others in between
    CHECK(named("1. Dee - Mage\n2. Eve (Hunter)\n3. Cy\tHoly Priest\n4. Ana-Somerealm Protection Warrior\n5. Bo") == "Ana:73 Bo:66 Cy:257 Dee:64 Eve:254 ");
    // A class nobody plays yet takes the place of the same role
    CHECK(named("Dee Warlock\nCy Restoration Druid\nBo Blood Death Knight") == "Tank 1:73 Bo:250 Cy:105 Mage:64 Dee:265 ");
    CHECK(named("Hunter Mage").contains("Hunter:64"));      // that is what they are called
    CHECK(named("Fr\xC3\xB6stwyn DeathKnight\n\xEB\xB6\x88\xEA\xBD\x83 mage").contains("\xEB\xB6\x88\xEA\xBD\x83:64"));
    // Whoever there is no place for, and a list of the same people again
    std::vector<Player> left;
    const std::vector<Player> full = namedFrom(raid, "Ana\nBo\nCy\nDee Mage\nEve Hunter\nFay Warlock\nGil", &left);
    REQUIRE(left.size() == 2);
    CHECK(left[1].name == "Gil");
    CHECK(left[1].spec == 0);
    std::vector<Player> again = namedFrom(raid, listOf(full), &left);
    CHECK(left.empty());
    CHECK(again == full);
    CHECK(isCalled("Anna", "anna-Somerealm"));
    CHECK_FALSE(isCalled("Anna", "Ann"));
    CHECK_FALSE(isCalled("", ""));
    CHECK(named(" \n,;\n12.") == "Tank 1:73 Tank 2:66 Healer 1:257 Mage:64 Hunter:254 ");
}

TEST_CASE("a raid list is read the way raids write it", "[fight-plan][plan-names]") {
    // Protection Warrior, Blood, Holy Priest, Restoration Druid, Fire, Beast Mastery, Outlaw, Havoc
    const std::vector<Player> raid{{"a", "Tank 1", 73}, {"b", "Tank 2", 250}, {"c", "Healer 1", 257}, {"d", "Healer 2", 105}, {"e", "Mage", 63}, {"f", "Hunter", 253}, {"g", "Rogue", 260}, {"h", "Demon Hunter", 577}};
    std::vector<Player> left;
    const auto named = [&](std::string_view list) {
        std::string out;
        for (const Player& player : namedFrom(raid, list, &left)) out += (out.empty() ? "" : " ") + player.name;
        return out;
    };
    const std::string all = "Ana Bo Cy Dee Eve Fay Gil Hal";
    // Headings, in every dress, and what stands over it all
    CHECK(named("Raid sign-ups (Wed 8pm)\n\n**Tanks**\n1. Ana - Prot Warrior\n2. Bo - Blood DK\n\n**Healers**\nCy (Holy Priest)\nDee - rdruid\n\n**DPS**\nEve, Fire Mage\nFay BM\nGil - Outlaw\nHal, DH\n") == all);
    CHECK(left.empty());
    CHECK(named("DPS (4)\nEve\nFay\nGil\nHal\nHealers (2)\nCy\nDee\nTanks (2)\nAna\nBo") == "Ana Bo Cy Dee Eve Fay Gil Hal");
    CHECK(named("## Melee\nGil\nHal\n## Ranged\nEve\nFay\n## Healers\nCy\nDee\n## Main Tank\nAna\n## Off Tank\nBo") == all);
    CHECK(named(":Tanks: Tanks (2)\n:Protection: 1 Ana\n:Blood: 2 Bo\nMage (1)\n:Fire: 3 Eve\nPriest (1)\n:Holy: 4 Cy") == "Ana Bo Cy Healer 2 Eve Hunter Rogue Demon Hunter");
    // In one go
    CHECK(named("Tanks: Ana, Bo\nHealers: Cy, Dee\nMelee: Gil, Hal\nRanged: Eve, Fay") == all);
    CHECK(named("Tanks - Ana, Bo\nHealers - Cy Holy Priest, Dee\nFay Hunter, Eve Mage") == "Ana Bo Cy Dee Eve Fay Rogue Demon Hunter");
    // A sheet with everything in its own column, and people somebody pinged
    CHECK(named("Name,Class,Spec,Realm\nDee,Druid,Restoration,Somerealm\nHal,Demon Hunter,Havoc,Somerealm\nBo,Death Knight,Blood,Otherrealm") == "Tank 1 Bo Healer 1 Dee Mage Hunter Rogue Hal");
    CHECK(named("@Ana warrior tank\n- *Bo*\n\xE2\x80\xA2 Hal vdh") == "Ana Hal Bo Healer 2 Mage Hunter Rogue Demon Hunter");
    // Who stays at home gets no place by themselves
    CHECK(named("Tanks\nAna\nBo\nBench\nIda Mage\nJon") == "Ana Bo Healer 1 Healer 2 Mage Hunter Rogue Demon Hunter");
    REQUIRE(left.size() == 2);
    CHECK(left[0].name == "Ida");
    // One too many
    CHECK(named("Tanks: Ana, Bo, Kim\nHealers: Cy, Dee").starts_with("Ana Bo Cy Dee Kim"));
    // The same class in another role is no reason to take somebody's place
    CHECK(named("Ana Protection Paladin\nCy Holy Paladin\nFay Shadow Priest\nEve Frost Mage") == "Tank 1 Ana Healer 1 Cy Eve Fay Rogue Demon Hunter");
    CHECK(left.size() == 0);
    // They are called that
    CHECK(named("Frost\nHunter\nHoly - Holy Priest").contains("Holy"));
    CHECK(namedFrom(raid, "Frost\nHunter")[0].name == "Frost");
    CHECK(namedFrom(raid, "Frost\nHunter")[1].name == "Hunter");
}

TEST_CASE("a plan's web page has the plan in it and nobody's name", "[fight-plan][plan-names]") {
    const Folder folder("page");
    NameBook book(folder.path);
    FightPlan plan = namedPlan();
    plan.casts[0].note = "</script><b>" + kPeople[0];
    plan.name = "Us & <them>";
    book.dress(plan);
    const std::string page = bytesOf(std::filesystem::path(HASTE_BUFFS_DIR) / "plan_page.html");
    REQUIRE(page.contains("%TITLE%"));
    PageArt art;
    art.floors[1] = {"png", -5268, 1750, 260};
    art.icon = [](uint32_t spell) { return spell == 100 ? std::string("icon") : std::string(); };
    const auto made = [&](const FightPlan& one) {
        const std::string out = pageFor(one, page, art);
        const std::string begins = "type=\"application/json\">";
        const size_t from = out.find(begins) + begins.size(), until = out.find("</script>", from);
        CHECK_FALSE(out.contains("%PLAN%"));
        CHECK(out.contains("<title>Us &amp; &lt;them></title>"));
        rapidjson::Document json;
        json.Parse(out.substr(from, until - from).c_str());     // so what somebody typed didn't end it
        REQUIRE_FALSE(json.HasParseError());
        return std::pair(out, std::move(json));
    };
    const auto shared = readPlan(book.shared(plan, false));
    REQUIRE(shared);
    const auto [without, json] = made(*shared);
    CHECK_FALSE(holdsAName(without));
    CHECK(json["players"].Size() == 3);
    CHECK(json["rooms"]["1"]["png"] == "data:image/png;base64,cG5n");
    CHECK(json["icons"]["100"] == "data:image/png;base64,aWNvbg==");
    CHECK(holdsAName(made(plan).first));

    // Every moment of everybody's way can be told from what is written
    const PlannedFight fight = playPlan(*shared);
    const PlanSheet sheet(*shared, fight);
    for (size_t p = 0; p < shared->players.size(); ++p) {
        int east = 0, north = 0;
        size_t moment = 0;
        const auto check = [&] {
            const Spot at = sheet.whereIs(shared->players[p].id, static_cast<double>(moment++) * 0.5);
            CHECK(std::hypot(at.east - east / 10.0, at.north - north / 10.0) < 0.1);
        };
        for (const auto& step : json["players"][static_cast<rapidjson::SizeType>(p)]["way"].GetArray()) {
            if (step.IsInt()) {
                for (int i = 0; i < step.GetInt(); ++i) check();
                continue;
            }
            REQUIRE(step.Size() == 2);
            east += step[0].GetInt();
            north += step[1].GetInt();
            check();
        }
        CHECK(moment == 121);
    }
    CHECK(pageFor(plan, "nothing to fill in", art).empty());

    // AwowLab opens the page as it does the plan's file
    const auto there = [&](const std::string& text) {
        REQUIRE(writeWhole(folder.path / "page.html", text));
        return readPlanFile(folder.path / "page.html");
    };
    const auto opened = there(without);
    REQUIRE(opened);
    const auto again = readPlan(*opened);
    REQUIRE(again);
    CHECK(writePlan(*again) == writePlan(*shared));
    CHECK_FALSE(there("<!DOCTYPE html><title>Something else</title>"));

    // Of one stage there is only what happens in it
    FightPlan two = *shared;
    two.stages = {{"One", 0, {}, {}}, {"Two", 0, {{}, 30}, {}}};
    for (size_t stage = 0; stage < 2; ++stage) {
        const std::string out = pageFor(two, page, art, stage);
        const std::string begins = "type=\"application/json\">";
        const size_t from = out.find(begins) + begins.size();
        rapidjson::Document part;
        part.Parse(out.substr(from, out.find("</script>", from) - from).c_str());
        REQUIRE_FALSE(part.HasParseError());
        CHECK(part["stages"].Size() == 1);
        CHECK_FALSE(out.contains(kPlanInPage));
        CHECK(part["from"].GetDouble() == (stage == 0 ? 0 : 30));
        CHECK(part["seconds"].GetDouble() == (stage == 0 ? 30 : 60));
        for (const auto& cast : part["casts"].GetArray()) {
            CHECK(cast["at"].GetDouble() >= part["from"].GetDouble());
            CHECK(cast["at"].GetDouble() < part["seconds"].GetDouble());
        }
    }
}

TEST_CASE("a plan written by hand is copied without its names", "[fight-plan][plan-names]") {
    const Folder folder("copied");
    NameBook book(folder.path);
    const auto copy = book.copyOf(writePlan(namedPlan()));
    REQUIRE(copy);
    CHECK_FALSE(holdsAName(*copy));
}

TEST_CASE("a masked plan shows nobody's name", "[fight-plan][plan-names]") {
    const Folder folder("masked");
    NameBook book(folder.path);
    FightPlan plan = namedPlan();
    book.dress(plan);
    REQUIRE(book.textOf(plan));
    const NameBook::Masked masked = book.masked(plan);
    CHECK_FALSE(holdsAName(masked.plan.name));
    CHECK_FALSE(holdsAName(masked.plan.jobs[0].name));
    for (const Player& player : masked.plan.players) CHECK_FALSE(holdsAName(player.name));
    for (const auto& [group, shown] : masked.groups) CHECK_FALSE(holdsAName(shown));
    CHECK_FALSE(holdsAName(book.clean("could not read TESTADIN, Frostwyn and " + kPeople[2])));
}

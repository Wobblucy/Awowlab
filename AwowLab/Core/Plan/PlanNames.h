#pragma once
#include "Core/Plan/FightPlan.h"

#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Who is who in a plan. On this PC a plan shows real names. The file it is kept in never has them: everybody has a
// stand-in there, such as "Healer 2", and who that is stays in a file of its own that no plan is stored with. So a plan's
// file can be handed around however somebody likes.
namespace fight_plan {

// What a plan's file doesn't say
struct NameRecord {
    struct Person {
        std::string says;                // the stand-in, which only one of them has
        std::string name;

        bool operator==(const Person&) const = default;
    };
    struct Text {                        // somebody is named in it
        std::string of;                  // "plan", "job:cast3a"
        std::string says;
        std::string text;

        bool operator==(const Text&) const = default;
    };
    std::vector<Person> people;
    std::vector<Text> texts;
    std::vector<std::string> before;     // names it had once, which a text may still have

    bool empty() const { return people.empty() && texts.empty(); }
    bool operator==(const NameRecord&) const = default;
};

// Whether this is no name of anybody: "Healer 2", "Frost Mage"
bool isStandIn(std::string_view name);

// The names people have, for finding them in a text: in any case, with or without accents, "Anna's" too
class NameFinder {
public:
    // The first to say what somebody is called keeps it
    void add(std::string_view name, const std::string& standIn);
    void addAll(const NameFinder& others, const NameFinder& except);
    bool has(std::string_view text) const { return clean(text) != text; }
    std::string clean(std::string_view text) const;

private:
    std::unordered_map<std::wstring, std::string> words_;                // plain letters: found as a word
    std::vector<std::pair<std::wstring, std::string>> anywhere_;         // others, the longest first
};

// A list of names somebody has, one on each line or with commas: "Anna", "Anna Mage", "3. Anna - Holy Pala", with or without "Tanks" or
// "Healers (4)" over them. What each player of the plan is called and plays then. Whoever has a class in the list gets a player who plays
// that, or becomes one; then whoever has a role; the others fill what is left from the top. Players nobody is there for stay as they are.
// `left` gets whoever there was no place for, and who is on the bench.
std::vector<Player> namedFrom(std::vector<Player> players, std::string_view list, std::vector<Player>* left = nullptr);
// These people as such a list
std::string listOf(const std::vector<Player>& players);

struct Hidden {
    FightPlan plan;
    NameRecord record;
};
// The plan with stand-ins, and what it doesn't say then. Everything somebody can type is looked through, for these people
// and for `others`. Ids that are names become plain ones too, unless `keepIds`.
Hidden hideNames(const FightPlan& plan, const NameFinder& others, bool keepIds = false);
// Players, enemies, groups and jobs are called something else, wherever that is said
void renameIds(FightPlan& plan, const std::map<std::string, std::string>& now);
// The names back in, wherever the plan still has the stand-in
void showNames(FightPlan& plan, const NameRecord& record);

// The records on this PC, one for each plan, which finds its own by FightPlan::names
class NameBook {
public:
    explicit NameBook(std::filesystem::path folder);

    static std::string newKey();

    // A plan as it was read from its file gets its names. It has a key afterwards.
    void dress(FightPlan& plan) const;
    // A copy of a plan's file made in Explorer has the same key, and with it the same record: what is changed in one
    // would be changed in the other. A plan that has its names already gets a key of its own then.
    void part(FightPlan& plan, const std::filesystem::path& file) const;
    // What goes into the plan's file. Who is who is written down first.
    std::expected<std::string, std::string> textOf(FightPlan plan);
    // The same for a file that somebody else wrote and AwowLab makes a copy of
    std::expected<std::string, std::string> copyOf(const std::string& text);
    // A copy to give away, which has nothing to do with this one any more
    std::string shared(const FightPlan& plan, bool real) const;

    // The same plan for a screen others can see. Its groups keep their names, for that is what they are found by;
    // `groups` has those to show instead.
    struct Masked {
        FightPlan plan;
        std::map<std::string, std::string> groups;
    };
    Masked masked(const FightPlan& plan) const;
    // Any text without the names of anybody in a plan here
    std::string clean(std::string_view text) const { return everybody_.clean(text); }

private:
    std::filesystem::path fileOf(const std::string& key) const;
    bool keep(const std::string& key, NameRecord record);
    void meet(const NameRecord& record);

    std::filesystem::path folder_;
    std::map<std::string, NameRecord> records_;
    NameFinder everybody_;
};

}  // namespace fight_plan

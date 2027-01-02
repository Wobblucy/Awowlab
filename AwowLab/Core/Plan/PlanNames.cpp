#include "Core/Plan/PlanNames.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/NewPlan.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanMoments.h"
#include "Core/SpecJobs.h"
#include "Core/SpellNameDatabase.h"
#include "Core/Utils/FileNameUtils.h"
#include "Parser/SpecializationColors.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <system_error>
#include <unordered_set>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace fight_plan {

namespace {

// ---- Letters --------------------------------------------------------------------------------------------------------

std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// Written without spaces between words
bool isDense(wchar_t c) { return (c >= 0x1100 && c <= 0x11FF) || (c >= 0x2E80 && c <= 0xDFFF) || (c >= 0xF900 && c <= 0xFAFF); }

WORD typeOf(DWORD which, wchar_t c) {
    WORD type = 0;
    GetStringTypeW(which, &c, 1, &type);
    return type;
}
bool isMark(wchar_t c) { return (typeOf(CT_CTYPE3, c) & C3_NONSPACING) != 0; }
bool isLetter(wchar_t c) { return !isDense(c) && ((typeOf(CT_CTYPE1, c) & C1_ALPHA) != 0 || isMark(c)); }
bool isCapital(wchar_t c) { return (typeOf(CT_CTYPE1, c) & C1_UPPER) != 0; }

// A letter as it is compared: small, and without its accents
std::wstring plainLetter(wchar_t c) {
    if (isDense(c)) return std::wstring(1, c);
    CharLowerBuffW(&c, 1);
    switch (c) {
        case 0x00DF: return L"ss";
        case 0x00E6: return L"ae";
        case 0x0153: return L"oe";
        case 0x00F8: return L"o";
        case 0x0111:
        case 0x00F0: return L"d";
        case 0x00FE: return L"th";
        case 0x0142: return L"l";
        case 0x0131: return L"i";
        default: break;
    }
    wchar_t parts[8]{};
    const int count = FoldStringW(MAP_COMPOSITE, &c, 1, parts, 8);
    std::wstring out;
    for (int i = 0; i < count; ++i) {
        if (!isMark(parts[i])) out += parts[i];
    }
    return count > 0 ? out : std::wstring(1, c);
}

std::wstring plain(std::wstring_view text) {
    std::wstring out;
    for (const wchar_t c : text) out += plainLetter(c);
    return out;
}

// The words in it, as they are compared
std::vector<std::wstring> wordsIn(std::wstring_view text) {
    std::vector<std::wstring> words;
    enum class In { Nothing, Letters, Dense } in = In::Nothing;
    for (const wchar_t c : text) {
        const In now = isDense(c) ? In::Dense : isLetter(c) ? In::Letters : In::Nothing;
        if (now != In::Nothing) {
            if (now != in) words.emplace_back();
            words.back() += plainLetter(c);
        }
        in = now;
    }
    return words;
}

// ---- What is no name ------------------------------------------------------------------------------------------------

// Words for what somebody plays, in the app's language and in English
struct PlainWords {
    std::unordered_set<std::wstring> kinds;      // one of these has to be there: "Frost" may well be somebody
    std::unordered_set<std::wstring> all;
    std::string language;
};

const PlainWords& plainWords() {
    static PlainWords words;
    const std::string language = std::string(L("common.tank")) + L("common.healer") + L("common.melee") + L("common.ranged");
    if (words.language == language) return words;
    words = {};
    words.language = language;
    const auto add = [&](std::string_view text, bool kind) {
        for (std::wstring& word : wordsIn(wide(text))) {
            if (kind) words.kinds.insert(word);
            words.all.insert(std::move(word));
        }
    };
    for (const char* text : {"tank tanks healer healers heal melee ranged player raider p dps rdps mdps mt ot deathknight demonhunter beastmastery", L("common.tank"), L("common.tanks"), L("common.healer"),
                             L("common.healers"), L("common.melee"), L("common.ranged")}) {
        add(text, true);
    }
    add("main off the a b c d", false);
    size_t count = 0;
    const uint16_t* specs = parser::allSpecIds(count);
    for (size_t i = 0; i < count; ++i) {
        add(parser::getClassName(specs[i]), true);
        add(parser::wclClassName(specs[i]), true);
        add(parser::getSpecName(specs[i]), false);
    }
    return words;
}

// ---- A list of names ------------------------------------------------------------------------------------------------

using Words = std::unordered_set<std::wstring>;

// How raids write what somebody plays, for short or in other words
struct Short {
    const wchar_t* word;
    const wchar_t* means;
};
constexpr Short kShort[] = {
    {L"tanks", L"tank"}, {L"mt", L"tank"}, {L"ot", L"tank"}, {L"healers", L"healer"}, {L"heal", L"healer"}, {L"heals", L"healer"}, {L"healing", L"healer"},
    {L"mdps", L"melee dps"}, {L"rdps", L"ranged dps"}, {L"range", L"ranged"}, {L"damage", L"dps"}, {L"dd", L"dps"}, {L"dds", L"dps"},
    {L"dk", L"deathknight"}, {L"dks", L"deathknight"}, {L"bdk", L"blood deathknight"}, {L"fdk", L"frost deathknight"}, {L"udk", L"unholy deathknight"}, {L"uh", L"unholy"},
    {L"dh", L"demonhunter"}, {L"vdh", L"vengeance demonhunter"}, {L"hdh", L"havoc demonhunter"}, {L"veng", L"vengeance"},
    {L"pala", L"paladin"}, {L"pally", L"paladin"}, {L"hpal", L"holy paladin"}, {L"hpala", L"holy paladin"}, {L"ret", L"retribution"}, {L"rpal", L"retribution paladin"}, {L"prot", L"protection"},
    {L"warr", L"warrior"}, {L"warri", L"warrior"}, {L"sham", L"shaman"}, {L"shammy", L"shaman"}, {L"rsham", L"restoration shaman"}, {L"ele", L"elemental"}, {L"enh", L"enhancement"}, {L"enha", L"enhancement"}, {L"enhance", L"enhancement"},
    {L"lock", L"warlock"}, {L"aff", L"affliction"}, {L"affli", L"affliction"}, {L"demo", L"demonology"}, {L"destro", L"destruction"},
    {L"resto", L"restoration"}, {L"rdruid", L"restoration druid"}, {L"boomkin", L"balance druid"}, {L"boomie", L"balance druid"}, {L"boomy", L"balance druid"},
    {L"disc", L"discipline"}, {L"hpriest", L"holy priest"}, {L"spriest", L"shadow priest"}, {L"mw", L"mistweaver"}, {L"ww", L"windwalker"}, {L"brew", L"brewmaster"}, {L"brm", L"brewmaster"},
    {L"hunt", L"hunter"}, {L"bm", L"beastmastery hunter"}, {L"mm", L"marksmanship hunter"}, {L"surv", L"survival"}, {L"sv", L"survival hunter"},
    {L"sin", L"assassination"}, {L"assa", L"assassination"}, {L"sub", L"subtlety"}, {L"aug", L"augmentation"}, {L"pres", L"preservation"}, {L"prevoker", L"preservation evoker"}, {L"dev", L"devastation"}, {L"deva", L"devastation"},
};

std::vector<std::wstring> meaningOf(const std::wstring& word) {
    const auto it = std::ranges::find(kShort, word, [](const Short& one) { return std::wstring(one.word); });
    if (it != std::end(kShort)) return wordsIn(it->means);
    // The app's language: what its words for the roles are in ours
    for (const auto& [ours, texts] : {std::pair{L"tank", std::pair{"common.tank", "common.tanks"}}, {L"healer", {"common.healer", "common.healers"}},
                                      {L"melee", {"common.melee", "common.melee"}}, {L"ranged", {"common.ranged", "common.ranged"}}}) {
        for (const char* text : {texts.first, texts.second}) {
            if (wordsIn(wide(L(text))) == std::vector{word}) return {ours};
        }
    }
    return {word};
}

bool isRole(const std::wstring& word) { return word == L"tank" || word == L"healer" || word == L"melee" || word == L"ranged" || word == L"dps"; }
bool isClass(const std::wstring& word) { return !isRole(word) && word != L"player" && word != L"raider" && word != L"p" && plainWords().kinds.contains(word); }
// What stands over a list, or in its first row
bool isTitle(const std::wstring& word) {
    static const Words words{L"raid", L"raids", L"roster", L"group", L"groups", L"grp", L"party", L"team", L"signups", L"signup", L"sign", L"ups", L"up", L"list", L"comp", L"composition",
                             L"setup", L"name", L"names", L"class", L"spec", L"role", L"realm", L"server", L"rank", L"status", L"note", L"notes"};
    return words.contains(word);
}
bool isBench(const std::wstring& word) {
    static const Words words{L"bench", L"benched", L"standby", L"backup", L"backups", L"reserve", L"reserves", L"absent", L"absence", L"absences", L"tentative", L"declined"};
    return words.contains(word);
}
bool isAside(const std::wstring& word) {
    static const Words words{L"late", L"maybe", L"confirmed", L"yes", L"ok", L"alt", L"offspec", L"os", L"and"};
    return words.contains(word);
}

struct Listed {
    std::string name;
    Words words;             // what else is said about them
    bool bench = false;      // doesn't come along
};

// A word of a list: as it is written, and what it says about somebody. Nothing: it is a name, or nothing we know.
struct Word {
    std::string text;
    std::vector<std::wstring> says;
    bool title = false, bench = false, aside = false;
    bool known() const { return !says.empty() || title || bench || aside; }
};

std::vector<Word> readWords(std::string_view text) {
    std::vector<Word> out;
    for (size_t at = 0; at < text.size();) {
        const size_t stop = (std::min)(text.find_first_of(" \t\r,;:()[]{}<>/|*_`~#=@", at), text.size());
        const std::string_view all = text.substr(at, stop - at);
        at = stop + 1;
        const std::vector<std::wstring> parts = wordsIn(wide(all));
        if (parts.empty()) continue;             // a number, a dash
        Word& word = out.emplace_back();
        // Without their realm, and without whatever is stuck to it
        std::wstring bare = wide(all.substr(0, all.find('-') == 0 ? all.size() : all.find('-')));
        const auto part = [](wchar_t c) { return isDense(c) || isLetter(c); };
        while (!bare.empty() && !part(bare.back())) bare.pop_back();
        bare.erase(bare.begin(), std::ranges::find_if(bare, part));
        word.text = bare.empty() ? std::string(all) : narrow(bare);
        const auto every = [&](auto is) { return std::ranges::all_of(parts, is); };
        word.title = every(isTitle);
        word.bench = every(isBench);
        word.aside = every(isAside);
        for (const std::wstring& one : parts) {
            for (std::wstring& says : meaningOf(one)) {
                if (plainWords().all.contains(says)) word.says.push_back(std::move(says));
                else {
                    word.says.clear();
                    break;
                }
            }
            if (word.says.empty()) break;
        }
    }
    return out;
}

// What stands over the names that follow: "Tanks", "**Healers (4)**", "Mage:", "Bench"
struct Heading {
    Words words;
    bool bench = false;
};

std::optional<Heading> headingIn(std::string_view text, bool marked) {
    const std::vector<Word> words = readWords(text);
    if (words.empty()) return std::nullopt;
    Heading heading;
    bool role = false, more = false, title = false;
    for (const Word& word : words) {
        if (!word.known()) return std::nullopt;
        heading.bench |= word.bench;
        title |= word.title;
        for (const std::wstring& says : word.says) {
            role |= isRole(says);
            more |= !isRole(says) && (isClass(says) || !plainWords().kinds.contains(says)) && says != L"main" && says != L"off";
            heading.words.insert(says);
        }
    }
    const bool plays = std::ranges::any_of(heading.words, [](const std::wstring& says) { return isRole(says) || isClass(says); });
    if (heading.bench || title || (role && !more) || (marked && plays)) return heading;
    return std::nullopt;
}

bool isMarked(std::string_view line) {
    const size_t from = line.find_first_not_of(" \t"), to = line.find_last_not_of(" \t\r");
    if (from == std::string_view::npos) return false;
    line = line.substr(from, to - from + 1);
    if (line.back() == ':' || line.starts_with("**") || line.starts_with("__") || line.starts_with('#') || line.starts_with('[') || line.starts_with('=')) return true;
    const size_t bracket = line.find_last_of('(');           // "Mage (3)"
    return bracket != std::string_view::npos && line.back() == ')' && line.substr(bracket + 1, line.size() - bracket - 2).find_first_not_of("0123456789/ ") == std::string_view::npos;
}

std::vector<std::string_view> splitAt(std::string_view text, std::string_view signs) {
    std::vector<std::string_view> parts;
    for (size_t from = 0; from <= text.size();) {
        const size_t end = (std::min)(text.find_first_of(signs, from), text.size());
        parts.push_back(text.substr(from, end - from));
        from = end + 1;
    }
    return parts;
}

std::vector<Listed> listedIn(std::string_view list) {
    const std::vector<std::string_view> lines = splitAt(list, "\r\n");
    std::vector<Listed> all;
    Heading over;
    bool headings = false, first = true, titled = false;
    for (std::string_view line : lines) {
        if (readWords(line).empty()) continue;
        const bool top = std::exchange(first, false);
        if (const auto heading = headingIn(line, isMarked(line))) {
            over = *heading;
            headings |= !over.words.empty();
            continue;
        }
        // "Tanks: Anna, Bo"
        Heading here = over;
        bool led = false;
        for (const std::string_view sign : {std::string_view(":"), std::string_view(" - ")}) {
            const size_t at = line.find(sign);
            if (led || at == std::string_view::npos || readWords(line.substr(0, at)).empty()) continue;
            if (const auto heading = headingIn(line.substr(0, at), true)) {
                here = *heading;
                over = {};
                line = line.substr(at + sign.size());
                led = headings = true;
            }
        }
        const std::vector<std::string_view> parts = splitAt(line, ",;");
        std::vector<std::vector<Word>> people;
        bool table = false;          // "Anna, Holy, Paladin, Somerealm"
        for (const std::string_view part : parts) {
            std::vector<Word> words = readWords(part);
            if (words.empty()) continue;
            const bool named = !std::ranges::all_of(words, &Word::known);
            if (people.empty() || (named && !(table && !led && lines.size() > 1))) people.push_back(std::move(words));
            else people.back().insert(people.back().end(), words.begin(), words.end());
            table |= !named && people.size() == 1;
        }
        if (top && people.size() == 1) {
            const auto& words = people.front();
            const bool plays = std::ranges::any_of(words, [](const Word& word) { return !word.says.empty(); });
            titled = !plays && std::ranges::count_if(words, [](const Word& word) { return !word.known(); }) >= 2 &&
                     (std::ranges::any_of(words, &Word::title) || line.find_first_of("0123456789") != std::string_view::npos);
            if (titled) continue;
        }
        for (const std::vector<Word>& words : people) {
            // The name is the first word that says nothing about what they play. Somebody may be called Hunter, too.
            auto name = std::ranges::find_if_not(words, &Word::known);
            if (name == words.end()) name = words.begin();
            if (name->title && !name->says.size()) continue;
            Listed& one = all.emplace_back(name->text, here.words, here.bench);
            const bool own = std::ranges::any_of(words, [&](const Word& word) { return &word != &*name && std::ranges::any_of(word.says, isRole); });
            if (own) std::erase_if(one.words, isRole);
            for (const Word& word : words) {
                if (&word == &*name) continue;
                one.words.insert(word.says.begin(), word.says.end());
                one.bench |= word.bench;
            }
        }
    }
    return all;
}

bool says(const Listed& one, std::string_view text) {
    const std::vector<std::wstring> words = wordsIn(wide(text));
    std::wstring joined;
    for (const std::wstring& word : words) joined += word;
    return !words.empty() && (one.words.contains(joined) || std::ranges::all_of(words, [&](const std::wstring& word) { return one.words.contains(word); }));
}

bool saysClass(const Listed& one, uint16_t spec) { return says(one, parser::getClassName(spec)) || says(one, parser::wclClassName(spec)); }

// 1: that is what they do. 0: nothing about it. -1: something else.
int fitsRole(const Listed& one, uint16_t spec) {
    const Role role = roleOf(spec);
    const bool tank = one.words.contains(L"tank"), healer = one.words.contains(L"healer"), melee = one.words.contains(L"melee"), ranged = one.words.contains(L"ranged"),
               dps = one.words.contains(L"dps") || melee || ranged;
    if (!tank && !healer && !dps) return 0;
    if (role == Role::Tank) return tank ? 1 : -1;
    if (role == Role::Healer) return healer ? 1 : -1;
    if (!dps) return -1;
    return melee == ranged || (role == Role::Melee) == melee ? 1 : -1;
}

// How well a line fits what a spec is: 0 when it doesn't say who plays that
int fits(const Listed& one, uint16_t spec) {
    const bool special = says(one, parser::getSpecName(spec));
    if (!saysClass(one, spec)) {
        // A Mistweaver is a monk, but Holy could be two
        const auto also = [&](const spec_jobs::Spec& other) { return other.id != spec && std::string_view(parser::getSpecName(other.id)) == parser::getSpecName(spec) && fitsRole(one, other.id) >= 0; };
        if (!special || fitsRole(one, spec) < 0 || std::ranges::any_of(spec_jobs::kSpecs, also)) return 0;
        if (std::ranges::any_of(spec_jobs::kSpecs, [&](const spec_jobs::Spec& other) { return saysClass(one, other.id); })) return 0;
    } else {
        // A Protection Paladin doesn't take a Holy Paladin's place
        if (fitsRole(one, spec) < 0) return 0;
        bool other = false, same = special;
        for (const spec_jobs::Spec& its : spec_jobs::kSpecs) {
            if (its.id == spec || !saysClass(one, its.id) || !says(one, parser::getSpecName(its.id))) continue;
            other = true;
            same |= roleOf(its.id) == roleOf(spec);
        }
        if (other && !same) return 0;
    }
    const Role role = roleOf(spec);
    // Nobody says "damage", so a class alone is more likely that than a tank or a healer
    return 2 + (special ? 8 : 0) + (fitsRole(one, spec) > 0 ? 4 : 0) + (role == Role::Melee || role == Role::Ranged ? 1 : 0);
}

}  // namespace

std::string listOf(const std::vector<Player>& players) {
    std::string list;
    for (const Player& player : players) {
        if (!player.name.empty()) list += player.name + " - " + parser::getSpecName(player.spec) + " " + parser::getClassName(player.spec) + "\n";
    }
    return list;
}

std::vector<Player> namedFrom(std::vector<Player> players, std::string_view list, std::vector<Player>* none) {
    std::vector<Listed> left = listedIn(list), bench;
    for (Listed& one : left) {
        if (one.bench) bench.push_back(std::move(one));
    }
    std::erase_if(left, [](const Listed& one) { return one.bench; });
    std::vector<bool> named(players.size());
    const auto give = [&](size_t player, size_t line) {
        players[player].name = left[line].name;
        named[player] = true;
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(line));
    };
    const auto bestOf = [&](const Listed& one) {
        const auto best = std::ranges::max_element(spec_jobs::kSpecs, {}, [&](const spec_jobs::Spec& spec) { return fits(one, spec.id); });
        return fits(one, best->id) > 0 ? best->id : uint16_t{0};
    };
    // Who plays it already, the best fit first
    for (;;) {
        int most = 0;
        size_t who = 0, which = 0;
        for (size_t line = 0; line < left.size(); ++line) {
            for (size_t p = 0; p < players.size(); ++p) {
                const int fit = named[p] ? 0 : fits(left[line], players[p].spec);
                if (fit > most) most = fit, who = p, which = line;
            }
        }
        if (most == 0) break;
        if (const uint16_t spec = bestOf(left[which]); says(left[which], parser::getSpecName(spec))) players[who].spec = spec;
        give(who, which);
    }
    // Who plays something the plan has nobody for takes the place of somebody with the same role
    const auto takePlaces = [&](bool sameRole) {
        for (size_t line = 0; line < left.size();) {
            const uint16_t spec = bestOf(left[line]);
            size_t p = players.size();
            while (spec != 0 && p > 0 && (named[p - 1] || (sameRole && roleOf(players[p - 1].spec) != roleOf(spec)))) --p;
            if (spec == 0 || p == 0) {
                ++line;
                continue;
            }
            players[p - 1].spec = spec;
            give(p - 1, line);
        }
    };
    takePlaces(true);
    // A healer whose class nobody said is still a healer
    for (size_t p = 0; p < players.size(); ++p) {
        const auto one = std::ranges::find_if(left, [&](const Listed& line) { return bestOf(line) == 0 && fitsRole(line, players[p].spec) > 0; });
        if (!named[p] && one != left.end()) give(p, static_cast<size_t>(one - left.begin()));
    }
    // Then anybody's
    takePlaces(false);
    for (size_t p = 0; p < players.size() && !left.empty(); ++p) {
        if (!named[p]) give(p, 0);
    }
    std::ranges::move(bench, std::back_inserter(left));
    if (none) {
        none->clear();
        for (const Listed& one : left) none->push_back({{}, one.name, bestOf(one)});
    }
    return players;
}

namespace {

// ---- Everywhere a plan has a text -----------------------------------------------------------------------------------

// What somebody can type, with what it is of. Groups are apart, for they are called by their names.
template <typename Fn>
void eachText(FightPlan& plan, Fn fn) {
    fn(std::string("plan"), plan.name);
    fn(std::string("encounter"), plan.encounterName);
    for (size_t i = 0; i < plan.stages.size(); ++i) fn("stage:" + std::to_string(i), plan.stages[i].name);
    for (Enemy& enemy : plan.enemies) fn("enemy:" + enemy.id, enemy.name);
    for (Job& job : plan.jobs) fn("job:" + job.id, job.name);
    for (size_t i = 0; i < plan.casts.size(); ++i) fn("cast:" + (plan.casts[i].id.empty() ? "#" + std::to_string(i) : plan.casts[i].id), plan.casts[i].name);
    for (size_t i = 0; i < plan.marks.size(); ++i) fn("mark:" + std::to_string(i), plan.marks[i].name);
    for (size_t i = 0; i < plan.casts.size(); ++i) fn("note:" + (plan.casts[i].id.empty() ? "#" + std::to_string(i) : plan.casts[i].id), plan.casts[i].note);
    for (size_t i = 0; i < plan.moves.size(); ++i) fn("move:" + std::to_string(i), plan.moves[i].note);
}

using Ids = std::map<std::string, std::string>;

// Players, enemies, groups and jobs are called something else, wherever that is said
void rename(FightPlan& plan, const Ids& now) {
    if (now.empty()) return;
    const auto one = [&](std::string& id) {
        if (const auto it = now.find(id); it != now.end()) id = it->second;
    };
    const auto all = [&](std::vector<std::string>& ids) { std::ranges::for_each(ids, one); };
    const auto groups = [&](Groups& in) {
        Groups out;
        for (auto& [name, people] : in) {
            std::string called = name;
            one(called);
            all(people);
            out.emplace(std::move(called), std::move(people));
        }
        in = std::move(out);
    };
    for (Player& player : plan.players) one(player.id);
    for (Enemy& enemy : plan.enemies) one(enemy.id);
    groups(plan.groups);
    for (FightStage& stage : plan.stages) groups(stage.groups);
    groups(plan.assigned);
    for (Job& job : plan.jobs) {
        one(job.id);
        all(job.whoever);
        all(job.instead);
    }
    for (Cast& cast : plan.casts) {
        one(cast.by);
        for (Place& target : cast.targets) one(target.unit);
        all(cast.spares);
    }
    for (Mark& mark : plan.marks) {
        all(mark.on);
        one(mark.by);
    }
    for (Move& move : plan.moves) {
        all(move.who);
        one(move.to.unit);
    }
    for (Death& death : plan.deaths) one(death.who);
    for (auto& [role, between] : plan.between) one(between.with);
}

void renameCasts(FightPlan& plan, const Ids& now) {
    if (now.empty()) return;
    const auto one = [&](std::string& id) {
        if (const auto it = now.find(id); it != now.end()) id = it->second;
    };
    for (Cast& cast : plan.casts) one(cast.id);
    for (Job& job : plan.jobs) one(job.cast);
    eachMoment(plan, [&](Moment& moment) { one(moment.cast); });
}

bool isGamesName(const Cast& cast) {
    if (cast.spell == 0) return false;
    SpellNameDatabase& names = SpellNameDatabase::instance();
    names.loadSpellIds({cast.spell});
    return names.hasSpellName(cast.spell) && names.getSpellName(cast.spell) == cast.name;
}
bool isBoss(const std::string& name) {
    return std::ranges::any_of(raidBosses(), [&](const RaidBoss& boss) { return name == boss.name; });
}

// Tank 1, Healer 2, Mage, Mage 2
std::vector<std::string> standInsFor(const FightPlan& plan) {
    std::vector<std::string> says(plan.players.size());
    std::unordered_set<std::string> taken;
    for (size_t i = 0; i < plan.players.size(); ++i) {
        // Twice the same would be one of them later on
        if (isStandIn(plan.players[i].name) && taken.insert(plan.players[i].name).second) says[i] = plan.players[i].name;
    }
    int tanks = 0, healers = 0;
    for (size_t i = 0; i < plan.players.size(); ++i) {
        const Role role = roleOf(plan.players[i].spec);
        int number = role == Role::Tank ? ++tanks : role == Role::Healer ? ++healers : 1;
        if (!says[i].empty()) continue;
        const bool counted = role == Role::Tank || role == Role::Healer;
        const std::string what = role == Role::Tank ? L("common.tank") : role == Role::Healer ? L("common.healer") : parser::getClassName(plan.players[i].spec);
        const auto called = [&] { return counted || number > 1 ? what + " " + std::to_string(number) : what; };
        while (!taken.insert(called()).second) ++number;
        says[i] = called();
    }
    return says;
}

constexpr size_t kLongestKey = 32;

bool isKey(std::string_view key) {
    return !key.empty() && key.size() <= kLongestKey && std::ranges::all_of(key, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); });
}

// ---- Records in files -----------------------------------------------------------------------------------------------

constexpr int kRecordFormat = 1;

std::string written(const NameRecord& record) {
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> out(buffer);
    out.SetIndent(' ', 2);
    const auto text = [&](const char* key, const std::string& value) {
        out.Key(key);
        out.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
    };
    out.StartObject();
    out.Key("format");
    out.Int(kRecordFormat);
    out.Key("people");
    out.StartArray();
    for (const NameRecord::Person& person : record.people) {
        out.StartObject();
        text("says", person.says);
        text("name", person.name);
        out.EndObject();
    }
    out.EndArray();
    out.Key("texts");
    out.StartArray();
    for (const NameRecord::Text& one : record.texts) {
        out.StartObject();
        text("of", one.of);
        text("says", one.says);
        text("text", one.text);
        out.EndObject();
    }
    out.EndArray();
    out.Key("before");
    out.StartArray();
    for (const std::string& name : record.before) out.String(name.data(), static_cast<rapidjson::SizeType>(name.size()));
    out.EndArray();
    out.EndObject();
    return {buffer.GetString(), buffer.GetSize()};
}

NameRecord recordOf(const std::string& json) {
    NameRecord record;
    rapidjson::Document document;
    document.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
    if (document.HasParseError() || !document.IsObject()) return record;
    const auto list = [&](const char* name) -> const rapidjson::Value* {
        const auto it = document.FindMember(name);
        return it != document.MemberEnd() && it->value.IsArray() ? &it->value : nullptr;
    };
    const auto text = [](const rapidjson::Value& object, const char* name) -> std::string {
        if (!object.IsObject()) return {};
        const auto it = object.FindMember(name);
        return it != object.MemberEnd() && it->value.IsString() ? std::string(it->value.GetString(), it->value.GetStringLength()) : std::string();
    };
    if (const auto* people = list("people")) {
        for (const auto& one : people->GetArray()) record.people.push_back({text(one, "says"), text(one, "name")});
    }
    if (const auto* texts = list("texts")) {
        for (const auto& one : texts->GetArray()) record.texts.push_back({text(one, "of"), text(one, "says"), text(one, "text")});
    }
    if (const auto* before = list("before")) {
        for (const auto& one : before->GetArray()) {
            if (one.IsString()) record.before.emplace_back(one.GetString(), one.GetStringLength());
        }
    }
    std::erase_if(record.people, [](const NameRecord::Person& person) { return person.says.empty() || person.name.empty(); });
    return record;
}

}  // namespace

bool isStandIn(std::string_view name) {
    const std::vector<std::wstring> words = wordsIn(wide(name));
    const PlainWords& known = plainWords();
    return std::ranges::all_of(words, [&](const std::wstring& word) { return known.all.contains(word); }) &&
           (words.empty() || std::ranges::any_of(words, [&](const std::wstring& word) { return known.kinds.contains(word); }));
}

// ---- NameFinder -----------------------------------------------------------------------------------------------------

void NameFinder::add(std::string_view name, const std::string& standIn) {
    const std::wstring given = wide(name), folded = plain(given);
    if (folded.size() < 2) return;               // "A" is anything but a name
    if (std::ranges::all_of(given, isLetter)) {
        words_.try_emplace(folded, standIn);
        return;
    }
    if (std::ranges::contains(anywhere_, folded, &std::pair<std::wstring, std::string>::first)) return;
    const auto shorter = std::ranges::find_if(anywhere_, [&](const auto& one) { return one.first.size() < folded.size(); });
    anywhere_.insert(shorter, {folded, standIn});
}

void NameFinder::addAll(const NameFinder& others, const NameFinder& except) {
    for (const auto& [word, standIn] : others.words_) {
        if (!except.words_.contains(word)) words_.try_emplace(word, standIn);
    }
    for (const auto& one : others.anywhere_) {
        const auto same = [&](const auto& other) { return other.first == one.first; };
        if (std::ranges::any_of(except.anywhere_, same) || std::ranges::any_of(anywhere_, same)) continue;
        const auto shorter = std::ranges::find_if(anywhere_, [&](const auto& other) { return other.first.size() < one.first.size(); });
        anywhere_.insert(shorter, one);
    }
}

std::string NameFinder::clean(std::string_view text) const {
    if (words_.empty() && anywhere_.empty()) return std::string(text);
    const std::wstring source = wide(text);
    // Its letters as they are compared, and which of the text's each belongs to
    std::wstring folded;
    std::vector<size_t> from;
    for (size_t i = 0; i < source.size(); ++i) {
        const std::wstring letters = plainLetter(source[i]);
        folded += letters;
        from.insert(from.end(), letters.size(), i);
    }
    from.push_back(source.size());
    std::vector<size_t> firsts(source.size() + 1, folded.size());        // the other way round
    for (size_t k = folded.size(); k-- > 0;) firsts[from[k]] = k;
    for (size_t i = source.size(); i-- > 0;) firsts[i] = (std::min)(firsts[i], firsts[i + 1]);

    const auto inWord = [&](size_t i) { return i > 0 && i < source.size() && isLetter(source[i - 1]) && isLetter(source[i]); };
    const auto between = [&](size_t a, size_t b) { return folded.substr(firsts[a], firsts[b] - firsts[a]); };
    std::string out;
    size_t done = 0;                                                     // of the text
    const auto put = [&](size_t a, size_t b, const std::string& standIn) {
        out += narrow(std::wstring_view(source).substr(done, a - done)) + standIn;
        done = b;
    };
    for (size_t i = 0; i < source.size();) {
        const auto& longer = anywhere_;
        const auto found = inWord(i) || firsts[i] == firsts[i + 1] ? longer.end() : std::ranges::find_if(longer, [&](const auto& one) {
            const size_t end = firsts[i] + one.first.size();
            if (end > folded.size() || folded.compare(firsts[i], one.first.size(), one.first) != 0) return false;
            const size_t after = from[end];
            return (after == source.size() || firsts[after] == end) && !inWord(after);
        });
        if (found != longer.end()) {
            const size_t after = from[firsts[i] + found->first.size()];
            put(i, after, found->second);
            i = after;
            continue;
        }
        if (!isLetter(source[i])) {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < source.size() && isLetter(source[end])) ++end;
        const auto word = [&](size_t a, size_t b) {
            const std::wstring whole = between(a, b);
            auto it = words_.find(whole);
            if (it != words_.end()) return put(a, b, it->second), true;
            // "Annas"
            if (whole.size() < 4 || !whole.ends_with(L's')) return false;
            it = words_.find(whole.substr(0, whole.size() - 1));
            if (it == words_.end()) return false;
            put(a, b - 1, it->second);
            return true;
        };
        if (!word(i, end)) {
            // "AnnaSoak"
            for (size_t a = i, b = i + 1; b <= end; ++b) {
                if (b < end && !(isCapital(source[b]) && !isCapital(source[b - 1]))) continue;
                if (a > i || b < end) word(a, b);
                a = b;
            }
        }
        i = end;
    }
    if (done == 0) return std::string(text);
    return out + narrow(std::wstring_view(source).substr(done));
}

// ---- A plan ---------------------------------------------------------------------------------------------------------

Hidden hideNames(const FightPlan& plan, const NameFinder& others, bool keepIds) {
    Hidden hidden{plan, {}};
    FightPlan& out = hidden.plan;
    const std::vector<std::string> says = standInsFor(plan);
    NameFinder theirs;
    const auto plainId = [](const std::string& id) { return isStandIn(id); };
    for (size_t i = 0; i < plan.players.size(); ++i) {
        const Player& player = plan.players[i];
        if (says[i] != player.name) {
            out.players[i].name = says[i];
            if (!player.name.empty()) hidden.record.people.push_back({says[i], player.name});
            if (isStandIn(player.name)) continue;            // two have the same one
            theirs.add(player.name, says[i]);
            // Without their realm
            if (const size_t dash = player.name.find('-'); dash != std::string::npos) theirs.add(std::string_view(player.name).substr(0, dash), says[i]);
        }
    }
    // Their names go first, then what else they are called: "Healer Anna", and whom the file calls anna
    for (size_t i = 0; i < plan.players.size(); ++i) {
        const Player& player = plan.players[i];
        if (!isStandIn(player.name)) {
            const std::wstring name = wide(player.name);
            size_t begins = 0;
            for (size_t k = 0; k <= name.size(); ++k) {
                if (k < name.size() && name[k] != L' ') continue;
                const std::string word = narrow(std::wstring_view(name).substr(begins, k - begins));
                begins = k + 1;
                if (word.size() < 3 || isStandIn(word)) continue;
                theirs.add(word, says[i]);
                break;
            }
        }
        if (!plainId(player.id) && player.id.size() >= 3) theirs.add(player.id, says[i]);
    }

    // Names from other plans, but not where they are a word of this fight
    NameFinder common, look = theirs;
    const auto words = [&](const std::string& text) {
        for (const std::wstring& word : wordsIn(wide(text))) common.add(narrow(word), "");
    };
    words(plan.encounterName);
    for (const Enemy& enemy : plan.enemies) words(enemy.name);
    for (const Cast& cast : plan.casts) words(cast.name);
    look.addAll(others, common);

    Ids ids, casts;
    if (!keepIds) {
        const auto fresh = [&](const std::string& prefix, const Ids& given) {
            int number = 1;
            std::string id;
            do id = prefix + std::to_string(number++);
            while (isTaken(plan, id) || std::ranges::any_of(given, [&](const auto& one) { return one.second == id; }));
            return id;
        };
        for (const Player& player : plan.players) {
            if (!plainId(player.id)) ids[player.id] = fresh("p", ids);
        }
        for (const Enemy& enemy : plan.enemies) {
            if (look.has(enemy.id)) ids[enemy.id] = fresh(enemy.boss ? "boss" : "add", ids);
        }
        for (const Job& job : plan.jobs) {
            if (look.has(job.id)) ids[job.id] = fresh("job", ids);
        }
        for (const Cast& cast : plan.casts) {
            if (look.has(cast.id)) casts[cast.id] = fresh("cast", casts);
        }
        renameCasts(out, casts);
    }

    for (const std::string& name : groupsOf(plan)) {
        const std::string clean = look.clean(name);
        if (clean == name) continue;
        std::string called = clean;
        if (keepIds) {
            hidden.record.texts.push_back({"group:" + name, clean, name});
            continue;
        }
        const auto taken = [&] { return isTaken(plan, called) || std::ranges::any_of(ids, [&](const auto& one) { return one.second == called; }); };
        for (int again = 2; taken(); ++again) called = clean + " " + std::to_string(again);
        ids[name] = called;
        hidden.record.texts.push_back({"group:" + called, called, name});
    }
    rename(out, ids);

    size_t cast = 0;
    eachText(out, [&](const std::string& of, std::string& text) {
        const bool games = of.starts_with("cast:") ? cast++ < plan.casts.size() : false;
        std::string clean = look.clean(text);
        if (clean == text) return;
        // The stand-ins can be longer than the names. The record has all of it.
        if (of.starts_with("note:") || of.starts_with("move:")) clean = cutNote(std::move(clean));
        if (games ? isGamesName(plan.casts[cast - 1]) : (of == "encounter" || of.starts_with("enemy:")) && isBoss(text)) return;
        hidden.record.texts.push_back({of, clean, text});
        text = clean;
    });
    return hidden;
}

void renameIds(FightPlan& plan, const std::map<std::string, std::string>& now) { rename(plan, now); }

void showNames(FightPlan& plan, const NameRecord& record) {
    for (Player& player : plan.players) {
        const auto who = std::ranges::find(record.people, player.name, &NameRecord::Person::says);
        if (who != record.people.end()) player.name = who->name;
    }
    Ids groups;
    std::unordered_map<std::string_view, const NameRecord::Text*> texts;
    for (const NameRecord::Text& text : record.texts) {
        if (!text.of.starts_with("group:")) texts.emplace(text.of, &text);
        else if (std::ranges::contains(groupsOf(plan), text.says) && !isTaken(plan, text.text)) groups[text.says] = text.text;
    }
    rename(plan, groups);
    eachText(plan, [&](const std::string& of, std::string& text) {
        const auto it = texts.find(of);
        if (it != texts.end() && it->second->says == text) text = it->second->text;
    });
}

// ---- NameBook -------------------------------------------------------------------------------------------------------

NameBook::NameBook(std::filesystem::path folder) : folder_(std::move(folder)) {
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
        const std::string key = awow::files::utf8FromPath(it->path().stem());
        if (it->path().extension() != ".json" || !isKey(key)) continue;
        if (const auto text = readPlanFile(it->path())) meet(records_[key] = recordOf(*text));
    }
}

std::string NameBook::newKey() {
    std::random_device random;
    std::string key;
    for (int i = 0; i < 16; ++i) key += "abcdefghijkmnpqrstuvwxyz23456789"[random() % 32];
    return key;
}

std::filesystem::path NameBook::fileOf(const std::string& key) const { return folder_ / (key + ".json"); }

void NameBook::meet(const NameRecord& record) {
    const std::string somebody = L("planner.a_player");
    const auto add = [&](const std::string& name) {
        if (isStandIn(name)) return;
        everybody_.add(name, somebody);
        if (const size_t dash = name.find('-'); dash != std::string::npos) everybody_.add(std::string_view(name).substr(0, dash), somebody);
    };
    for (const NameRecord::Person& person : record.people) add(person.name);
    for (const std::string& name : record.before) add(name);
}

bool NameBook::keep(const std::string& key, NameRecord record) {
    const auto old = records_.find(key);
    if (old != records_.end()) {
        // Whoever was in it once
        record.before = old->second.before;
        for (const NameRecord::Person& person : old->second.people) {
            const bool there = std::ranges::contains(record.people, person.name, &NameRecord::Person::name) || std::ranges::contains(record.before, person.name);
            if (!there) record.before.push_back(person.name);
        }
        if (old->second == record) return true;
    }
    std::error_code error;
    std::filesystem::create_directories(folder_, error);
    if (!writeWhole(fileOf(key), written(record))) return false;
    meet(record);
    records_[key] = std::move(record);
    return true;
}

void NameBook::dress(FightPlan& plan) const {
    if (!isKey(plan.names)) plan.names = newKey();
    else if (const auto record = records_.find(plan.names); record != records_.end()) showNames(plan, record->second);
}

std::expected<std::string, std::string> NameBook::textOf(FightPlan plan) {
    if (!isKey(plan.names)) plan.names = newKey();
    Hidden hidden = hideNames(plan, everybody_);
    // Nothing to keep, unless an earlier version of it had something
    if (hidden.record.empty() && !records_.contains(plan.names)) hidden.plan.names.clear();
    else if (!keep(plan.names, std::move(hidden.record))) return std::unexpected(L("plan.cant_save"));
    std::string text = writePlan(hidden.plan);
    // "Saved" has to mean that it opens again
    if (const auto again = readPlan(text); !again) return std::unexpected(again.error());
    return text;
}

void NameBook::part(FightPlan& plan, const std::filesystem::path& file) const {
    if (!isKey(plan.names)) return;
    std::error_code error;
    for (std::filesystem::directory_iterator it(file.parent_path(), error), end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (!awow::files::isPlanPath(awow::files::utf8FromPath(it->path())) || std::filesystem::equivalent(it->path(), file, ignored)) continue;
        // The key is long and random: it is in no other plan's text
        if (const auto text = readPlanFile(it->path()); text && text->contains('"' + plan.names + '"')) {
            plan.names = newKey();
            return;
        }
    }
}

std::expected<std::string, std::string> NameBook::copyOf(const std::string& text) {
    auto plan = readPlan(text);
    // Somebody's half-done work is kept as it is, but for names that are known here
    if (!plan) return clean(text);
    dress(*plan);
    plan->names = newKey();
    return textOf(std::move(*plan));
}

std::string NameBook::shared(const FightPlan& plan, bool real) const {
    FightPlan copy = real ? plan : hideNames(plan, everybody_).plan;
    copy.names.clear();
    return writePlan(copy);
}

NameBook::Masked NameBook::masked(const FightPlan& plan) const {
    Hidden hidden = hideNames(plan, everybody_, true);
    Masked masked{std::move(hidden.plan), {}};
    for (NameRecord::Text& text : hidden.record.texts) {
        if (text.of.starts_with("group:")) masked.groups.emplace(std::move(text.text), std::move(text.says));
    }
    return masked;
}

}  // namespace fight_plan

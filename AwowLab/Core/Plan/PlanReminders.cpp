#include "Core/Plan/PlanReminders.h"

#include "Core/Plan/PlanDuties.h"
#include "Core/Plan/PlanNames.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace fight_plan {

namespace {

constexpr int kLeastShown = 5, kMostShown = 15;      // seconds a line is there before its time

// What ends a field or a line can't be in one
std::string plainField(std::string text) {
    for (char& c : text) {
        if (c == ';' || c == '\n' || c == '\r') c = ',';
    }
    return text;
}

std::string figure(double seconds) {
    const int tenths = static_cast<int>(std::lround(seconds * 10));
    return std::to_string(tenths / 10) + (tenths % 10 ? "." + std::to_string(tenths % 10) : "");
}

}  // namespace

Reminders remindersFor(const FightPlan& plan, const PlanSheet& sheet) {
    // Who is told the same at the same time is in one line. In the order they are said.
    using Line = std::tuple<int, std::string, uint32_t>;     // tenths of a second, the text, the boss's spell
    struct Told {
        std::set<size_t> who;
        int shown = kLeastShown;
    };
    std::map<Line, Told> lines;
    const auto spellOf = [&](const Step& step) { return step.casts.empty() ? 0u : sheet.casts()[step.casts.front()].cast->spell; };
    const auto say = [&](double at, const std::string& text, uint32_t spell, size_t player, double ahead) {
        Told& told = lines[{static_cast<int>(std::lround(at * 10)), text, spell}];
        told.who.insert(player);
        told.shown = (std::max)(told.shown, (std::min)(static_cast<int>(std::ceil(ahead)) + 3, kMostShown));
    };
    for (size_t p = 0; p < plan.players.size(); ++p) {
        for (Duty duty : dutiesOf(plan, sheet, p)) {
            const Step& step = sheet.steps()[duty.step];
            if (const std::string& note = noteOf(plan, sheet, step); !note.empty()) say(step.at, note, spellOf(step), p, 0);
            duty.maybe.clear();
            // "Hold the boss here" and "Move with Ranged" say nothing without a place
            const bool named = std::ranges::any_of(duty.jobs, [&](size_t j) { const Does does = sheet.jobs()[j].job->does; return does != Does::Boss && does != Does::Everyone; });
            if (duty.at < 0.5 || (!named && !duty.beside)) continue;
            const auto beside = std::exchange(duty.beside, std::nullopt);        // as an icon, which is shorter
            std::string text;
            for (const std::string& words : wordsFor(plan, sheet, duty, p)) text += (text.empty() ? "" : ", ") + words;
            if (text.empty()) continue;
            if (beside) text += " {rt" + std::to_string(static_cast<int>(*beside) + 1) + "}";
            say(duty.at, text, spellOf(step), p, duty.at - duty.leaves);
        }
    }

    Reminders out;
    const char* difficulty = plan.difficulty == 16 ? "Mythic" : plan.difficulty == 15 ? "Heroic" : "Normal";
    out.text = "EncounterID:" + std::to_string(plan.encounter) + ";Difficulty:" + difficulty + ";Name:" + plainField(plan.name.empty() ? plan.encounterName : plan.name) + "\n";
    std::set<size_t> nameless;
    for (const auto& [line, told] : lines) {
        std::string who;
        if (told.who.size() == plan.players.size()) {
            who = "everyone";
        } else {
            for (const size_t p : told.who) {
                const std::string& name = plan.players[p].name;
                if (isStandIn(name) || name.find(' ') != std::string::npos) nameless.insert(p);
                else who += (who.empty() ? "" : " ") + plainField(name.substr(0, name.find('-')));
            }
        }
        if (who.empty()) continue;
        const auto& [tenths, text, spell] = line;
        out.text += "time:" + figure(tenths / 10.0) + ";ph:1;tag:" + who + ";text:" + plainField(text) + ";dur:" + std::to_string(told.shown) + ";";
        if (spell != 0) out.text += "bossSpell:" + std::to_string(spell) + ";";
        out.text += "\n";
        ++out.lines;
    }
    out.nameless = static_cast<int>(nameless.size());
    return out;
}

}  // namespace fight_plan

#pragma once

#include "Encounter/SpellFacts.h"

#include <cstdint>
#include <string>
#include <vector>

// The Encounter Preview's Advanced details: an enemy spell's facts in the
// user's language.
namespace spell_facts {

enum class LineKind : uint8_t {
    Answer,       // interrupt it, dispel it, dodge it
    Does,         // what happens to whoever it hits
    Limit,        // what doesn't help against it
    Number,       // school, times, sizes
    Difficulty,   // what is different on one
    Then,         // a spell it sets off
};

struct Line {
    LineKind kind = LineKind::Answer;
    std::string label;
    std::string text;
};

// "Up to 3 players · Everyone within 8 yd", or empty where the data doesn't say
std::string aimText(const Aims& aims);

// Everything the data says about a spell and the ones it sets off
std::vector<Line> lines(const Store& facts, uint32_t spellId);

// Under what is already drawn, the labels in a column of their own
void drawLines(const std::vector<Line>& lines);

// The user's setting
bool advancedShown();
void setAdvancedShown(bool shown);

}  // namespace spell_facts

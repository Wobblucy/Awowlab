#pragma once

#include "AutoAnnotationTypes.h"
#include "AwlUI/Text.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

// A rule read as one sentence: "When Ssyrath casts Coiling Quake, draw a
// circle of 8 yd on the target for 6 s." Each kind of event has its own
// template in the language files, so translators order the words; the
// values are filled in here.
namespace map_notes {

// The string key of the sentence a rule reads with. A suggestion's leaves
// out the "When ..." part (its ability is on the line above it).
const char* ruleTemplateKey(TriggerTiming timing, bool suggestion);

// The rule's template with {size} replaced by its shape's own ("of {r}").
// A rule that ends on a later event reads with its own template, which
// says so ("...until someone touches it, at most 2 min").
std::string ruleTemplate(const AutoAnnotationTrigger& rule, bool suggestion);

// The words for a rule's later event ("someone touches it"), with
// untilName for the spell
std::string untilText(const AutoAnnotationTrigger& rule, std::string_view untilName);

// Values worded for the slots, units included
std::string numberText(float value);
std::string yardsText(float yards);
std::string secondsText(int32_t ms);
std::string degreesText(float degrees);

// The phrase for a shape ("a circle") and for where it is drawn ("on the target")
const char* shapePhraseKey(AnnotationShape shape);
const char* placeKey(TriggerAnchor anchor);
// The template of a shape's size ("of {r}"), shared by reading and editing
const char* sizeTemplateKey(AnnotationShape shape);

// Every slot a rule's sentence can have, worded
struct SlotValues {
    std::string who;
    std::string spell;
    std::string shape;
    std::string place;
    std::string time;
    std::string actor;
    std::string interval;
    std::string r;
    std::string hollow;
    std::string len;
    std::string angle;
    std::string w;
    std::string points;
    std::string until;
};
SlotValues slotValues(const AutoAnnotationTrigger& rule, std::string_view spellName,
                      std::string_view untilName = {});
// One slot's value by its name; a null view for a name it doesn't know
std::string_view slotValue(const SlotValues& values, std::string_view name);

// A rule's sentence, built once and read many times. It points into
// itself, so it is never copied.
class RuleSentence {
public:
    RuleSentence() = default;
    RuleSentence(const RuleSentence&) = delete;
    RuleSentence& operator=(const RuleSentence&) = delete;

    // Builds it again only when the rule's words would change
    // untilName is the name of the spell that ends the rule's notes, if any
    void update(const AutoAnnotationTrigger& rule, std::string_view spellName, bool suggestion,
                std::string_view untilName = {});

    const awlui::SentenceRun* runs() const { return runs_.data(); }
    int count() const { return count_; }
    awlui::SentenceLayout& layout() { return layout_; }
    // The whole sentence as plain text, for a tooltip or a strip
    const std::string& plain() const { return plain_; }

private:
    uint64_t key_ = 0;
    std::string template_;
    SlotValues values_;
    std::array<awlui::SentenceRun, 48> runs_{};
    int count_ = 0;
    std::array<char, 768> buf_{};
    std::string plain_;
    awlui::SentenceLayout layout_;
};

}  // namespace map_notes

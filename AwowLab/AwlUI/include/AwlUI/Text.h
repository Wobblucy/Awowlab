#pragma once

#include <imgui.h>
#include "AwlUI/Theme.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Text styles. Every piece of text a panel draws is one of these roles, so
// headings, labels and hints look the same everywhere. Pass strings already
// translated; awlui never looks anything up itself.
namespace awlui {

enum class TextRole {
    Display,     // screen titles (landing page, wizards)
    Heading,     // a panel's or dialog's main heading
    Subheading,  // a section inside a panel
    Body,        // ordinary text
    Secondary,   // supporting text under a heading, a step lighter than body
    Label,       // a field or value label, slightly heavier than body
    Muted,       // hints and secondary information
    Disabled,    // unavailable options
    Number,      // monospaced, for numbers and versions that line up
    Caption,     // small labels over columns, days and sections
    NumberSmall, // small monospaced figures: counts beside labels, versions
};

enum class Status {
    Success,
    Warning,
    Error,
    Info,
};

ImVec4 statusColour(Status status);
ImVec4 statusTint(Status status);

void Text(TextRole role, const char* fmt, ...) IM_FMTARGS(2);
void TextWrapped(TextRole role, const char* fmt, ...) IM_FMTARGS(2);

// Coloured by status, body size
void TextStatus(Status status, const char* fmt, ...) IM_FMTARGS(2);

// Plain strings, no formatting
void Heading(const char* text);
void Subheading(const char* text);
void Label(const char* text);
void Muted(const char* text);
// A role's font in another colour; `wrapped` wraps it at the area's edge
void TextIn(TextRole role, ImVec4 colour, const char* text, bool wrapped = false);
// The muted explanation under a section heading, wrapped
void Hint(const char* text);
// One entry of a list, after a bullet
void Bullet(const char* text);

// Wrapped text with a set distance between lines (`lineHeight`, already
// scaled), for paragraphs that need more air than ImGui's line spacing.
// Returns the height it took.
float Paragraph(TextRole role, const char* text, float wrapWidth, float lineHeight);
// The same in another colour than the role's
float Paragraph(TextRole role, const char* text, float wrapWidth, float lineHeight, ImVec4 colour);

// One line cut to `maxWidth` with an ellipsis; when cut, hovering it shows
// the whole text
void TextEllipsis(TextRole role, const char* text, float maxWidth);

// One line at a screen position without moving the cursor, for text laid
// out by hand. With a `maxWidth`, cut with an ellipsis to fit.
void TextAt(ImVec2 pos, TextRole role, const char* text, float maxWidth = 0.0f);
// The same in another colour than the role's
void TextAt(ImVec2 pos, TextRole role, const char* text, float maxWidth, ImVec4 colour);

// The same on a draw list of the caller's
void TextOn(ImDrawList* draw, ImVec2 pos, TextRole role, const char* text, float maxWidth, ImVec4 colour);
// Lines as they fit into `width`. Returns their height; without a draw list it only measures.
float LinesOn(ImDrawList* draw, ImVec2 pos, TextRole role, const char* text, float width, ImVec4 colour);

// Measuring in a role's font, before drawing
float LineHeight(TextRole role);
float TextWidth(TextRole role, const char* text);
// Height Paragraph would take for this text
float WrappedHeight(TextRole role, const char* text, float wrapWidth, float lineHeight);

// Where `text` has to be cut, with an ellipsis added, to fit `maxWidth` in
// the current font: the end of the part to keep, or null if it fits whole.
// Shared with widgets that draw their own text.
const char* EllipsisCut(const char* text, float maxWidth, float* keptWidth);

// --- Sentences to read -----------------------------------------------------------

// A part of a sentence: the filled-in values ("Coiling Quake", "8 yd") and
// the words between them
struct SentenceRun {
    std::string_view text;
    bool value = false;
};

// Where a sentence's words went, kept between frames so a list of sentences
// isn't measured again every frame. Redone only when the text, the width,
// the role or the text scale change.
struct SentenceLayout {
    struct Word {
        uint32_t start = 0;
        uint32_t length = 0;
        float x = 0.0f;
        int line = 0;
        bool value = false;
    };
    std::string text;            // the runs, joined
    std::vector<Word> words;
    uint64_t key = 0;
    float width = -1.0f;
    float scale = 0.0f;
    TextRole role = TextRole::Body;
    int lines = 0;
    float lineHeight = 0.0f;
};

// A read-only sentence at the cursor, wrapped word by word at `width`:
// values in TextPrimary and the rest in TextSecondary (TextSecondary and
// TextMuted when `dim`). Punctuation that follows a value stays with it.
// Advances the cursor; returns the height.
float SentenceRuns(const SentenceRun* runs, int count, float width, TextRole role, bool dim, SentenceLayout& cache);
// The same at a screen position, without moving the cursor
float SentenceRunsAt(ImVec2 pos, const SentenceRun* runs, int count, float width, TextRole role, bool dim,
                     SentenceLayout& cache);
// The height it would take, laid out into `cache`
float SentenceRunsHeight(const SentenceRun* runs, int count, float width, TextRole role, SentenceLayout& cache);

}  // namespace awlui

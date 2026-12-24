#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>

// Sentences built from translated templates: read-only ones laid out once
// and kept, and ones with controls in their slots.
namespace awlui {

namespace format {

int TemplateRuns(std::string_view tmpl, std::string_view (*value)(std::string_view name, void* user), void* user,
                 SentenceRun* out, int maxRuns, char* buf, size_t bufSize) {
    int count = 0;
    size_t used = 0;
    ForEachTemplatePart(tmpl, [&](std::string_view part, bool slot) {
        if (count >= maxRuns || (part.empty() && !slot)) return;
        if (!slot) {
            out[count++] = SentenceRun{part, false};
            return;
        }
        const std::string_view filled = value ? value(part, user) : std::string_view();
        if (filled.data() == nullptr) {
            // Kept as written: the braces are right before and after the name
            out[count++] = SentenceRun{std::string_view(part.data() - 1, part.size() + 2), false};
            return;
        }
        // Copied, cut at a whole character when the buffer runs out
        size_t n = std::min(filled.size(), bufSize > used ? bufSize - used : 0);
        while (n > 0 && n < filled.size() && (static_cast<unsigned char>(filled[n]) & 0xC0) == 0x80) --n;
        if (n > 0) std::memcpy(buf + used, filled.data(), n);
        out[count++] = SentenceRun{std::string_view(buf + used, n), true};
        used += n;
    });
    return count;
}

}  // namespace format

namespace {

uint64_t hashRuns(const SentenceRun* runs, int count) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < count; ++i) {
        for (const char c : runs[i].text) {
            h ^= static_cast<unsigned char>(c);
            h *= 1099511628211ull;
        }
        h ^= runs[i].value ? 0x9Eu : 0x5Bu;
        h *= 1099511628211ull;
    }
    return h;
}

// Lays the runs out into `cache` unless it already holds them at this width
void layOutRuns(const SentenceRun* runs, int count, float width, TextRole role, SentenceLayout& cache) {
    const float s = Scale();
    const uint64_t key = hashRuns(runs, count);
    if (cache.key == key && cache.width == width && cache.scale == s && cache.role == role && cache.lines > 0) return;
    cache.key = key;
    cache.width = width;
    cache.scale = s;
    cache.role = role;
    cache.text.clear();
    cache.words.clear();
    for (int i = 0; i < count; ++i) cache.text.append(runs[i].text);

    const float space = TextWidth(role, " ");
    cache.lineHeight = std::max(LineHeight(role) + 4.0f * s, LineHeight(role) * 1.3f);
    float x = 0.0f;
    int line = 0;
    bool started = false;
    // A word that touches the one before it (no space between, across runs:
    // "Quake" and ",") stays on its line
    bool glued = false;
    uint32_t offset = 0;
    std::string word;
    for (int r = 0; r < count; ++r) {
        const std::string_view text = runs[r].text;
        size_t i = 0;
        while (i < text.size()) {
            if (text[i] == ' ') {
                glued = false;
                ++i;
                continue;
            }
            size_t end = i;
            while (end < text.size() && text[end] != ' ') ++end;
            word.assign(text.substr(i, end - i));
            const float w = TextWidth(role, word.c_str());
            const bool touches = started && glued;
            float lead = started && !touches ? space : 0.0f;
            if (started && !touches && x + lead + w > width) {
                ++line;
                x = 0.0f;
                lead = 0.0f;
            }
            SentenceLayout::Word placed;
            placed.start = offset + static_cast<uint32_t>(i);
            placed.length = static_cast<uint32_t>(end - i);
            placed.x = x + lead;
            placed.line = line;
            placed.value = runs[r].value;
            cache.words.push_back(placed);
            x = placed.x + w;
            started = true;
            // The next part touches this word when nothing comes between
            glued = end == text.size();
            i = end;
        }
        offset += static_cast<uint32_t>(text.size());
    }
    cache.lines = started ? line + 1 : 1;
}

}  // namespace

float SentenceRunsHeight(const SentenceRun* runs, int count, float width, TextRole role, SentenceLayout& cache) {
    layOutRuns(runs, count, width, role, cache);
    return static_cast<float>(cache.lines) * cache.lineHeight;
}

float SentenceRunsAt(ImVec2 pos, const SentenceRun* runs, int count, float width, TextRole role, bool dim,
                     SentenceLayout& cache) {
    layOutRuns(runs, count, width, role, cache);
    const ImVec4 valueColour = dim ? theme::TextSecondary : theme::TextPrimary;
    const ImVec4 wordColour = dim ? theme::TextMuted : theme::TextSecondary;
    const float textY = (cache.lineHeight - LineHeight(role)) * 0.5f;
    char word[256];
    for (const SentenceLayout::Word& placed : cache.words) {
        const size_t n = std::min<size_t>(placed.length, sizeof(word) - 1);
        std::memcpy(word, cache.text.data() + placed.start, n);
        word[n] = '\0';
        TextAt(ImVec2(pos.x + placed.x, pos.y + static_cast<float>(placed.line) * cache.lineHeight + textY), role, word,
               0.0f, placed.value ? valueColour : wordColour);
    }
    return static_cast<float>(cache.lines) * cache.lineHeight;
}

float SentenceRuns(const SentenceRun* runs, int count, float width, TextRole role, bool dim, SentenceLayout& cache) {
    const ImVec2 pos = Cursor();
    const float height = SentenceRunsAt(pos, runs, count, width, role, dim, cache);
    Reserve(ImVec2(width, height));
    return height;
}

void SentenceTemplate(const char* id, const char* tmpl, float width, SentenceSlotFn slot, void* user) {
    BeginSentence(id, width);
    std::string piece;
    format::ForEachTemplatePart(tmpl ? std::string_view(tmpl) : std::string_view(), [&](std::string_view part,
                                                                                        bool isSlot) {
        if (isSlot) {
            PushId(static_cast<int>(part.data() - tmpl));
            const bool drawn = slot && slot(part, user);
            PopId();
            if (drawn) return;
            piece = "{" + std::string(part) + "}";
        } else {
            piece.assign(part);
        }
        SentenceText(piece.c_str());
    });
    EndSentence();
}

}  // namespace awlui

#include "Core/Progress/RaidNote.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>

namespace progress {

namespace {

enum class Job : uint8_t { Tank, Healer, Damage };
struct Spec {
    uint16_t id;
    uint8_t wowClass;                // the game's number
    Job job;
    bool melee;
};
// Melee and ranged as the add-on tells them apart, evokers with the melee
constexpr std::array kSpecs = {
    Spec{71, 1, Job::Damage, true},    Spec{72, 1, Job::Damage, true},    Spec{73, 1, Job::Tank, true},
    Spec{65, 2, Job::Healer, true},    Spec{66, 2, Job::Tank, true},      Spec{70, 2, Job::Damage, true},
    Spec{253, 3, Job::Damage, false},  Spec{254, 3, Job::Damage, false},  Spec{255, 3, Job::Damage, true},
    Spec{259, 4, Job::Damage, true},   Spec{260, 4, Job::Damage, true},   Spec{261, 4, Job::Damage, true},
    Spec{256, 5, Job::Healer, false},  Spec{257, 5, Job::Healer, false},  Spec{258, 5, Job::Damage, false},
    Spec{250, 6, Job::Tank, true},     Spec{251, 6, Job::Damage, true},   Spec{252, 6, Job::Damage, true},
    Spec{262, 7, Job::Damage, false},  Spec{263, 7, Job::Damage, true},   Spec{264, 7, Job::Healer, false},
    Spec{62, 8, Job::Damage, false},   Spec{63, 8, Job::Damage, false},   Spec{64, 8, Job::Damage, false},
    Spec{265, 9, Job::Damage, false},  Spec{266, 9, Job::Damage, false},  Spec{267, 9, Job::Damage, false},
    Spec{268, 10, Job::Tank, true},    Spec{269, 10, Job::Damage, true},  Spec{270, 10, Job::Healer, true},
    Spec{102, 11, Job::Damage, false}, Spec{103, 11, Job::Damage, true},  Spec{104, 11, Job::Tank, true},
    Spec{105, 11, Job::Healer, false}, Spec{577, 12, Job::Damage, true},  Spec{581, 12, Job::Tank, true},
    Spec{1480, 12, Job::Damage, false}, Spec{1467, 13, Job::Damage, true}, Spec{1468, 13, Job::Healer, false},
    Spec{1473, 13, Job::Damage, true},
};

std::string_view trim(std::string_view s) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}

bool sameWord(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
        return low(x) == low(y);
    });
}

// What follows "key:" up to the next semicolon
std::optional<std::string_view> field(std::string_view line, std::string_view key) {
    while (!line.empty()) {
        const size_t end = (std::min)(line.find(';'), line.size());
        const std::string_view part = trim(line.substr(0, end));
        const size_t colon = part.find(':');
        if (colon != std::string_view::npos && sameWord(trim(part.substr(0, colon)), key)) return trim(part.substr(colon + 1));
        line.remove_prefix((std::min)(line.size(), end + 1));
    }
    return std::nullopt;
}

constexpr std::string_view kPasted = "#pasted ";      // before each note of a history, with its time

template <typename T>
std::optional<T> number(std::optional<std::string_view> text) {
    T value{};
    if (!text || text->empty()) return std::nullopt;
    const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), value);
    if (error != std::errc{}) return std::nullopt;
    return value;
}

uint32_t difficultyOf(std::optional<std::string_view> name) {
    if (!name) return 0;
    if (sameWord(*name, "mythic")) return 16;
    if (sameWord(*name, "heroic")) return 15;
    if (sameWord(*name, "normal")) return 14;
    if (sameWord(*name, "lfr") || sameWord(*name, "raid finder")) return 17;
    const uint32_t id = number<uint32_t>(name).value_or(0);
    return id >= 14 && id <= 17 ? id : 0;
}

const Spec* specOf(uint16_t id) {
    const auto it = std::ranges::find(kSpecs, id, &Spec::id);
    return it == kSpecs.end() ? nullptr : &*it;
}

}  // namespace

std::string lowerName(std::string_view name) {
    std::string out(name);
    for (size_t i = 0; i < out.size(); ++i) {
        const auto c = static_cast<uint8_t>(out[i]);
        if (c >= 'A' && c <= 'Z') out[i] = static_cast<char>(c + 32);
        if (i + 1 >= out.size() || c < 0xC0) continue;
        const auto next = static_cast<uint8_t>(out[i + 1]);
        if (c == 0xC3 && next >= 0x80 && next <= 0x9E && next != 0x97) {
            out[i + 1] = static_cast<char>(next + 0x20);             // À to Þ
        } else if (c == 0xD0 && next >= 0x90 && next <= 0x9F) {
            out[i + 1] = static_cast<char>(next + 0x20);             // А to П
        } else if (c == 0xD0 && next >= 0xA0 && next <= 0xAF) {
            out[i] = static_cast<char>(0xD1);                        // Р to Я
            out[i + 1] = static_cast<char>(next - 0x20);
        } else if (c == 0xD0 && next >= 0x80 && next <= 0x8F) {
            out[i] = static_cast<char>(0xD1);                        // Ё and its like
            out[i + 1] = static_cast<char>(next + 0x10);
        }
        ++i;
    }
    return out;
}

std::vector<RaidNote> readNotes(std::string_view text) {
    std::vector<RaidNote> out;
    while (!text.empty()) {
        const size_t end = (std::min)(text.find('\n'), text.size());
        const std::string_view line = trim(text.substr(0, end));
        text.remove_prefix((std::min)(text.size(), end + 1));
        if (line.empty()) continue;
        if (const auto encounter = number<uint32_t>(field(line, "EncounterID"))) {
            RaidNote& note = out.emplace_back();
            note.encounterId = *encounter;
            note.difficulty = difficultyOf(field(line, "Difficulty"));
            note.name = std::string(field(line, "Name").value_or(""));
            note.text = std::string(line) + "\n";
            continue;
        }
        if (out.empty()) continue;
        RaidNote& note = out.back();
        const auto at = number<float>(field(line, "time"));
        const auto who = field(line, "tag");
        const auto spell = number<uint32_t>(field(line, "spellid"));
        if (!at || !who || who->empty() || (!spell && !field(line, "text"))) continue;
        NoteLine& read = note.lines.emplace_back();
        // A time before the pull belongs to the first phase, whatever it says
        read.phase = *at < 0.0f ? 1.0f : number<float>(field(line, "ph")).value_or(1.0f);
        read.atMs = static_cast<int32_t>(std::lround(*at * 1000.0f));
        read.spellId = spell.value_or(0);
        read.bossSpellId = number<uint32_t>(field(line, "bossSpell")).value_or(0);
        std::string_view words = *who;
        while (!words.empty()) {
            const size_t space = (std::min)(words.find(' '), words.size());
            if (space > 0) read.who.emplace_back(words.substr(0, space));
            words.remove_prefix((std::min)(words.size(), space + 1));
        }
        note.text += std::string(line) + "\n";
    }
    // The same boss twice, a shared note and a personal one, is one plan
    std::vector<RaidNote> once;
    for (RaidNote& note : out) {
        if (note.lines.empty()) continue;
        const auto same = std::ranges::find_if(once, [&](const RaidNote& o) {
            return o.encounterId == note.encounterId && o.difficulty == note.difficulty;
        });
        if (same == once.end()) {
            once.push_back(std::move(note));
            continue;
        }
        std::ranges::move(note.lines, std::back_inserter(same->lines));
        same->text += note.text;
    }
    return once;
}

std::vector<DatedNote> readHistory(std::string_view text) {
    std::vector<DatedNote> out;
    int64_t pasted = kPastedAnytime;
    while (!text.empty()) {
        if (text.starts_with(kPasted)) {
            const size_t end = (std::min)(text.find('\n'), text.size());
            pasted = number<int64_t>(trim(text.substr(kPasted.size(), end - kPasted.size()))).value_or(kPastedAnytime);
            text.remove_prefix(end);
        }
        const size_t next = text.find("\n" + std::string(kPasted));
        const std::string_view part = text.substr(0, next);
        std::vector<RaidNote> notes = readNotes(part);
        if (!notes.empty()) out.push_back({pasted, std::move(notes.front())});
        text.remove_prefix(next == std::string_view::npos ? text.size() : next + 1);
    }
    return out;
}

std::string writeHistory(const std::vector<DatedNote>& notes) {
    std::string out;
    for (const DatedNote& dated : notes) {
        out += std::string(kPasted) + std::to_string(dated.pastedAtMs) + "\n" + dated.note.text;
        if (!out.ends_with('\n')) out += '\n';
    }
    return out;
}

std::string writeNote(const RaidNote& note) {
    std::string out = "EncounterID:" + std::to_string(note.encounterId);
    for (const auto& [id, name] : {std::pair(16u, "Mythic"), std::pair(15u, "Heroic"), std::pair(14u, "Normal"), std::pair(17u, "LFR")}) {
        if (note.difficulty == id) out += std::string(";Difficulty:") + name;
    }
    if (!note.name.empty()) out += ";Name:" + note.name;
    out += "\n";
    // Whole numbers without a point, others as short as they go
    const auto figure = [](double value) {
        char text[32];
        const auto end = std::to_chars(text, text + sizeof(text), value).ptr;
        return std::string(text, end);
    };
    for (const NoteLine& line : note.lines) {
        if (line.spellId == 0) continue;
        out += "time:" + figure(std::round(line.atMs / 100.0) / 10.0) + ";ph:" + figure(std::round(line.phase * 100.0) / 100.0) + ";tag:";
        for (size_t i = 0; i < line.who.size(); ++i) out += (i ? " " : "") + line.who[i];
        out += ";spellid:" + std::to_string(line.spellId) + ";";
        if (line.bossSpellId != 0) out += "bossSpell:" + std::to_string(line.bossSpellId) + ";";
        out += "\n";
    }
    return out;
}

bool isGroupWord(const std::string& written) {
    const std::string word = lowerName(written);
    if (word == "everyone" || word == "tank" || word == "healer" || word == "damager" || word == "melee" || word == "ranged") return true;
    return !word.empty() && std::ranges::all_of(word, [](char c) { return c >= '0' && c <= '9'; });
}

bool isRaidGroup(const std::string& written) {
    const std::string word = lowerName(written);
    return word.size() == 6 && word.starts_with("group") && word[5] >= '1' && word[5] <= '8';
}

bool isFor(const std::string& written, const std::string& name, uint16_t specId) {
    const std::string word = lowerName(written);
    if (word == "everyone") return true;
    const std::string full = lowerName(name);
    if (word == full || word.substr(0, word.find('-')) == full || word == full.substr(0, full.find('-'))) return true;
    const Spec* spec = specOf(specId);
    if (!spec) return false;
    if (word == "tank") return spec->job == Job::Tank;
    if (word == "healer") return spec->job == Job::Healer;
    if (word == "damager") return spec->job == Job::Damage;
    if (word == "melee") return spec->melee;
    if (word == "ranged") return !spec->melee;
    // Class numbers end where spec numbers begin
    return word == std::to_string(spec->id) || word == std::to_string(spec->wowClass);
}

}  // namespace progress

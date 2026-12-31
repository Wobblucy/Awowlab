#pragma once

#include <string>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <iomanip>

#include "imgui.h"
#include "AwlUI/Text.h"

namespace awlui::format {

// Splits a template into runs: the text between slots as words, each
// "{name}" filled from `value` as a value. The filled text is written into
// `buf` (never more than `bufSize`, cut at a whole character) and the runs
// point into it and into `tmpl`, so nothing is allocated. A slot `value`
// returns no text for (a null view) is kept as written, braces and all, so
// a broken translation shows its fault. Returns the run count.
int TemplateRuns(std::string_view tmpl, std::string_view (*value)(std::string_view name, void* user), void* user,
                 SentenceRun* out, int maxRuns, char* buf, size_t bufSize);

// Calls `part(text, isSlot)` for each piece of a template in order: the
// text between slots, and each slot's name without its braces. A "{" with
// no "}" after it is text.
template <typename Part>
void ForEachTemplatePart(std::string_view tmpl, Part&& part) {
    size_t at = 0;
    while (at < tmpl.size()) {
        const size_t open = tmpl.find('{', at);
        const size_t close = open == std::string_view::npos ? std::string_view::npos : tmpl.find('}', open + 1);
        if (open == std::string_view::npos || close == std::string_view::npos) {
            part(tmpl.substr(at), false);
            return;
        }
        if (open > at) part(tmpl.substr(at, open - at), false);
        part(tmpl.substr(open + 1, close - open - 1), true);
        at = close + 1;
    }
}

// The template with every "{from}" replaced by `to`, for a slot that holds
// another template ("{size}" -> "of {r}")
inline std::string ReplaceSlot(std::string_view tmpl, std::string_view from, std::string_view to) {
    std::string out;
    out.reserve(tmpl.size() + to.size());
    const std::string slot = "{" + std::string(from) + "}";
    size_t at = 0;
    while (true) {
        const size_t found = tmpl.find(slot, at);
        if (found == std::string_view::npos) break;
        out.append(tmpl.substr(at, found - at));
        out.append(to);
        at = found + slot.size();
    }
    out.append(tmpl.substr(at));
    return out;
}

// Format large numbers with B/M/K suffixes (e.g., 1.5M, 250K)
inline std::string formatAmount(int64_t amount) {
    if (amount >= 1000000000) {
        return std::to_string(amount / 1000000000) + "." +
               std::to_string((amount % 1000000000) / 100000000) + "B";
    } else if (amount >= 1000000) {
        return std::to_string(amount / 1000000) + "." +
               std::to_string((amount % 1000000) / 100000) + "M";
    } else if (amount >= 1000) {
        return std::to_string(amount / 1000) + "." +
               std::to_string((amount % 1000) / 100) + "K";
    }
    return std::to_string(amount);
}

// A figure that may be fractional, rounded first
inline std::string formatRounded(double amount) {
    return formatAmount(static_cast<int64_t>(std::llround(amount)));
}

// A length in seconds with one decimal: "4.2s"
inline std::string formatSeconds(int32_t ms) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1fs", ms / 1000.0);
    return text;
}

// One decimal, no sign: "19.8"
inline std::string formatOneDecimal(double value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", value);
    return text;
}

// What an empty cell shows
inline constexpr const char* kNone = "\xE2\x80\x93";

// Format rate values (DPS/HPS/DTPS) with M/K suffixes, rounded at the
// decimal shown: 78,960 per second reads 79.0K, not 78.9K
inline std::string formatPerSecond(float value) {
    const double v = value;
    const auto tenths = [](long long t, const char* suffix) {
        return std::to_string(t / 10) + "." + std::to_string(t % 10) + suffix;
    };
    if (v >= 999950.0) return tenths(std::llround(v / 100000.0), "M");
    if (v >= 999.5) return tenths(std::llround(v / 100.0), "K");
    return std::to_string(std::llround(v));
}

// Fight clock "m:ss", with a leading minus before the pull. Callers showing
// a duration that can't be negative clamp first.
inline std::string formatClock(int32_t ms) {
    const bool negative = ms < 0;
    const uint32_t absMs = negative ? 0u - static_cast<uint32_t>(ms) : static_cast<uint32_t>(ms);
    const uint32_t totalSeconds = absMs / 1000;
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%s%u:%02u", negative ? "-" : "",
                  totalSeconds / 60, totalSeconds % 60);
    return buffer;
}

// The same with tenths: "0:29.4", or "-0:12.0" before the pull
inline std::string formatClockTenths(int32_t ms) {
    const uint32_t a = ms < 0 ? 0u - static_cast<uint32_t>(ms) : static_cast<uint32_t>(ms);
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%s%u:%02u.%u", ms < 0 ? "-" : "", a / 60000, (a / 1000) % 60, (a / 100) % 10);
    return buffer;
}

// A length of time as "m:ss". Never negative: anything below zero shows as 0:00.
inline std::string formatDuration(int32_t ms) {
    return formatClock(ms < 0 ? 0 : ms);
}

// Format timestamp in MM:SS.mmm format (supports negative timestamps for pre-encounter events)
inline std::string formatTimestamp(int32_t timestamp_ms) {
    bool negative = timestamp_ms < 0;
    uint32_t absMs = negative ? static_cast<uint32_t>(-timestamp_ms) : static_cast<uint32_t>(timestamp_ms);

    uint32_t totalSeconds = absMs / 1000;
    uint32_t minutes = totalSeconds / 60;
    uint32_t seconds = totalSeconds % 60;
    uint32_t millis = absMs % 1000;

    std::ostringstream oss;
    if (negative) {
        oss << "-";
    }
    oss << std::setfill('0') << std::setw(2) << minutes << ":"
        << std::setfill('0') << std::setw(2) << seconds << "."
        << std::setfill('0') << std::setw(3) << millis;
    return oss.str();
}

// A countdown on an icon: "1:05" from a minute, whole seconds from 10 s,
// tenths under that ("4.2")
inline std::string formatCountdown(int32_t ms) {
    const int32_t left = ms < 0 ? 0 : ms;
    const int whole = static_cast<int>(left / 1000);
    char text[24];
    if (whole >= 60) {
        std::snprintf(text, sizeof(text), "%d:%02d", whole / 60, whole % 60);
    } else if (whole >= 10) {
        std::snprintf(text, sizeof(text), "%d", whole);
    } else {
        const int tenths = static_cast<int>(left / 100);
        std::snprintf(text, sizeof(text), "%d.%d", tenths / 10, tenths % 10);
    }
    return text;
}

// A countdown short enough for a 22 px icon: "2m" from a minute (rounded
// up), whole seconds from 10 s, tenths under that ("9.4")
inline std::string formatCountdownShort(int32_t ms) {
    const int32_t left = ms < 0 ? 0 : ms;
    char text[24];
    if (left >= 60000) {
        std::snprintf(text, sizeof(text), "%dm", static_cast<int>((left + 59999) / 60000));
    } else if (left >= 10000) {
        std::snprintf(text, sizeof(text), "%d", static_cast<int>(left / 1000));
    } else {
        const int tenths = static_cast<int>(left / 100);
        std::snprintf(text, sizeof(text), "%d.%d", tenths / 10, tenths % 10);
    }
    return text;
}

// A time typed as "1:05", "65" or "0:05.5" (an optional minus first), in
// milliseconds. False when the text isn't a time; `ms` is left alone then.
inline bool parseClock(const char* text, int32_t* ms) {
    if (!text) return false;
    const char* p = text;
    while (*p == ' ') ++p;
    bool negative = false;
    if (*p == '-') {
        negative = true;
        ++p;
    }
    // Up to two whole numbers split by a colon, then tenths, hundredths or
    // thousandths after a point
    long long parts[2] = {0, 0};
    int partCount = 0;
    int digits = 0;
    long long current = 0;
    for (; *p >= '0' && *p <= '9'; ++p) {
        current = current * 10 + (*p - '0');
        if (++digits > 6) return false;
    }
    if (digits == 0) return false;
    parts[partCount++] = current;
    if (*p == ':') {
        ++p;
        current = 0;
        digits = 0;
        for (; *p >= '0' && *p <= '9'; ++p) {
            current = current * 10 + (*p - '0');
            ++digits;
        }
        if (digits == 0 || digits > 2 || current >= 60) return false;
        parts[partCount++] = current;
    }
    long long fraction = 0;
    if (*p == '.') {
        ++p;
        int places = 0;
        for (; *p >= '0' && *p <= '9'; ++p) {
            if (places < 3) fraction = fraction * 10 + (*p - '0');
            ++places;
        }
        if (places == 0) return false;
        for (int i = std::min(places, 3); i < 3; ++i) fraction *= 10;
    }
    while (*p == ' ') ++p;
    if (*p != '\0') return false;
    const long long seconds = partCount == 2 ? parts[0] * 60 + parts[1] : parts[0];
    const long long total = seconds * 1000 + fraction;
    if (total > 0x7FFFFFFF) return false;
    *ms = static_cast<int32_t>(negative ? -total : total);
    return true;
}

// A colour as "#rrggbb", for a colour field; the alpha is left out
inline std::string colourHex(ImVec4 colour) {
    const auto byte = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    char text[8];
    std::snprintf(text, sizeof(text), "#%02x%02x%02x", byte(colour.x), byte(colour.y), byte(colour.z));
    return text;
}

// "#rrggbb" or "rrggbb" back to a colour, its alpha kept. False when the
// text isn't one; `colour` is left alone then.
inline bool parseColourHex(const char* text, ImVec4* colour) {
    if (!text) return false;
    const char* p = text;
    while (*p == ' ') ++p;
    if (*p == '#') ++p;
    int values[6];
    for (int i = 0; i < 6; ++i) {
        const char c = p[i];
        if (c >= '0' && c <= '9') values[i] = c - '0';
        else if (c >= 'a' && c <= 'f') values[i] = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') values[i] = c - 'A' + 10;
        else return false;
    }
    p += 6;
    while (*p == ' ') ++p;
    if (*p != '\0') return false;
    colour->x = static_cast<float>(values[0] * 16 + values[1]) / 255.0f;
    colour->y = static_cast<float>(values[2] * 16 + values[3]) / 255.0f;
    colour->z = static_cast<float>(values[4] * 16 + values[5]) / 255.0f;
    return true;
}

// Differences carry their sign: "+1.2M", "-3.4K". A plain hyphen: the
// number fonts have no minus sign.
inline const char* signOf(double value) {
    return value < 0.0 ? "-" : "+";
}

inline std::string formatSignedAmount(double value) {
    return signOf(value) + formatAmount(static_cast<int64_t>(std::llround(std::abs(value))));
}

// "+3.4", or "+3.4s" with a suffix; no sign on what rounds to nothing
inline std::string formatSigned(double value, const char* suffix = "") {
    if (std::abs(value) < 0.05) return std::string("0.0") + suffix;
    char text[32];
    std::snprintf(text, sizeof(text), "%s%.1f%s", signOf(value), std::abs(value), suffix);
    return text;
}

// "+3", for counts
inline std::string formatSignedWhole(double value) {
    if (std::abs(value) < 0.5) return "0";
    char text[32];
    std::snprintf(text, sizeof(text), "%s%.0f", signOf(value), std::abs(value));
    return text;
}

// `delta` as a share of `base`, "+12.5%"; empty when there is no base
inline std::string formatSignedPercent(double delta, double base) {
    if (base == 0.0) return {};
    return formatSigned(delta / base * 100.0, "%");
}

// A typical gap between two things: "~6.7s", or "~2:34" for a minute and more
inline std::string formatAbout(int32_t ms) {
    char text[32];
    if (ms >= 60000) {
        std::snprintf(text, sizeof(text), "~%d:%02d", ms / 60000, (ms / 1000) % 60);
    } else {
        std::snprintf(text, sizeof(text), "~%.1fs", ms / 1000.0);
    }
    return text;
}

// The first `count` characters of UTF-8 text, never splitting one (an
// accented letter stays whole); the whole text when it is that short or
// `count` is 0 or less
inline std::string firstCharacters(const std::string& text, int count) {
    if (count <= 0) return text;
    size_t end = 0;
    int taken = 0;
    while (end < text.size()) {
        if (taken == count) return text.substr(0, end);
        ++end;
        // Continuation bytes belong to the character before them
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
        ++taken;
    }
    return text;
}

// The last part of a path, as written
inline std::string fileName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

inline std::string trimmed(const std::string& text) {
    const size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return {};
    const size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(start, end - start + 1);
}

// ASCII only; for matching, not for showing
inline std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Combat logs name players "Kirrow-Zul'jin-US"; these split that up
inline std::string playerName(const std::string& full) {
    const size_t dash = full.find('-');
    return dash == std::string::npos ? full : full.substr(0, dash);
}

inline std::string playerRealm(const std::string& full) {
    const size_t dash = full.find('-');
    if (dash == std::string::npos) return {};
    const size_t region = full.find('-', dash + 1);
    return full.substr(dash + 1, region == std::string::npos ? std::string::npos : region - dash - 1);
}

} // namespace awlui::format

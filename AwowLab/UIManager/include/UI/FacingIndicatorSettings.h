#pragma once

#include <array>
#include <string>

// Settings for the facing direction indicator cone on selected actors
struct FacingIndicatorSettings {
    bool enabled = false;                         // Show/hide the facing cone (off by default)
    float opacity = 0.7f;                         // 0.0 - 1.0
    float size = 1.0f;                            // Size in yards (0.5 - 5.0)
    std::array<float, 3> color = {1.0f, 1.0f, 0.0f};  // RGB (default: yellow)

    // Serialization
    std::string toJson() const;
    void fromJson(const std::string& json);
};

// How many of the rows Settings shows differ from a fresh install (the
// opacity has no row)
inline int facingDifferences(const FacingIndicatorSettings& f) {
    const FacingIndicatorSettings fresh;
    const auto differs = [](float a, float b) { return a < b - 0.001f || a > b + 0.001f; };
    int count = 0;
    count += f.enabled != fresh.enabled ? 1 : 0;
    count += differs(f.size, fresh.size) ? 1 : 0;
    count += f.color != fresh.color ? 1 : 0;
    return count;
}

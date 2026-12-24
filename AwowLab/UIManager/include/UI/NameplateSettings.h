#pragma once

#include <string>

// Per-category text appearance settings for nameplates
struct NameplateCategorySettings {
    float fontScale = 1.0f;                // 0.5 - 2.0 range
    bool showBackground = false;           // Toggle background behind text
    bool useActorColor = true;             // Default: use actor color
    float textColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // RGBA (used when above is false)
    float backgroundOpacity = 0.6f;        // 0.0 - 1.0 range
    int maxNameLength = 4;                 // 0 = show full name, 1-20 = truncate to N characters
};

struct NameplateSettings {
    // Global toggles
    bool showNameplates = true;
    bool showHealthBars = true;
    bool showAuras = true;
    float auraIconSize = 24.0f;  // Size of buff/debuff icons (16-48 range)
    bool showLastCast = false;   // Toggle for displaying last cast icon
    float lastCastIconSize = 20.0f;  // Size of last cast icon (16-32 range)

    // Per-category text appearance
    NameplateCategorySettings playerSettings;  // For Player actors
    NameplateCategorySettings otherSettings;   // For all non-Player actors

    // Serialization
    std::string toJson() const;
    void fromJson(const std::string& json);
};

// How many of the rows Settings shows differ from a fresh install
inline int nameplateDifferences(const NameplateSettings& n) {
    const NameplateSettings fresh;
    const auto differs = [](float a, float b) { return a < b - 0.001f || a > b + 0.001f; };
    int count = 0;
    count += n.showNameplates != fresh.showNameplates ? 1 : 0;
    count += n.showHealthBars != fresh.showHealthBars ? 1 : 0;
    count += n.showAuras != fresh.showAuras ? 1 : 0;
    count += differs(n.auraIconSize, fresh.auraIconSize) ? 1 : 0;
    count += n.showLastCast != fresh.showLastCast ? 1 : 0;
    count += differs(n.lastCastIconSize, fresh.lastCastIconSize) ? 1 : 0;
    count += differs(n.playerSettings.fontScale, fresh.playerSettings.fontScale) ? 1 : 0;
    count += differs(n.otherSettings.fontScale, fresh.otherSettings.fontScale) ? 1 : 0;
    count += n.playerSettings.maxNameLength != fresh.playerSettings.maxNameLength ? 1 : 0;
    return count;
}

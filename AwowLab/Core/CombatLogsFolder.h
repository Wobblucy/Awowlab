#pragma once

#include "Core/UnifiedSettings.h"
#include <filesystem>
#include <system_error>

namespace awow {

// Where WoW writes its combat logs on a default install
inline std::filesystem::path defaultCombatLogsFolder() {
    return "C:/Program Files (x86)/World of Warcraft/_retail_/Logs";
}

// The folder WoW is writing combat logs to: the one the overlay saved when
// it last ran, else the default install's, else empty when neither exists
inline std::filesystem::path combatLogsFolder() {
    std::error_code error;
    const std::filesystem::path saved = SettingsCache::instance().get().overlayLogsFolder;
    if (!saved.empty() && std::filesystem::is_directory(saved, error)) {
        return saved;
    }
    const std::filesystem::path fallback = defaultCombatLogsFolder();
    if (std::filesystem::is_directory(fallback, error)) {
        return fallback;
    }
    return {};
}

}  // namespace awow

#include "Core/GameSpellNames.h"
#include "Core/ErrorLogger.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"

game_files::SpellNameSetup& gameSpellNames() {
    static game_files::SpellNameSetup setup;
    return setup;
}

game_files::SpellNameSetup::Outcome pollGameSpellNames(bool* current) {
    using Outcome = game_files::SpellNameSetup::Outcome;
    std::string code;
    const Outcome outcome = gameSpellNames().poll(code);
    if (outcome == Outcome::None) return outcome;
    const Locale locale = LocalizationManager::instance().getLocale();
    const bool shown = code == LocalizationManager::getLocaleCode(locale);
    if (current) *current = shown;
    if (outcome == Outcome::Saved) {
        AWOW_LOG_INFO("SPELLDB", "Read the game's spell names in " + code);
        if (shown) SpellNameDatabase::instance().localeFileChanged(locale);
    } else {
        AWOW_LOG_WARNING("SPELLDB", "Could not read the game's spell names in " + code + ": " + gameSpellNames().error());
    }
    return outcome;
}

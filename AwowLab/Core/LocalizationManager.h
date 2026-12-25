#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <array>
#include <mutex>
#include <optional>
#include <span>
#include <iosfwd>
#include <cstdint>

/**
 * Supported WoW locales for UI localization.
 * These match the locales supported by World of Warcraft.
 */
enum class Locale : uint8_t {
    en_US = 0,  // English (US) - Default/fallback
    es_MX,      // Spanish (Mexico)
    pt_BR,      // Portuguese (Brazil)
    de_DE,      // German
    fr_FR,      // French
    ru_RU,      // Russian
    ko_KR,      // Korean
    zh_TW,      // Chinese (Traditional)
    zh_CN,      // Chinese (Simplified)
    COUNT
};

/**
 * Localization manager for UI string translations.
 *
 * Supports runtime locale switching with per-locale CSV files.
 * Falls back to en_US for missing translations.
 *
 * Usage:
 *   auto& loc = LocalizationManager::instance();
 *   loc.loadTranslations("data/lang");
 *   loc.setLocale(Locale::de_DE);
 *
 *   awlui::Label(L("menu.file"));
 *   auto msg = LF("format.total_dps", totalStr, dpsStr);
 */
class LocalizationManager {
public:
    /**
     * Get the singleton instance.
     */
    static LocalizationManager& instance();

    // Delete copy/move
    LocalizationManager(const LocalizationManager&) = delete;
    LocalizationManager& operator=(const LocalizationManager&) = delete;
    LocalizationManager(LocalizationManager&&) = delete;
    LocalizationManager& operator=(LocalizationManager&&) = delete;

    /**
     * Load translations from per-locale CSV files.
     * Looks for {langDir}/{locale}.csv (e.g., data/lang/en_US.csv)
     *
     * @param langDir Directory containing locale CSV files.
     * @return True if at least en_US.csv loaded successfully.
     */
    bool loadTranslations(const std::string& langDir);

    /**
     * One locale's translations held in memory: the locale code
     * ("en_US") and the full CSV file contents.
     */
    struct LocaleData {
        std::string_view code;
        std::string_view csv;
    };

    /**
     * Load translations from in-memory CSV data instead of files.
     * Used by the standalone overlay, which carries its language files
     * inside the executable. Entries with unknown locale codes are
     * skipped. Uses the same CSV parsing as loadTranslations().
     *
     * @param locales One entry per locale; en_US must be present as the
     *                fallback locale.
     * @return True if the en_US entry was found and loaded.
     */
    bool loadTranslationsFromMemory(std::span<const LocaleData> locales);

    /**
     * Reload translations for current locale.
     * Useful for hot-reloading during development.
     */
    bool reloadCurrentLocale();

    /**
     * Set the current locale for UI display.
     * Clears internal cache to pick up new translations.
     *
     * @param locale New locale to use.
     */
    void setLocale(Locale locale);

    /**
     * Get the current locale.
     */
    Locale getLocale() const { return currentLocale_; }

    /**
     * Get translated string for key.
     * Falls back to en_US if not found in current locale.
     * Returns key itself if not found at all (aids debugging).
     *
     * @param key Translation key (e.g., "menu.file")
     * @return Translated string (as const char* for ImGui compatibility)
     */
    const char* get(std::string_view key) const;

    /**
     * The English text for a key, whatever the locale. For what has to be
     * read before the locale's font is there: the offer to download it.
     */
    const char* getEnglish(std::string_view key) const;

    /**
     * Every text the current locale has of its own, in no particular order.
     * For the fonts, which draw only the characters they are asked for.
     */
    std::vector<std::string> localeTexts() const;

    /**
     * Get translated format string and apply printf-style formatting.
     *
     * @param key Translation key for format string.
     * @param ... Format arguments.
     * @return Formatted string.
     */
    template<typename... Args>
    std::string format(std::string_view key, Args&&... args) const;

    /**
     * Get locale code string (e.g., "en_US", "de_DE").
     */
    static const char* getLocaleCode(Locale locale);

    /**
     * Get locale display name in its native language.
     * (e.g., "Deutsch" for de_DE, "Français" for fr_FR)
     */
    static const char* getLocaleDisplayName(Locale locale);

    /**
     * Get locale display name in English.
     * (e.g., "German" for de_DE)
     */
    static const char* getLocaleEnglishName(Locale locale);

    /**
     * Parse locale from code string.
     * @return Locale enum or nullopt if invalid.
     */
    static std::optional<Locale> parseLocale(std::string_view code);

    /**
     * The argument list a printf format string consumes, as one token per
     * argument in order: the length modifier plus the kind of argument
     * ('i' integer, 'f' floating, 's' string, 'p' pointer, 'n' count), e.g.
     * "%s took %.1f%%" -> "s f", "%zu" -> "zi". A '*' width or precision is
     * its own 'i'. A conversion printf does not know becomes "!" plus the
     * character, so it only matches the very same text.
     *
     * Translations are used as printf formats, so one whose signature
     * differs from the en_US text for its key would read the wrong
     * arguments. The loader drops those and shows the English text instead.
     */
    static std::string formatSignature(std::string_view format);

    /**
     * Whether a translation can stand in for the English text: the same printf
     * conversions in the same order, or, for a date pattern (a key ending in
     * .date_format, .date_short or .time_format), date parts strftime knows.
     */
    static bool isSafeTranslation(std::string_view key, std::string_view english, std::string_view value);

    /**
     * Check if a translation key exists.
     */
    bool hasKey(std::string_view key) const;

    /**
     * Get number of loaded translation keys.
     */
    size_t keyCount() const { return translations_.size(); }

    /**
     * Check if translations have been loaded.
     */
    bool isLoaded() const { return loaded_; }

private:
    LocalizationManager() = default;

    // Load a single locale CSV file
    bool loadLocaleFile(const std::string& filepath, Locale locale);

    // Load a single locale's CSV data from memory
    bool loadLocaleFromMemory(std::string_view csvText, Locale locale);

    // Shared CSV parsing behind both the file and memory loaders
    bool loadLocaleFromStream(std::istream& in, Locale locale);

    // Parse a single CSV line, handling quoted strings
    std::pair<std::string, std::string> parseCSVLine(const std::string& line) const;

    // Current active locale
    Locale currentLocale_ = Locale::en_US;

    // Translation storage: key -> array[locale] of translations
    // Using std::string for stable storage (string_view would dangle)
    std::unordered_map<std::string, std::array<std::string, static_cast<size_t>(Locale::COUNT)>> translations_;

    // Backing store for keys that have no translation. Callers get a
    // const char* back and often hold several at once - a combo box builds
    // an array of them before drawing - so every key needs its own stable
    // allocation. A single shared buffer would leave all of those pointers
    // aimed at whichever key was looked up last.
    //
    // node_hash-style stability matters here: unordered_map never moves its
    // elements on rehash, so a c_str() handed out earlier stays valid.
    mutable std::unordered_map<std::string, std::string> untranslated_;
    mutable std::mutex untranslatedMutex_;

    // Store key in untranslated_ and return a pointer that stays valid
    // for the lifetime of the manager.
    const char* stableUntranslated(std::string_view key) const;

    // Directory where locale files are stored
    std::string langDir_;

    // Whether translations have been loaded
    bool loaded_ = false;
};

// Convenience macros for UI code

/**
 * Get translated string.
 * Usage: awlui::Label(L("menu.file"));
 */
#define L(key) LocalizationManager::instance().get(key)

/**
 * Get formatted translated string.
 * Usage: auto msg = LF("format.total_dps", totalStr, dpsStr);
 */
#define LF(key, ...) LocalizationManager::instance().format(key, __VA_ARGS__)

// Template implementation

template<typename... Args>
std::string LocalizationManager::format(std::string_view key, Args&&... args) const {
    const char* formatStr = get(key);

    // Calculate required buffer size
    int size = std::snprintf(nullptr, 0, formatStr, std::forward<Args>(args)...);
    if (size <= 0) {
        return std::string(formatStr);
    }

    // Format into buffer
    std::string result(static_cast<size_t>(size) + 1, '\0');
    std::snprintf(result.data(), result.size(), formatStr, std::forward<Args>(args)...);
    result.resize(static_cast<size_t>(size));  // Remove null terminator from size

    return result;
}

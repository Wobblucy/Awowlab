#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>

// Forward declare Locale enum to avoid circular dependency
enum class Locale : uint8_t;

// Localized spell names, read from data/spellnames on demand. Only the ids a
// loaded log needs are parsed out of the compressed CSV, and they stay cached
// until the locale changes.
//
//   auto& db = SpellNameDatabase::instance();
//   db.setDataDirectory("data/spellnames");
//   db.setSpellNameLocale(Locale::ko_KR);   // optional, en_US by default
//   db.loadSpellIds(idsSeenInTheLog);
//   const char* name = SPELL_NAME(12345);
class SpellNameDatabase {
public:
    static SpellNameDatabase& instance();

    SpellNameDatabase(const SpellNameDatabase&) = delete;
    SpellNameDatabase& operator=(const SpellNameDatabase&) = delete;
    SpellNameDatabase(SpellNameDatabase&&) = delete;
    SpellNameDatabase& operator=(SpellNameDatabase&&) = delete;

    // Holds spell_names.csv.gz (en_US) and spell_names_{locale}.csv.gz
    void setDataDirectory(const std::string& dirPath);

    // Holds the same files made from the player's own game, which go first:
    // they are of the player's patch. Not in data/, which an update replaces.
    void setPlayerDirectory(const std::filesystem::path& dir) { playerDir_ = dir; }
    std::filesystem::path playerFile(Locale locale) const;

    // The file for a language was made or replaced: reads its names again
    void localeFileChanged(Locale locale);

    // Reads every name asked for so far again in the new language. A
    // language without a file shows the English names.
    void setSpellNameLocale(Locale locale);

    Locale getSpellNameLocale() const { return currentLocale_; }

    bool hasLocaleFile(Locale locale) const;
    // They were read from the player's own game. A Korean list that 2.0.0
    // downloaded isn't: it is used until then, and never gets newer.
    bool hasPlayerFile(Locale locale) const;

    // Parses the names of any ids not already cached, in English where the
    // language's file has no name for one. Returns how many were added.
    size_t loadSpellIds(const std::unordered_set<uint32_t>& spellIds);

    // "Spell {id}" when the name is unknown
    const char* getSpellName(uint32_t spellId) const;

    bool hasSpellName(uint32_t spellId) const;

    size_t size() const { return spellNames_.size(); }

    // Goes up each time the names change language, for anything that keeps
    // copies of them
    uint32_t revision() const { return revision_; }

    void clearCache();

private:
    SpellNameDatabase() = default;

    // The current locale's file, or the en_US one if it is missing
    std::string getEffectiveDataPath() const;
    std::string englishDataPath() const;
    std::string localeDataPath(Locale locale) const;

    // Returns the number of names added from the file at path
    size_t loadFromFile(const std::string& path, const std::unordered_set<uint32_t>& ids);

    static const char* getLocaleCode(Locale locale);

    bool decompressGzip(const std::string& filepath, std::string& output) const;

    // Returns the number of names added
    size_t parseCSVForIds(const std::string& content, const std::unordered_set<uint32_t>& targetIds);

    std::string dataDir_;
    std::filesystem::path playerDir_;
    Locale currentLocale_{};
    std::unordered_map<uint32_t, std::string> spellNames_;
    // Every id loadSpellIds was asked for, read again on a language change
    std::unordered_set<uint32_t> requestedIds_;
    // Asked for, and in none of the files, so they aren't read through for it again
    std::unordered_set<uint32_t> unknownIds_;
    uint32_t revision_ = 0;

    // Backing storage for the "Spell 12345" strings getSpellName hands out
    mutable std::unordered_map<uint32_t, std::string> fallbackCache_;
};

// Usage: awlui::Label(SPELL_NAME(spell.spell_id));
#define SPELL_NAME(id) SpellNameDatabase::instance().getSpellName(id)

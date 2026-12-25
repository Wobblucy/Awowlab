#pragma once
#include "CascStorage.h"
#include <cstdint>
#include <filesystem>
#include <future>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The game's spell names in one of its languages, out of the player's own
// install: always their patch's, and nothing to download.
namespace game_files {

struct SpellName {
    uint32_t id = 0;
    std::string name;
};

// Reads the names in the game's Spell table. False, with why in English for the log,
// when it isn't laid out as expected: a guess would give wrong names.
bool parseSpellNames(std::span<const uint8_t> table, std::vector<SpellName>& out, std::string& why);

// The language of `product` that shows the app in `locale` ("ko_KR"), or empty
// when the player hasn't installed it. Spanish and Portuguese have two each.
std::string gameLanguageFor(const Product& product, std::string_view locale);

// The version to read `locale` from: the live game, or the newest of the test
// realms that has it. -1 for none.
int productWithLanguage(const std::vector<Product>& products, std::string_view locale);

// Writes `file`, a gzipped "id,name" list headed by the game's version, which
// spellNamesVersion() reads back. Takes a few seconds. False, with why.
bool saveSpellNames(const std::filesystem::path& install, const Product& product, std::string_view locale,
                    const std::filesystem::path& file, std::string& why);

// The game version a saved file was made from, empty when there is none
std::string spellNamesVersion(const std::filesystem::path& file);

// One language's file, made in the background when the player asks for it and
// again after each patch of the game.
class SpellNameSetup {
public:
    // The app is in `locale` now and its names belong in `file`. Starts on its
    // own when that is there from another version of the game.
    void look(const std::filesystem::path& install, std::string locale, std::filesystem::path file);

    // The installed game has the language
    bool available() const { return found_; }
    // What there is to ask the player for when it isn't available
    enum class Missing { Nothing, Game, Language };
    Missing missing() const { return missing_; }
    bool running() const { return job_.valid(); }
    void start();

    enum class Outcome { None, Saved, Failed };
    // Call once a frame. What a job ended with, once; `locale` is the one it was for.
    Outcome poll(std::string& locale);
    const std::string& error() const { return error_; }   // in English, for the log

private:
    void refreshOld();

    std::filesystem::path install_, file_;
    Product product_;
    std::string locale_, jobLocale_, error_;
    bool found_ = false;
    Missing missing_ = Missing::Nothing;
    std::future<std::string> job_;                         // what went wrong, or empty
};

}  // namespace game_files

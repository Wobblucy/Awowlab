#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Reads files out of an installed World of Warcraft by fileDataID. Only ever
// reads, only from disk, and lets the game have its files open at the same time.
namespace game_files {

using Hash = std::array<uint8_t, 16>;

Hash md5(std::span<const uint8_t> bytes);
std::string toHex(const Hash& hash);

// One version of the game in an install folder, which can hold several.
struct Product {
    std::string name;       // "wow", "wowt", "wowxptr", ...
    std::string version;    // "12.2.0.71601"
    std::string buildKey;
    std::vector<std::string> languages;   // whose texts are installed: "enUS", "koKR", ...
};

// Empty when `install` isn't a World of Warcraft folder.
std::vector<Product> installedProducts(const std::filesystem::path& install);

// The game's own flag for a language, by its code. 0 for one it doesn't have.
uint32_t languageFlag(std::string_view code);

enum class ReadResult : uint8_t {
    Ok,
    NotInGame,       // this version doesn't have the file
    NotInstalled,    // it does, but the install left it out
    Encrypted,       // not released yet
    Damaged
};

class CascStorage {
public:
    // Finds the wanted files. The game's index of everything is only in memory
    // during this call. False, with error() in English for the log, when the
    // install can't be read at all; a wanted file that is missing is not that.
    // A file that differs by language is the one for `language`.
    bool open(const std::filesystem::path& install, const Product& product, std::span<const uint32_t> wanted,
              std::string_view language = "enUS");

    // The MD5 of the file as this version of the game has it, known without
    // reading the file. Null when it isn't in the game or wasn't wanted.
    const Hash* contentHash(uint32_t file) const;

    // Checked against contentHash. Safe to call from several threads.
    ReadResult read(uint32_t file, std::vector<uint8_t>& out) const;
    // The same, with zeros where the file is encrypted: the game's tables keep
    // what isn't released yet in blocks of their own.
    ReadResult readPartly(uint32_t file, std::vector<uint8_t>& out) const;
    // The game lists this file for the language it was opened with
    bool inLanguage(uint32_t file) const;

    const std::string& error() const { return error_; }

private:
    struct Index { uint8_t bucket = 0; std::vector<uint8_t> entries; };
    struct Place { uint32_t archive = 0, offset = 0, size = 0; };
    struct File { Hash content{}, encoded{}; bool hasEncoded = false, inLanguage = false; };

    bool fail(std::string why);
    bool loadIndexes();
    bool locate(const Hash& encoded, Place& out) const;
    ReadResult readEncoded(const Hash& encoded, std::vector<uint8_t>& out, bool* blanked = nullptr) const;
    ReadResult read(uint32_t file, std::vector<uint8_t>& out, bool partly) const;
    bool findContent(const std::vector<uint8_t>& root, std::span<const uint32_t> wanted, uint32_t language);

    std::filesystem::path data_;
    std::vector<Index> indexes_;    // newest first
    std::unordered_map<uint32_t, File> files_;
    std::string error_;
};

}  // namespace game_files

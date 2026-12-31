#pragma once
#include "ArtConverter.h"
#include "CascStorage.h"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Makes a preview pack (.awap) from an installed game by following a recipe
// (.awrc), which says what to convert but holds none of the game's art.
// Recipes come from tools/ability-preview/write_recipe.py, which has the layout.
namespace game_files {

class Recipe {
public:
    // How sharp a pack can be made. Players pick one; the first is the smallest.
    struct Quality {
        uint32_t largestTexture = 0;   // pixels on the longer side
        uint32_t packBytes = 0;        // what the finished pack came to in build()
        Hash finished{};               // and its MD5
    };

    bool load(std::span<const uint8_t> bytes);
    bool load(const std::filesystem::path& file);

    uint32_t encounterId() const { return encounter_; }
    const std::string& name() const { return name_; }
    const std::string& build() const { return build_; }      // the game version it was made from
    const std::vector<Quality>& qualities() const { return qualities_; }
    std::vector<uint32_t> files() const;                     // what CascStorage::open should look for
    // The pack without any art: only what the boss's abilities are and when they are used
    std::vector<uint8_t> wordsOnly() const;
    // The creatures in the pack: each one's id there and its model file
    std::vector<std::pair<uint32_t, uint32_t>> creatures() const;

private:
    friend struct Extraction;
    struct Model {
        uint32_t id = 0;
        bool ready = false;            // already converted, not from the game's files
        ModelRequest request;
        ConvertedModel made;
    };
    uint32_t packVersion_ = 0, encounter_ = 0, abilities_ = 0;
    std::string build_, name_;
    std::vector<uint8_t> middle_;
    std::vector<Model> models_;
    std::map<uint32_t, Hash> files_;
    std::vector<Quality> qualities_;
};

struct Extraction {
    std::vector<uint8_t> pack;         // empty if stopped, or if nothing could be converted
    std::array<uint32_t, 5> files{};   // how many ended with each ReadResult
    uint32_t changed = 0;              // files this version of the game has other contents for
    uint32_t failed = 0;               // files read fine that couldn't be converted
    bool exact = false;                // byte for byte the pack the recipe was made with

    // Everything was there and the same, so anything but exact is our mistake
    bool shouldBeExact() const { return !pack.empty() && changed == 0 && files[1] + files[2] + files[3] + files[4] == 0; }

    // `progress` hears how many of the recipe's files are done. Set `stop` from
    // any thread to give up early.
    static Extraction run(const Recipe& recipe, const Recipe::Quality& quality, const CascStorage& game,
                          const std::atomic<bool>& stop,
                          const std::function<void(size_t done, size_t total)>& progress = {});
};

}  // namespace game_files

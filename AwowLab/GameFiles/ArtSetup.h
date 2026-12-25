#pragma once
#include "ArtExtractor.h"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Gets the previews' art out of the player's own game: finds the install, then
// makes one pack per recipe on a thread of its own. No UI.
namespace game_files {

// The World of Warcraft folder `picked` is or lies in, as when the player
// picks _retail_. Empty when it isn't in one.
std::filesystem::path installAround(std::filesystem::path picked);

// The folder the player `chose` before, where the game's installer says it is,
// or its usual place. Empty when it isn't there. AWOWLAB_WOW_INSTALL names the
// folder instead, for a copy or a test.
std::filesystem::path likelyInstall(const std::filesystem::path& chosen = {});

// The version to offer first: the one the recipes were made from, or else the
// newest. -1 without any.
int bestProduct(const std::vector<Product>& products, const std::string& build);

class ArtSetup {
public:
    enum class Problem : uint8_t {
        None,
        NoRoom,          // on the drive the packs go to
        Unreadable,      // the install couldn't be read at all
        CantSave
    };
    struct Report {
        Problem problem = Problem::None;
        std::string why;                   // English, for the log
        bool stopped = false;              // what was finished by then is kept
        uint32_t made = 0;                 // encounters with a pack now
        uint32_t notInGame = 0;            // encounters this version of the game has too little of
        uint32_t wrong = 0;                // should have come out as expected and didn't, so not kept
        std::array<uint32_t, 5> files{};   // how many ended with each ReadResult, for the ones made
    };
    struct Progress {
        size_t done = 0, total = 0;        // files
        std::string encounter;
    };

    ArtSetup() = default;
    ~ArtSetup();
    ArtSetup(const ArtSetup&) = delete;
    ArtSetup& operator=(const ArtSetup&) = delete;

    // Reads every .awrc in the folder. Not while running.
    void loadRecipes(const std::filesystem::path& folder);
    const std::vector<Recipe>& recipes() const { return recipes_; }
    // What all the packs come to at the recipes' nth quality
    uint64_t packBytes(size_t quality) const;

    // Writes <encounter id>.awap into `packs`, replacing what is there. No pack
    // in it may be open meanwhile.
    void start(const std::filesystem::path& install, const Product& product, size_t quality,
               const std::filesystem::path& packs);
    void stop() { stop_ = true; }
    bool running() const { return running_; }
    Progress progress() const;
    // Of the last start; read it once it isn't running
    const Report& report() const { return report_; }

private:
    void run(const std::filesystem::path& install, const Product& product, size_t quality,
             const std::filesystem::path& packs);

    std::vector<Recipe> recipes_;
    std::thread worker_;
    std::atomic<bool> stop_{false}, running_{false};
    mutable std::mutex mutex_;             // for progress_
    Progress progress_;
    Report report_;
};

}  // namespace game_files

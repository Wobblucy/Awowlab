#pragma once
#include "GameFiles/ArtSetup.h"
#include "imgui.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Where the player gets the previews' animations out of their own game: which
// folder, which version, how sharp, and how it went.
namespace ability_preview {

class ArtSetupPage {
public:
    // Finds the recipes that come with AwowLab, and the game
    void open(const std::filesystem::path& recipes, const std::filesystem::path& packs);
    bool hasRecipes() const { return !job_.recipes().empty(); }
    // Encounters that could have a pack and don't
    int missing(const std::vector<uint32_t>& have) const;

    // Before showing the page again after a finished run
    void reset() { started_ = false; }
    // Draws the page between min and max. True when the player is done with it;
    // packs may have changed by then.
    bool render(ImVec2 min, ImVec2 max);
    bool working() const { return job_.running(); }

#if AWOWLAB_UI_CAPTURE
    // As if a run ended this way
    void showForCapture(const game_files::ArtSetup::Report& report);
#endif

private:
    void useInstall(const std::filesystem::path& install);
    void chooseFolder();
    void renderChoices(float width);
    bool renderOutcome();
    std::string room() const;              // what the chosen quality takes on the drive

    game_files::ArtSetup job_;
    game_files::ArtSetup::Report outcome_;
    std::filesystem::path packs_, install_;
    std::string installText_;
    std::vector<game_files::Product> products_;
    std::vector<std::string> versions_;    // as shown
    int product_ = -1;
    int quality_ = 0;
    bool notTheGame_ = false;              // the last folder picked isn't one
    bool started_ = false, wasRunning_ = false;
};

}  // namespace ability_preview

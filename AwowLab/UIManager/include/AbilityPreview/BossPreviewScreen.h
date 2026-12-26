#pragma once
#include "AbilityPreview/AbilityPreviewRenderer.h"
#include "AbilityPreview/ArtSetupPage.h"
#include "AbilityPreview/CreatureMotion.h"
#include "AbilityPreview/EffectScene.h"
#include "AbilityPreview/PreviewPack.h"
#include "UI/EncounterTextureManager.h"
#include <filesystem>
#include <string>
#include <vector>

// The Boss Preview page: a boss's abilities by phase in a list, and the chosen
// one playing on the boss's own floor with what the game says about it. Needs
// no combat log.
namespace ability_preview {

class BossPreviewScreen {
public:
    BossPreviewScreen() = default;
    ~BossPreviewScreen();
    BossPreviewScreen(const BossPreviewScreen&) = delete;
    BossPreviewScreen& operator=(const BossPreviewScreen&) = delete;

    // Where packs are kept: PNG/BossPreviews/<encounter id>.awap by the program
    static std::filesystem::path packFolder();
    // What to make them from: data/encounter_previews/<encounter id>.awrc
    static std::filesystem::path recipeFolder();

    void open(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool, bool srgbTarget,
              const std::filesystem::path& folder = packFolder());

    // Whether creatures move; true unless said otherwise. Before open.
    void setCreaturesMove(bool move) { scene_.setCreaturesMove(moves_ = move); }

    // Draws the page. True once the user leaves it.
    bool render();
    // Records the picture `render` showed; call before the UI's own pass
    void record(VkCommandBuffer cmd, uint32_t slot);

    // For UI captures: show the ability with this spell id, stopped at `ms`.
    // False when the boss has no such ability.
    bool show(uint32_t spell, double ms);
#if AWOWLAB_UI_CAPTURE
    // The setup page, after a run that ended like this if there is one
    void showSetupForCapture(const game_files::ArtSetup::Report* report);
    bool settingUpArt() const { return setup_.working(); }
#endif

private:
    struct Boss {
        std::filesystem::path path;
        std::string name;
        uint32_t encounter = 0;
    };
    void findBosses();
    void closeBoss();              // lets go of its file too
    void openSetup();
    void chooseBoss(int index);
    void chooseLine(int index);
    void renderList(ImVec2 min, ImVec2 max);
    void renderPreview(ImVec2 min, ImVec2 max);
    void renderControls(ImVec2 min, float width);

    std::filesystem::path folder_;
    ArtSetupPage setup_;
    bool settingUp_ = false;
    int missing_ = 0;              // encounters with a recipe and no pack
    std::vector<Boss> bosses_;
    int boss_ = -1;
    // The list as shown: every entry of every phase
    struct Line {
        const Phase* phase = nullptr;
        const PhaseEntry* entry = nullptr;
    };
    std::vector<Line> lines_;      // points into pack_
    int line_ = -1;
    PreviewPack pack_;
    EffectScene scene_;            // points into pack_
    CreatureMotion motion_;        // of the caster on stage; so does this
    bool moves_ = true;
    AbilityPreviewRenderer renderer_;
    EncounterTextureManager floors_;
    Camera camera_;
    std::vector<Vec3> extent_;     // of the ability on stage, for framing
    float leastBack_ = 0;
    float aspect_ = 0;             // the one back_ was worked out for
    float back_ = 0;               // how far the camera stands behind its usual place
    bool rendererReady_ = false;
    bool onStage_ = false;         // the chosen ability has something to show
    bool drawn_ = false;           // the page showed the picture this frame
    bool playing_ = true;
    bool scrollToChoice_ = false;
    double time_ = 0;              // ms; runs a little past the end before it starts again
};

}  // namespace ability_preview

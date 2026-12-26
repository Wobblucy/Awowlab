#pragma once
#include "AbilityPreview/AbilityPreviewRenderer.h"
#include "AbilityPreview/CreatureLooks.h"
#include "AbilityPreview/CreatureMotion.h"
#include "AbilityPreview/NotePlays.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class AutoAnnotationTriggerManager;
class Camera3D;
class CombatDatabase;
class DeathDatabase;
class SpellCastDatabase;
struct EnemyPlace;

// Shows the game's own art in the replay's 3D view: enemies as they look in the
// game, and the real spell effects for the automatic map notes set to them. Needs
// the encounter's art extracted from the player's own game; without it nothing
// here draws, the notes keep their shapes and the enemies their plain models.
namespace ability_preview {

class NoteEffects {
public:
    // `pass` is the one the replay's scene draws in, and `srgbTarget` whether
    // it converts to sRGB. Nothing is loaded until a note asks for an effect.
    void setUp(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool,
               VkRenderPass pass, bool srgbTarget);
    void cleanup();
    // Closes the art file, so it can be replaced; it is opened again when next needed
    void letGo();

    // The notes to draw for; null while they are hidden
    void setNotes(const AutoAnnotationTriggerManager* notes) { notes_ = notes; }

    // Whether this pull's art has something for a note
    bool canPlay(const AutoAnnotationTrigger& note);

    // What the enemies do in the pull at `nowMs`, for them to move as they did. Before
    // placeEnemy, every frame. `pull` changes when another one is opened.
    struct Pull {
        uint32_t number = 0;
        int32_t nowMs = 0;
        const SpellCastDatabase* casts = nullptr;
        const DeathDatabase* deaths = nullptr;
        const CombatDatabase* damage = nullptr;    // for the swings of a log that has them as damage only
    };
    void setPull(const Pull& pull);

    // Puts an enemy where it is this frame. How tall it stands, in yards; 0 when the art
    // hasn't got it.
    float placeEnemy(const EnemyPlace& enemy);
    // How long to keep showing an enemy after its death, for it to fall; 0 when it
    // isn't one of ours or stands still
    int32_t fallMs(std::string_view guid) const;
    // Draws them. Like draw(), once a frame and inside the scene's pass.
    void drawEnemies(VkCommandBuffer cmd, VkExtent2D extent, Camera3D& camera);

    void draw(VkCommandBuffer cmd, VkExtent2D extent, Camera3D& camera, int32_t nowMs);

private:
    struct Body {
        const Caster* look = nullptr;
        std::unique_ptr<EffectScene> scene;   // null when it can't be drawn
        float top = 0;                        // of its model as it stands
        std::string guid;                     // whose it is
        float x = 0, y = 0, facing = 0, scale = 1;   // as last placed
        CreatureMotion motion;
        bool moves = false;
        uint64_t frame = 0;                   // it was last placed in
    };
    struct Live {
        const NotePlay* play = nullptr;
        std::unique_ptr<EffectScene> scene;
    };

    bool loadPack();       // for the encounter now open; true when it has art
    void plan();           // again, when the notes or their events have changed
    bool readyToDraw();
    Body* bodyFor(const Caster& look, std::string_view guid);
    MapStage withBody(MapStage stage) const;
    CreatureMotion motionOf(const Caster& look, std::string_view guid) const;

    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkRenderPass pass_ = VK_NULL_HANDLE;
    bool srgbTarget_ = false;
    bool triedRenderer_ = false, rendererReady_ = false;
    uint32_t slot_ = 0, enemySlot_ = 0;

    const AutoAnnotationTriggerManager* notes_ = nullptr;
    AbilityPreviewRenderer renderer_;
    PreviewPack pack_;
    uint32_t encounter_ = 0;
    bool havePack_ = false;

    std::string planned_;                 // what plays_ was made from
    std::vector<NotePlay> plays_;
    std::vector<Live> live_;
    CreatureLooks looks_;
    std::vector<Body> bodies_;
    Pull pull_;
    uint64_t frame_ = 1;
};

}  // namespace ability_preview

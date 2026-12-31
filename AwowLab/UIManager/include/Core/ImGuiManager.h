#pragma once
#include <vulkan/vulkan.h>
#include <memory>
#include <vector>
#include <unordered_map>
#include <set>
#include <string>
#include <cstdint>
#include <functional>
#include "Core/LocalizationManager.h"
#include "Core/SnapshotSaveResult.h"

struct GLFWwindow;
struct ActorEvent;
struct CombatantInfoEvent;
struct MapChangeEvent;
class MapVisualizer;
class EventDatabase;
class SpellCastDatabase;
class ResourceDatabase;
class CombatDatabase;
class DeathDatabase;
class AuraDatabase;
class DispelDatabase;
class AvoidanceDatabase;
class EmoteDatabase;
class AutoAnnotationTriggerManager;

class ImGuiManager {
public:
    ImGuiManager();
    ~ImGuiManager();

    ImGuiManager(const ImGuiManager&) = delete;
    ImGuiManager& operator=(const ImGuiManager&) = delete;

    bool initialize(GLFWwindow* window, VkInstance instance, VkPhysicalDevice physicalDevice,
                   VkDevice device, uint32_t queueFamily, VkQueue graphicsQueue,
                   VkRenderPass renderPass, uint32_t minImageCount, uint32_t imageCount);

    // Dynamic CJK font loading - call when loading encounters with CJK player names
    // Scans the provided strings for CJK characters and rebuilds font atlas if needed
    // Returns true if fonts were rebuilt
    bool loadCjkFontsForStrings(const std::vector<std::string>& strings);

    // Check if current locale requires full CJK font support
    static bool isCjkLocale(const std::string& locale);

    // Scan strings for CJK characters, returns set of unique codepoints
    static std::set<uint32_t> scanForCjkCharacters(const std::vector<std::string>& strings);

    void cleanup(VkDevice device);

    void newFrame(bool renderMapVisualizer = true);
    void render(VkCommandBuffer commandBuffer);

    // True when the swapchain is an sRGB format; the UI's colours are then
    // converted so they come out as defined instead of lifted
    void setSrgbTarget(bool srgb) { srgbTarget_ = srgb; }

    // 3D rendering
    bool initialize3DRendering(VkDevice device, VkPhysicalDevice physicalDevice, VkRenderPass renderPass,
                               VkQueue graphicsQueue, VkCommandPool commandPool, bool srgbTarget);
    bool initializeSpellIcons(VkDevice device, VkPhysicalDevice physicalDevice,
                             VkQueue graphicsQueue, VkCommandPool commandPool);
    void render3D(VkDevice device, VkCommandBuffer commandBuffer, VkExtent2D extent);

    // UI state
    bool& getColorToggle() { return isWhite; }

    // Combat log visualization
    void loadEventDatabase(const EventDatabase* db);
    void loadSpellCastDatabase(const SpellCastDatabase* db);
    bool loadSpellGCDData(const std::string& csvPath);
    void loadResourceDatabase(const ResourceDatabase* db);
    void loadCombatDatabase(const CombatDatabase* db);
    void loadDeathDatabase(const DeathDatabase* db);
    void loadAuraDatabase(const AuraDatabase* db);
    void loadDispelDatabase(const DispelDatabase* db);
    void loadAvoidanceDatabase(const AvoidanceDatabase* db);
    void loadEmoteDatabase(const EmoteDatabase* db);
    void loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo);
    void generateFallbackColors();
    void loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId = 0);
    void loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap);
    void loadGuidToNameMap(const std::unordered_map<std::string, std::string>& guidToNameMap);
    // WCL actor id -> creature id (their GUIDs encode the actor id, not the
    // npc id). Empty for real combat logs.
    void loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId);
    void loadHealthScalingData(uint64_t avgPlayerHealth,
                               const std::unordered_map<std::string, uint64_t>& actorMaxHealth);
    void setExtractedData(const struct ExtractedData* data);
    void setExportCallback(std::function<SnapshotSaveResult(
        const struct ExtractedData*,
        const std::vector<struct Annotation>&,
        const std::vector<struct AutoAnnotationTrigger>&,
        const std::vector<struct CachedAnnotationEvent>&,
        int32_t, int32_t)> callback);

    // Navigation control
    bool shouldReturnToEncounterSelector() const;
    bool shouldReturnToLandingPage() const;
    bool shouldRefreshEncounters() const;
    void resetNavigationFlags();
    void resetRefreshFlag();

    // Unload databases before switching encounters
    void unloadDatabases();

    // Get spell icon loader for external use
    class SpellIconLoader* getSpellIconLoader();

    // Get auto-annotation trigger manager for direct access (e.g., snapshot import)
    AutoAnnotationTriggerManager* getAutoAnnotationTriggerManager();

    // Process deferred texture deletions - call once per frame
    // Ensures textures aren't destroyed while still in use by GPU
    void processTextureCleanup();

// Fonts sharp enough for a film whose text is this much bigger than the usual; 1 when there is none
    void drawFontsFor(float scale) { filmDensity_ = scale; }

#if AWOWLAB_UI_CAPTURE
    // Cuts ImGui off from the real mouse and keyboard and steps time by a
    // fixed amount per frame, so the UI capture mode drives every input
    // itself (through ImGuiIO's Add*Event calls) and frames come out the same
    // on every run.
    void useScriptedInput(GLFWwindow* window, float secondsPerFrame);
    // Called before every scripted frame is built, and after everything in it is drawn
    void filmWith(std::function<void()> before, std::function<void()> after) {
        beforeFilmed_ = std::move(before);
        afterFilmed_ = std::move(after);
    }
#endif

    MapVisualizer* getMapVisualizer() { return mapVisualizer.get(); }

private:
    bool srgbTarget_ = false;
#if AWOWLAB_UI_CAPTURE
    GLFWwindow* scriptedWindow_ = nullptr;
    float scriptedFrameSeconds_ = 0.0f;
    std::function<void()> beforeFilmed_, afterFilmed_;
#endif

    VkDescriptorPool descriptorPool;
    bool isWhite;
    std::unique_ptr<MapVisualizer> mapVisualizer;

    // Vulkan context for font atlas rebuild
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;

    // The atlas stays light: only the CJK characters names have needed so
    // far. The common Chinese or Korean range, and the characters the
    // texts use, are there just while the interface is in that language.
    std::set<uint32_t> loadedCjkCodepoints_;
    std::set<uint32_t> languageCodepoints_;
    bool fullCjkLoaded_ = false;

    // The language the atlas was made for. takeLanguageGlyphs() follows the
    // current one, and is true when the atlas has to be rebuilt.
    Locale glyphLocale_{};
    bool takeLanguageGlyphs();

    // Adds every font to the atlas: the CJK glyphs wanted so far, each
    // drawn at fontDensity_ so text stays sharp at larger text sizes
    void addFonts();
    // Clears the atlas and builds it again, uploading the new texture
    void rebuildFontAtlas();
    // ImGui keeps a pointer to the ranges until the atlas is built
    std::vector<ImWchar> cjkRange_;

    // Text size: the density the atlas was built at, and the size the app
    // last saved. A change rebakes the atlas once it has held for a moment,
    // so stepping through sizes doesn't rebuild on every step.
    float fontDensity_ = 1.0f;
    float savedFontScale_ = 1.0f;
    double fontScaleChangedAt_ = 0.0;
    // Saves a changed text size and rebakes the fonts; before the frame
    void followTextSize();
    float filmDensity_ = 1.0f;
    // Ctrl+= / Ctrl+- / Ctrl+0; inside the frame
    void textSizeKeys();
};

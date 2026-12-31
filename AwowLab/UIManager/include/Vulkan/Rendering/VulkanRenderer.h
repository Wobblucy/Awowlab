#pragma once
#include "Vulkan/Core/VulkanInstance.h"
#include "Vulkan/Device/VulkanDevice.h"
#include "Vulkan/Swapchain/VulkanSwapchain.h"
#include "Vulkan/Commands/VulkanCommands.h"
#include "Vulkan/Sync/VulkanSync.h"
#include "Vulkan/Swapchain/VulkanDepthBuffer.h"
#include "Core/ImGuiManager.h"
#include <memory>
#include <vector>
#include <unordered_map>
#include <string>
#include <cstdint>
#include <functional>

struct GLFWwindow;
struct ActorEvent;
struct CombatantInfoEvent;
struct MapChangeEvent;
class EventDatabase;
class SpellCastDatabase;
class ResourceDatabase;
class CombatDatabase;
class DeathDatabase;
class AuraDatabase;
class DispelDatabase;
class AvoidanceDatabase;
class EmoteDatabase;
class UIEncounterSelector;
class UILandingPage;
class UIWarcraftLogsPanel;

class VulkanRenderer {
public:
    VulkanRenderer();
    ~VulkanRenderer();

    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    bool initialize(GLFWwindow* window);

    // The 3D map renderer and spell icons, created the first time a replay
    // needs them rather than at startup: the home page and the pickers
    // before a replay don't use them. Safe to call every frame.
    void ensureSceneResources();

    // Debug builds: logs the GPU memory in use and how much it grew since
    // the last call, labelled with what just happened. Does nothing in
    // release builds or where the driver can't say.
    void logGpuMemory(const char* label);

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

    // Load combatant info (spec IDs) for role-based rendering
    void loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo);

    // Generate fallback colors for actors without COMBATANT_INFO
    void generateFallbackColors();

    // Load map change events for worldmap floor textures
    void loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId = 0);

    void loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap);

    // Load GUID to name map for resolving pet/guardian names
    void loadGuidToNameMap(const std::unordered_map<std::string, std::string>& guidToNameMap);
    // WCL actor id -> creature id (their GUIDs encode the actor id, not the
    // npc id). Empty for real combat logs.
    void loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId);

    // Load health scaling data for mob size scaling
    void loadHealthScalingData(uint64_t avgPlayerHealth,
                               const std::unordered_map<std::string, uint64_t>& actorMaxHealth);

    // Store ExtractedData reference for snapshot export
    void setExtractedData(const struct ExtractedData* data);

    // Set callback for snapshot export requests
    void setExportCallback(std::function<SnapshotSaveResult(
        const struct ExtractedData*,
        const std::vector<struct Annotation>&,
        const std::vector<struct AutoAnnotationTrigger>&,
        const std::vector<struct CachedAnnotationEvent>&,
        int32_t, int32_t)> callback);

    void drawFrame();

    // Render a frame with encounter selector UI (returns true if selection made)
    bool drawFrameWithEncounterSelector(UIEncounterSelector* selector);

    // Render a frame with landing page UI (returns true if selection made)
    bool drawFrameWithLandingPage(UILandingPage* landingPage);

    // Render a frame with WarcraftLogs fight selector UI (returns true if selection made)
    bool drawFrameWithFightSelector(UIWarcraftLogsPanel* fightSelector);

    // Render a frame with progress overlay (for long-running operations)
    void drawFrameWithProgress(const std::string& title, const std::string& message, float progress);

    // Render a frame with custom ImGui callback (for standalone visualizers)
    // `before` records drawing of its own ahead of the UI's pass, for a page
    // that shows a picture it renders; it gets the frame in flight's index.
    using BeforeUi = std::function<void(VkCommandBuffer, uint32_t slot)>;
    void drawFrameWithImGuiCallback(std::function<void()> renderCallback, const BeforeUi& before = {});


    void handleResize();

    // Navigation control
    bool shouldReturnToEncounterSelector() const;
    bool shouldReturnToLandingPage() const;
    bool shouldRefreshEncounters() const;
    void resetNavigationFlags();
    void resetRefreshFlag();

    void unloadDatabases();

    // Wait for GPU to complete all pending work (for clean transitions)
    void waitForDeviceIdle();

    // Vulkan resource accessors (for PlayAlong and other standalone renderers)
    VkDevice getDevice() const;
    VkPhysicalDevice getPhysicalDevice() const;
    // The pass 3D pipelines are built for; creates it on first use
    VkRenderPass getSceneRenderPass();
    VkQueue getGraphicsQueue() const;
    VkCommandPool getCommandPool() const;
    // The window's surface turns linear light into sRGB itself
    bool hasSrgbSurface() const;

    // Get spell icon loader for external use (e.g., PlayAlong mode)
    class SpellIconLoader* getSpellIconLoader();

    // Get auto-annotation trigger manager for direct access (e.g., snapshot import)
    AutoAnnotationTriggerManager* getAutoAnnotationTriggerManager();

    // The replay, for starting Play Along on it
    class MapVisualizer* getMapVisualizer();

    ImGuiManager* getImGuiManager() { return imguiManager.get(); }

#if AWOWLAB_UI_CAPTURE
    // RGBA8 pixels of a presented frame, top row first, as the screen shows them
    using FrameCaptureSink = std::function<void(const uint8_t* rgba, uint32_t width, uint32_t height)>;

    // Copies the next frame drawn out of the swapchain and hands it to sink
    // once the GPU has finished it. A frame that is skipped (swapchain out of
    // date, nothing acquired) never calls sink; ask again on the next one.
    void captureNextFrame(FrameCaptureSink sink);

    VkExtent2D getSwapchainExtent() const;
#endif

private:
    // For a plan that is being saved as a video: some of its pictures, between two of the window's
    void drawFilm();
    std::unique_ptr<class FilmTarget> film_;
    VkRenderPass filmPass_ = VK_NULL_HANDLE;     // like overlayPass_, but ends ready to copy from

    uint64_t lastGpuMemory_ = 0;
    bool sceneResourcesReady_ = false;

#if AWOWLAB_UI_CAPTURE
    void recordFrameCapture(VkCommandBuffer cmd, uint32_t imageIndex);
    void finishFrameCapture();
    void destroyCaptureBuffer();

    FrameCaptureSink captureSink;
    bool captureRecorded = false;
    VkBuffer captureBuffer = VK_NULL_HANDLE;
    VkDeviceMemory captureMemory = VK_NULL_HANDLE;
    VkDeviceSize captureBufferSize = 0;
    VkExtent2D captureExtent{0, 0};
#endif

    void cleanup();
    void cleanupSwapchain();
    bool recreateSwapchain();

    bool createRenderPass();
    bool createFramebuffers();
    bool createScenePasses();
    bool createSceneFramebuffers();
    bool recordCommandBuffer(VkCommandBuffer commandBuffer, uint32_t imageIndex);

    // Frame rendering helpers (reduce duplication across drawFrame* methods)
    struct FrameAcquireResult {
        bool success;
        uint32_t imageIndex;
        VkCommandBuffer commandBuffer;
    };
    FrameAcquireResult beginFrame();
    bool beginRenderPass(VkCommandBuffer cmd, uint32_t imageIndex, const VkClearColorValue& clearColor,
                         const BeforeUi& before = {});
    // The home page's background, for screens that sit on it
    VkClearColorValue pageClearColour() const;
    // A 3D frame: the scene with depth, then ImGui over it in a colour-only
    // pass. Leaves the overlay pass open, as beginRenderPass leaves its own.
    bool beginScenePass(VkCommandBuffer cmd, uint32_t imageIndex, const VkClearColorValue& clearColor,
                        const std::function<void(VkCommandBuffer, VkExtent2D)>& drawScene);
    void beginOverlayPass(VkCommandBuffer cmd, uint32_t imageIndex);
    void endRenderPassAndSubmit(VkCommandBuffer cmd, uint32_t imageIndex);
    void submitAndPresent(VkCommandBuffer cmd, uint32_t imageIndex);  // When render pass already ended
    void submitMinimalFrame(VkCommandBuffer cmd, uint32_t imageIndex);  // Recovery: submit empty frame to maintain sync

    // The GPU is gone and nothing can be drawn again. Tells the user, then
    // closes the window so every render loop exits through normal shutdown.
    void handleDeviceLost(const char* where);
    bool deviceLost = false;

    // GPU time per frame for the frame profiler: three timestamps per frame
    // slot (start, scene done, end). The pool is made the first time the
    // profiler is on, and only where the graphics queue has timestamps.
    enum class GpuMark { Start = 0, SceneDone = 1, End = 2 };
    void markGpu(VkCommandBuffer cmd, GpuMark mark);
    void readGpuTimes(size_t frame);
    VkQueryPool gpuTimestamps_ = VK_NULL_HANDLE;
    int gpuTimestampSupport_ = -1;  // -1 unknown, 0 no, 1 yes
    double gpuTickNs_ = 0.0;
    uint64_t gpuTickMask_ = ~0ull;
    bool gpuSlotStarted_[2] = {false, false};
    bool gpuSlotPending_[2] = {false, false};

    std::unique_ptr<VulkanInstance> vulkanInstance;
    std::unique_ptr<VulkanDevice> vulkanDevice;
    std::unique_ptr<VulkanSwapchain> vulkanSwapchain;
    std::unique_ptr<VulkanCommands> vulkanCommands;
    std::unique_ptr<VulkanSync> vulkanSync;
    std::unique_ptr<VulkanDepthBuffer> vulkanDepthBuffer;
    std::unique_ptr<ImGuiManager> imguiManager;

    // Colour only, for every screen's ImGui. ImGui's pipeline is built for
    // it, and overlayPass_ is compatible with it, so ImGui draws in either.
    VkRenderPass renderPass;
    std::vector<VkFramebuffer> swapchainFramebuffers;

    // Made with the depth buffer on the first replay, so screens without 3D
    // don't hold a full-window depth image
    VkRenderPass scenePass_ = VK_NULL_HANDLE;    // colour and depth, for the 3D scene
    VkRenderPass overlayPass_ = VK_NULL_HANDLE;  // keeps the scene, ImGui on top
    std::vector<VkFramebuffer> sceneFramebuffers_;
    bool depthReady_ = false;

    GLFWwindow* window;

    static constexpr int MAX_FRAMES_IN_FLIGHT = 2;
    size_t currentFrame;
    bool framebufferResized;
};

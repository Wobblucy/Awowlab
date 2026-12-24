#pragma once
#include "AbilityPreview/EffectScene.h"
#include <vulkan/vulkan.h>
#include <imgui.h>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

// Draws an EffectScene into its own image for the UI to show, or several into
// the replay's own 3D view. Its image keeps the colours the game stores,
// unconverted, because the game blends that way.
//
// Models and textures are uploaded when an ability first needs them and kept
// until clear().
namespace ability_preview {

class AbilityPreviewRenderer {
public:
    AbilityPreviewRenderer() = default;
    ~AbilityPreviewRenderer() { cleanup(); }
    AbilityPreviewRenderer(const AbilityPreviewRenderer&) = delete;
    AbilityPreviewRenderer& operator=(const AbilityPreviewRenderer&) = delete;

    // False when the graphics card can't do it (no BC textures) or a shader is
    // missing. `srgbTarget`: the window's own surface converts to sRGB.
    bool initialize(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool,
                    bool srgbTarget);
    // The same, to draw inside `pass` (colour and depth, one sample) with recordInto
    bool initializeInto(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool,
                        bool srgbTarget, VkRenderPass pass);
    // Waits for the GPU, then frees everything
    void cleanup();

    // The arena's floor, centred on `centre` with this size in yards. A null
    // view goes back to a plain floor. The caller keeps the picture alive.
    void setFloor(VkImageView view, VkSampler sampler, std::array<float, 2> centre, std::array<float, 2> size);

    // Uploads what the scene's models need. False when some of it failed.
    bool prepare(const PreviewPack& pack, const EffectScene& scene);
    // Frees every model and texture, for a change of boss. Waits for the GPU.
    void clear();

    // The picture's size in pixels. Call it from the UI, before image().
    void resize(uint32_t width, uint32_t height);
    ImTextureID image() const;

    // Records the scene, outside any render pass. `slot` is the frame in
    // flight, whose last use has finished.
    void record(VkCommandBuffer cmd, uint32_t slot, const EffectScene& scene, const Camera& camera);

    // Draws the scenes in order into the pass now open, over what is there
    void recordInto(VkCommandBuffer cmd, uint32_t slot, VkExtent2D extent,
                    const std::vector<const EffectScene*>& scenes, const Camera& camera);

    size_t textureBytes() const { return textureBytes_; }

private:
    static constexpr uint32_t kSlots = 4;         // two frames in flight, and the replay records twice in each

    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    struct Target {
        Image colour, depth, resolved;
        VkImageView shown = VK_NULL_HANDLE;   // `resolved` as the UI reads it
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkDescriptorSet descriptor = VK_NULL_HANDLE;
        uint32_t width = 0, height = 0;
        int framesLeft = 0;                   // once replaced, until it can go
    };
    struct GpuModel {
        Buffer vertices, indices;
        std::vector<VkDescriptorSet> batchTextures, emitterTextures;
    };
    struct Slot {
        Buffer frame, draws, bones, particles;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    using TextureKey = std::array<uint64_t, 3>;   // texture id * 4 + how it repeats

    struct SceneDraws {
        uint32_t firstParticleDraw = 0, particleDraws = 0, firstDraw = 0, draws = 0;
    };

    bool setUp(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool,
               bool srgbTarget, VkRenderPass pass);
    // Works out this frame's draws and fills the slot's buffers with them
    bool fill(Slot& slot, const std::vector<const EffectScene*>& scenes, const Camera& camera);
    void draw(VkCommandBuffer cmd, const Slot& slot, VkExtent2D extent, bool stage);
    bool createPass();
    bool createLayouts();
    VkPipeline pipeline(int kind, uint32_t blend, uint32_t flags);
    bool createImage(uint32_t width, uint32_t height, uint32_t mips, VkFormat format, VkSampleCountFlagBits samples,
                     VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageAspectFlags aspect, Image& out);
    void destroy(Image& image);
    void destroy(Buffer& buffer);
    void destroy(Target& target);
    bool createTarget(uint32_t width, uint32_t height, Target& out);
    bool reserve(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage);
    bool uploadTextures(const PreviewPack& pack, const std::vector<uint32_t>& ids);
    VkDescriptorSet textureSet(const TextureKey& key);
    VkDescriptorSet allocate(VkDescriptorSetLayout layout);
    VkDescriptorSet writeTextures(const std::array<VkDescriptorImageInfo, 3>& images);
    void freeModels();

    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    bool srgbTarget_ = false;
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
    VkFormat depthFormat_ = VK_FORMAT_UNDEFINED;

    VkRenderPass pass_ = VK_NULL_HANDLE;
    bool ownsPass_ = true;
    bool linearOut_ = false;                      // the pass converts to sRGB as it stores
    VkDescriptorSetLayout frameLayout_ = VK_NULL_HANDLE, textureLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    std::array<VkShaderModule, 6> shaders_{};     // vertex and fragment for each kind
    std::unordered_map<uint32_t, VkPipeline> pipelines_;
    std::array<VkSampler, 4> samplers_{};
    VkDescriptorPool framePool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> texturePools_;  // freed with the models
    std::array<Slot, kSlots> slots_{};

    Target target_;
    std::vector<Target> retired_;

    Image white_;
    std::unordered_map<uint32_t, Image> textures_;
    std::unordered_map<uint32_t, GpuModel> models_;
    std::map<TextureKey, VkDescriptorSet> textureSets_;
    size_t textureBytes_ = 0;

    VkDescriptorImageInfo floor_{};
    std::array<float, 4> floorArea_{};
    VkDescriptorSet floorSet_ = VK_NULL_HANDLE;

    // Kept to reuse their memory
    std::vector<EffectScene::Draw> draws_, sceneDraws_;
    std::vector<ParticleVertex> particleVertices_, sceneVertices_;
    std::vector<ParticleDraw> particleDraws_, sceneParticleDraws_;
    std::vector<SceneDraws> perScene_;
};

}  // namespace ability_preview

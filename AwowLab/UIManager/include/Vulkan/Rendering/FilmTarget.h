#pragma once
#include "Vulkan/Swapchain/VulkanDepthBuffer.h"

#include <vulkan/vulkan.h>
#include <imgui.h>

#include <cstdint>
#include <functional>

// A picture of its own to draw the scene into, whatever size the window has, and to read back for a film. The window
// can show the last one.
class FilmTarget {
public:
    struct Vulkan {
        VkPhysicalDevice card = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        VkCommandPool pool = VK_NULL_HANDLE;
        VkRenderPass scenePass = VK_NULL_HANDLE;     // the one 3D pipelines are built for
        VkRenderPass overlayPass = VK_NULL_HANDLE;   // ImGui over it, leaving the picture ready to copy from
        VkFormat format = VK_FORMAT_UNDEFINED;       // the window's, for the passes' sake
    };
    FilmTarget() = default;
    ~FilmTarget();
    FilmTarget(const FilmTarget&) = delete;
    FilmTarget& operator=(const FilmTarget&) = delete;

    bool make(const Vulkan& vulkan, uint32_t width, uint32_t height);
    VkExtent2D size() const { return size_; }

    // Draws one picture and waits for it. The queue has to be idle. `pixels` gets rows from the top, 4 bytes a pixel in
    // the format's order; leave it out for a picture nobody keeps.
    using Pixels = std::function<void(const uint8_t* pixels, bool bgra)>;
    bool draw(const std::function<void(VkCommandBuffer, VkExtent2D)>& scene, ImDrawData* over, const Pixels& pixels);

    ImTextureID picture() const { return drawn_ ? reinterpret_cast<ImTextureID>(shown_) : ImTextureID{}; }

private:
    void letGo();

    Vulkan vk_;
    VkExtent2D size_{0, 0};
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory imageMemory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VulkanDepthBuffer depth_;
    VkFramebuffer sceneFrame_ = VK_NULL_HANDLE, overlayFrame_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory bufferMemory_ = VK_NULL_HANDLE;
    void* mapped_ = nullptr;
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSet shown_ = VK_NULL_HANDLE;
    bool drawn_ = false;
};

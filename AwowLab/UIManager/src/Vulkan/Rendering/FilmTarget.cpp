#include "Vulkan/Rendering/FilmTarget.h"
#include "Vulkan/Buffers/VulkanBufferUtils.h"

#include <imgui_impl_vulkan.h>

#include <array>

FilmTarget::~FilmTarget() { letGo(); }

void FilmTarget::letGo() {
    if (vk_.device == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(vk_.device);
    if (shown_) ImGui_ImplVulkan_RemoveTexture(shown_);
    if (mapped_) vkUnmapMemory(vk_.device, bufferMemory_);
    vulkan_buffers::destroyBuffer(vk_.device, buffer_, bufferMemory_);
    if (commands_) vkFreeCommandBuffers(vk_.device, vk_.pool, 1, &commands_);
    vkDestroyFence(vk_.device, fence_, nullptr);
    vkDestroySampler(vk_.device, sampler_, nullptr);
    vkDestroyFramebuffer(vk_.device, sceneFrame_, nullptr);
    vkDestroyFramebuffer(vk_.device, overlayFrame_, nullptr);
    depth_.cleanup(vk_.device);
    vkDestroyImageView(vk_.device, view_, nullptr);
    vkDestroyImage(vk_.device, image_, nullptr);
    vkFreeMemory(vk_.device, imageMemory_, nullptr);
    vk_ = {};
    drawn_ = false;
}

bool FilmTarget::make(const Vulkan& vulkan, uint32_t width, uint32_t height) {
    letGo();
    vk_ = vulkan;
    size_ = {width, height};
    const VkDevice device = vk_.device;

    VkImageCreateInfo image{};
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = vk_.format;
    image.extent = {width, height, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (vkCreateImage(device, &image, nullptr, &image_) != VK_SUCCESS) return false;
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(device, image_, &needs);
    const auto type = vulkan_buffers::findMemoryType(vk_.card, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!type) return false;
    VkMemoryAllocateInfo memory{};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memory.allocationSize = needs.size;
    memory.memoryTypeIndex = *type;
    if (vkAllocateMemory(device, &memory, nullptr, &imageMemory_) != VK_SUCCESS || vkBindImageMemory(device, image_, imageMemory_, 0) != VK_SUCCESS) return false;

    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = image_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = vk_.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device, &view, nullptr, &view_) != VK_SUCCESS) return false;
    if (!depth_.initialize(vk_.card, device, width, height)) return false;

    const std::array views{view_, depth_.getImageView()};
    VkFramebufferCreateInfo frame{};
    frame.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    frame.renderPass = vk_.scenePass;
    frame.attachmentCount = 2;
    frame.pAttachments = views.data();
    frame.width = width;
    frame.height = height;
    frame.layers = 1;
    if (vkCreateFramebuffer(device, &frame, nullptr, &sceneFrame_) != VK_SUCCESS) return false;
    frame.renderPass = vk_.overlayPass;
    frame.attachmentCount = 1;
    if (vkCreateFramebuffer(device, &frame, nullptr, &overlayFrame_) != VK_SUCCESS) return false;

    // Cached where the card has it: reading a picture out of uncached memory takes most of a second
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
    constexpr VkMemoryPropertyFlags kReadable = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    constexpr VkMemoryPropertyFlags kCached = kReadable | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    const bool cached = vulkan_buffers::findMemoryType(vk_.card, ~0u, kCached).has_value();
    if (!(cached && vulkan_buffers::createBuffer(device, vk_.card, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, kCached, buffer_, bufferMemory_)) &&
        !vulkan_buffers::createBuffer(device, vk_.card, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, kReadable, buffer_, bufferMemory_)) return false;
    if (vkMapMemory(device, bufferMemory_, 0, bytes, 0, &mapped_) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commands.commandPool = vk_.pool;
    commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commands.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device, &commands, &commands_) != VK_SUCCESS) return false;
    VkFenceCreateInfo fence{};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device, &fence, nullptr, &fence_) != VK_SUCCESS) return false;
    VkSamplerCreateInfo sampler{};
    sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device, &sampler, nullptr, &sampler_) != VK_SUCCESS) return false;
    shown_ = ImGui_ImplVulkan_AddTexture(sampler_, view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return shown_ != VK_NULL_HANDLE;
}

bool FilmTarget::draw(const std::function<void(VkCommandBuffer, VkExtent2D)>& scene, ImDrawData* over, const Pixels& pixels) {
    if (!shown_) return false;
    vkResetCommandBuffer(commands_, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(commands_, &begin) != VK_SUCCESS) return false;

    std::array<VkClearValue, 2> clear{};
    clear[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    clear[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = vk_.scenePass;
    pass.framebuffer = sceneFrame_;
    pass.renderArea.extent = size_;
    pass.clearValueCount = 2;
    pass.pClearValues = clear.data();
    vkCmdBeginRenderPass(commands_, &pass, VK_SUBPASS_CONTENTS_INLINE);
    scene(commands_, size_);
    vkCmdEndRenderPass(commands_);

    pass.renderPass = vk_.overlayPass;
    pass.framebuffer = overlayFrame_;
    pass.clearValueCount = 0;
    pass.pClearValues = nullptr;
    vkCmdBeginRenderPass(commands_, &pass, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(over, commands_);
    vkCmdEndRenderPass(commands_);

    VkImageMemoryBarrier turn{};
    turn.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    turn.srcQueueFamilyIndex = turn.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    turn.image = image_;
    turn.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // The overlay pass has already made it a picture to copy from
    turn.oldLayout = turn.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    turn.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    turn.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &turn);
    if (pixels) {
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {size_.width, size_.height, 1};
        vkCmdCopyImageToBuffer(commands_, image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_, 1, &region);
        VkBufferMemoryBarrier host{};
        host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = buffer_;
        host.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 0, nullptr);
    }
    turn.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    turn.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    turn.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(commands_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &turn);
    if (vkEndCommandBuffer(commands_) != VK_SUCCESS) return false;

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands_;
    vkResetFences(vk_.device, 1, &fence_);
    if (vkQueueSubmit(vk_.queue, 1, &submit, fence_) != VK_SUCCESS) return false;
    if (vkWaitForFences(vk_.device, 1, &fence_, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return false;
    drawn_ = true;
    if (pixels) pixels(static_cast<const uint8_t*>(mapped_), vk_.format == VK_FORMAT_B8G8R8A8_SRGB || vk_.format == VK_FORMAT_B8G8R8A8_UNORM);
    return true;
}

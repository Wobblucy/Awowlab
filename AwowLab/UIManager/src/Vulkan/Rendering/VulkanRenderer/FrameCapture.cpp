// Frame readback for the debug UI capture mode (docs/UI-CAPTURE.md)

#if AWOWLAB_UI_CAPTURE

#include "Vulkan/Rendering/VulkanRenderer.h"
#include "Vulkan/Buffers/VulkanBufferUtils.h"
#include "Core/ErrorLogger.h"
#include <vector>

namespace {

enum class ChannelOrder { Rgba, Bgra, Unsupported };

ChannelOrder channelOrderOf(VkFormat format) {
    switch (format) {
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_B8G8R8A8_UNORM:
            return ChannelOrder::Bgra;
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
        case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
            return ChannelOrder::Rgba;
        default:
            return ChannelOrder::Unsupported;
    }
}

}  // namespace

void VulkanRenderer::captureNextFrame(FrameCaptureSink sink) {
    captureSink = std::move(sink);
}

VkExtent2D VulkanRenderer::getSwapchainExtent() const {
    return vulkanSwapchain ? vulkanSwapchain->getExtent() : VkExtent2D{0, 0};
}

void VulkanRenderer::destroyCaptureBuffer() {
    if (vulkanDevice && vulkanDevice->getLogicalDevice()) {
        vulkan_buffers::destroyBuffer(vulkanDevice->getLogicalDevice(), captureBuffer, captureMemory);
    }
    captureBufferSize = 0;
}

// Recorded after the render pass, which leaves the image in PRESENT_SRC
void VulkanRenderer::recordFrameCapture(VkCommandBuffer cmd, uint32_t imageIndex) {
    captureRecorded = false;
    if (!captureSink) {
        return;
    }

    if (!vulkanSwapchain->canReadBack()) {
        AWOW_LOG_ERROR("CAPTURE", "Swapchain images cannot be read back on this device");
        captureSink = nullptr;
        return;
    }
    if (channelOrderOf(vulkanSwapchain->getImageFormat()) == ChannelOrder::Unsupported) {
        AWOW_LOG_ERROR("CAPTURE", "Unsupported swapchain format " +
                       std::to_string(static_cast<int>(vulkanSwapchain->getImageFormat())));
        captureSink = nullptr;
        return;
    }

    const VkExtent2D extent = vulkanSwapchain->getExtent();
    const VkDeviceSize size = static_cast<VkDeviceSize>(extent.width) * extent.height * 4;
    VkDevice device = vulkanDevice->getLogicalDevice();

    if (size != captureBufferSize) {
        vulkan_buffers::destroyBuffer(device, captureBuffer, captureMemory);
        captureBufferSize = 0;
        // Cached where the card has it: reading a picture out of uncached memory
        // takes most of a second
        constexpr VkMemoryPropertyFlags kReadable = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const auto create = [&](VkMemoryPropertyFlags memory) {
            return vulkan_buffers::createBuffer(device, vulkanDevice->getPhysicalDevice(), size,
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT, memory, captureBuffer, captureMemory);
        };
        if (!create(kReadable | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) && !create(kReadable)) {
            AWOW_LOG_ERROR("CAPTURE", "Could not allocate the readback buffer");
            captureSink = nullptr;
            return;
        }
        captureBufferSize = size;
    }

    VkImage image = vulkanSwapchain->getImages()[imageIndex];

    VkImageMemoryBarrier toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toTransfer.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = image;
    toTransfer.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &toTransfer);

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent.width, extent.height, 1};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           captureBuffer, 1, &region);

    VkImageMemoryBarrier toPresent = toTransfer;
    toPresent.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toPresent.dstAccessMask = 0;
    toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &toPresent);

    // The buffer is host coherent, but the host still needs the transfer
    // writes made visible to it
    VkBufferMemoryBarrier toHost{};
    toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.buffer = captureBuffer;
    toHost.size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 0, nullptr, 1, &toHost, 0, nullptr);

    captureExtent = extent;
    captureRecorded = true;
}

// Called right after the frame was submitted with this slot's fence
void VulkanRenderer::finishFrameCapture() {
    if (!captureRecorded) {
        return;
    }
    captureRecorded = false;

    VkDevice device = vulkanDevice->getLogicalDevice();
    VkFence fence = vulkanSync->getInFlightFence(currentFrame);
    if (vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        AWOW_LOG_ERROR("CAPTURE", "Waiting for the captured frame failed");
        return;
    }

    void* mapped = nullptr;
    if (vkMapMemory(device, captureMemory, 0, captureBufferSize, 0, &mapped) != VK_SUCCESS) {
        AWOW_LOG_ERROR("CAPTURE", "Could not map the readback buffer");
        return;
    }

    // Bytes as stored are what the screen shows, sRGB or not; only the
    // channel order and the alpha (meaningless once composited) change
    const size_t pixelCount = static_cast<size_t>(captureExtent.width) * captureExtent.height;
    const auto* src = static_cast<const uint8_t*>(mapped);
    std::vector<uint8_t> rgba(pixelCount * 4);
    const bool bgra = channelOrderOf(vulkanSwapchain->getImageFormat()) == ChannelOrder::Bgra;
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t* p = src + i * 4;
        uint8_t* out = rgba.data() + i * 4;
        out[0] = bgra ? p[2] : p[0];
        out[1] = p[1];
        out[2] = bgra ? p[0] : p[2];
        out[3] = 255;
    }
    vkUnmapMemory(device, captureMemory);

    FrameCaptureSink sink = std::move(captureSink);
    captureSink = nullptr;
    sink(rgba.data(), captureExtent.width, captureExtent.height);
}

#endif

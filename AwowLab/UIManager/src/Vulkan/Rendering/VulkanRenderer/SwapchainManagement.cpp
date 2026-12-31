#include "Vulkan/Rendering/VulkanRenderer.h"
#include "Vulkan/Rendering/FilmTarget.h"
#include <GLFW/glfw3.h>

void VulkanRenderer::handleResize() {
    framebufferResized = true;
}

void VulkanRenderer::waitForDeviceIdle() {
    if (vulkanDevice && vulkanDevice->getLogicalDevice() != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vulkanDevice->getLogicalDevice());
    }
}

bool VulkanRenderer::recreateSwapchain() {
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    if (width == 0 || height == 0) {
        // Minimised: a swapchain cannot be 0x0. Waiting here for the window to
        // come back would stop the caller's loop (autosave, live polling), so
        // leave it for the first frame after that.
        framebufferResized = true;
        return false;
    }

    vkDeviceWaitIdle(vulkanDevice->getLogicalDevice());

    cleanupSwapchain();

    if (!vulkanSwapchain->initialize(vulkanDevice->getPhysicalDevice(),
                                      vulkanDevice->getLogicalDevice(),
                                      vulkanInstance->getSurface(),
                                      window)) {
        return false;
    }
    const VkFormat swapchainFormat = vulkanSwapchain->getImageFormat();
    imguiManager->setSrgbTarget((swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB));

    vulkanSync->initializeImageTracking(vulkanSwapchain->getImageCount());

    if (!createFramebuffers()) {
        return false;
    }

    // The depth buffer follows the window, once a replay has made it
    if (depthReady_) {
        auto extent = vulkanSwapchain->getExtent();
        if (!vulkanDepthBuffer->initialize(vulkanDevice->getPhysicalDevice(),
                                            vulkanDevice->getLogicalDevice(),
                                            extent.width,
                                            extent.height)) {
            return false;
        }
        if (!createSceneFramebuffers()) {
            return false;
        }
    }

    return true;
}

void VulkanRenderer::cleanupSwapchain() {
    for (auto framebuffer : swapchainFramebuffers) {
        vkDestroyFramebuffer(vulkanDevice->getLogicalDevice(), framebuffer, nullptr);
    }
    swapchainFramebuffers.clear();
    for (auto framebuffer : sceneFramebuffers_) {
        if (framebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(vulkanDevice->getLogicalDevice(), framebuffer, nullptr);
        }
    }
    sceneFramebuffers_.clear();

    if (vulkanDepthBuffer && depthReady_) {
        vulkanDepthBuffer->cleanup(vulkanDevice->getLogicalDevice());
    }

    vulkanSwapchain->cleanup(vulkanDevice->getLogicalDevice());
}

void VulkanRenderer::cleanup() {
    if (vulkanDevice && vulkanDevice->getLogicalDevice()) {
        vkDeviceWaitIdle(vulkanDevice->getLogicalDevice());

        film_.reset();
        // Reverse creation order: app resources, swapchain, render pass and
        // sync objects, then device and instance
        if (imguiManager) {
            imguiManager->cleanup(vulkanDevice->getLogicalDevice());
        }

#if AWOWLAB_UI_CAPTURE
        destroyCaptureBuffer();
#endif
        if (gpuTimestamps_ != VK_NULL_HANDLE) {
            vkDestroyQueryPool(vulkanDevice->getLogicalDevice(), gpuTimestamps_, nullptr);
            gpuTimestamps_ = VK_NULL_HANDLE;
        }

        cleanupSwapchain();

        if (renderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(vulkanDevice->getLogicalDevice(), renderPass, nullptr);
            renderPass = VK_NULL_HANDLE;
        }
        for (VkRenderPass* pass : {&scenePass_, &overlayPass_, &filmPass_}) {
            if (*pass != VK_NULL_HANDLE) {
                vkDestroyRenderPass(vulkanDevice->getLogicalDevice(), *pass, nullptr);
                *pass = VK_NULL_HANDLE;
            }
        }

        if (vulkanSync) {
            vulkanSync->cleanup(vulkanDevice->getLogicalDevice());
        }

        if (vulkanCommands) {
            vulkanCommands->cleanup(vulkanDevice->getLogicalDevice());
        }

        if (vulkanDevice) {
            vulkanDevice->cleanup();
        }

        if (vulkanInstance) {
            vulkanInstance->cleanup();
        }
    }
}

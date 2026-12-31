#include "Core/MapVisualizer.h"
#include "Planner/PlanView.h"
#include "Vulkan/Rendering/FilmTarget.h"
#include "Vulkan/Rendering/VulkanRenderer.h"
#include "UI/Panels/Navigation/UIEncounterSelector.h"
#include "UI/Panels/Navigation/UILandingPage.h"
#include "UI/Panels/WarcraftLogs/UIWarcraftLogsPanel.h"
#include "Core/DebugConfig.h"
#include "Core/ErrorLogger.h"
#include "Core/LocalizationManager.h"
#include "Core/FrameProfiler.h"
#include <imgui.h>
#include "AwlUI/Components.h"
#include <GLFW/glfw3.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <array>
#include <cmath>

bool VulkanRenderer::recordCommandBuffer(VkCommandBuffer commandBuffer, uint32_t imageIndex) {
    const VkClearColorValue clearColor = imguiManager->getColorToggle()
        ? VkClearColorValue{{1.0f, 1.0f, 1.0f, 1.0f}}
        : VkClearColorValue{{0.0f, 0.0f, 0.0f, 1.0f}};

    auto drawScene = [this](VkCommandBuffer cmd, VkExtent2D extent) {
        imguiManager->render3D(vulkanDevice->getLogicalDevice(), cmd, extent);
    };
    if (!beginScenePass(commandBuffer, imageIndex, clearColor, drawScene)) {
        return false;
    }
    imguiManager->render(commandBuffer);

    vkCmdEndRenderPass(commandBuffer);
#if AWOWLAB_UI_CAPTURE
    recordFrameCapture(commandBuffer, imageIndex);
#endif
    markGpu(commandBuffer, GpuMark::End);

    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        return false;
    }

    return true;
}

void VulkanRenderer::handleDeviceLost(const char* where) {
    if (deviceLost) {
        return;
    }
    deviceLost = true;

    AWOW_LOG_ERROR("Vulkan", std::string("Device lost in ") + where + ", closing");
#ifdef _WIN32
    MessageBoxA(nullptr, L("error.gpu_lost_message"), L("error.gpu_lost_title"), MB_ICONERROR);
#endif
    if (window) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
}

VulkanRenderer::FrameAcquireResult VulkanRenderer::beginFrame() {
    if (deviceLost) {
        return {false, 0, VK_NULL_HANDLE};
    }

    // Minimised: nothing to draw to. The caller's loop carries on without a frame.
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    if (width == 0 || height == 0) {
        return {false, 0, VK_NULL_HANDLE};
    }

    VkDevice device = vulkanDevice->getLogicalDevice();
    size_t frame = currentFrame;
    perf::frameStart();

    VkFence inFlightFence = vulkanSync->getInFlightFence(frame);
    if (inFlightFence == VK_NULL_HANDLE) {
        AWOW_LOG_ERROR("Vulkan", "In-flight fence is null for frame " + std::to_string(frame));
        return {false, 0, VK_NULL_HANDLE};
    }
    perf::waitBegin();
    VkResult waitResult = vkWaitForFences(device, 1, &inFlightFence, VK_TRUE, UINT64_MAX);
    perf::waitEnd();
    if (waitResult == VK_ERROR_DEVICE_LOST) {
        handleDeviceLost("frame fence wait");
        return {false, 0, VK_NULL_HANDLE};
    } else if (waitResult != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Waiting for the frame fence failed, result=" + std::to_string(static_cast<int>(waitResult)));
        return {false, 0, VK_NULL_HANDLE};
    }

    // This slot's previous work has finished: its GPU times can be read, and
    // deferred texture deletions can run
    readGpuTimes(frame);
    if (imguiManager) {
        imguiManager->processTextureCleanup();
    }

    if (vulkanSwapchain->getSwapchain() == VK_NULL_HANDLE) {
        AWOW_LOG_ERROR("Vulkan", "Swapchain is null, attempting recreation");
        if (!recreateSwapchain()) {
            return {false, 0, VK_NULL_HANDLE};
        }
        // Skip this frame after recreation to ensure clean sync state
        return {false, 0, VK_NULL_HANDLE};
    }

    VkSemaphore imageAvailableSemaphore = vulkanSync->getImageAvailableSemaphore(frame);
    if (imageAvailableSemaphore == VK_NULL_HANDLE) {
        AWOW_LOG_ERROR("Vulkan", "Image available semaphore is null for frame " + std::to_string(frame));
        return {false, 0, VK_NULL_HANDLE};
    }

    uint32_t imageIndex;
    perf::waitBegin();
    VkResult result = vkAcquireNextImageKHR(device, vulkanSwapchain->getSwapchain(),
                                           UINT64_MAX,
                                           imageAvailableSemaphore,
                                           VK_NULL_HANDLE, &imageIndex);
    perf::waitEnd();

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR) {
        AWOW_DEBUG_LOG(VULKAN_RESOURCES, "Swapchain out of date, recreating");
        recreateSwapchain();
        return {false, 0, VK_NULL_HANDLE};
    } else if (result == VK_ERROR_DEVICE_LOST) {
        handleDeviceLost("image acquire");
        return {false, 0, VK_NULL_HANDLE};
    } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        AWOW_LOG_ERROR("Vulkan", "Failed to acquire swapchain image, result=" + std::to_string(static_cast<int>(result)));
        return {false, 0, VK_NULL_HANDLE};
    }

    if (imageIndex >= swapchainFramebuffers.size()) {
        AWOW_LOG_ERROR("Vulkan", "imageIndex out of bounds: " + std::to_string(imageIndex) +
                       " >= " + std::to_string(swapchainFramebuffers.size()));
        recreateSwapchain();
        return {false, 0, VK_NULL_HANDLE};
    }

    // The acquired image may still be in use by an earlier frame slot
    VkFence imageInFlightFence = vulkanSync->getImageInFlightFence(imageIndex);
    if (imageInFlightFence != VK_NULL_HANDLE) {
        perf::waitBegin();
        VkResult imageWaitResult = vkWaitForFences(device, 1, &imageInFlightFence, VK_TRUE, UINT64_MAX);
        perf::waitEnd();
        if (imageWaitResult == VK_ERROR_DEVICE_LOST) {
            handleDeviceLost("swapchain image fence wait");
            return {false, 0, VK_NULL_HANDLE};
        } else if (imageWaitResult != VK_SUCCESS) {
            AWOW_LOG_ERROR("Vulkan", "Waiting for the swapchain image fence failed, result=" +
                           std::to_string(static_cast<int>(imageWaitResult)));
            return {false, 0, VK_NULL_HANDLE};
        }
    }

    vulkanSync->setImageInFlightFence(imageIndex, inFlightFence);

    // The fence is reset in submitAndPresent right before the submit, so a
    // path that bails out before submitting leaves it signalled

    VkCommandBuffer commandBuffer = vulkanCommands->getCommandBuffer(frame);
    vkResetCommandBuffer(commandBuffer, 0);

    return {true, imageIndex, commandBuffer};
}

VkClearColorValue VulkanRenderer::pageClearColour() const {
    // The page colour (awlui Surface0), so a frame drawn mid-resize doesn't
    // flash a different one. On an sRGB swapchain the clear value is linear.
    return hasSrgbSurface() ? VkClearColorValue{{0.0044f, 0.0047f, 0.0055f, 1.0f}}
                : VkClearColorValue{{0.055f, 0.058f, 0.065f, 1.0f}};
}

bool VulkanRenderer::hasSrgbSurface() const {
    const VkFormat format = vulkanSwapchain->getImageFormat();
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB;
}

bool VulkanRenderer::beginRenderPass(VkCommandBuffer cmd, uint32_t imageIndex, const VkClearColorValue& clearColor,
                                     const BeforeUi& before) {
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;

    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Failed to begin recording command buffer");
        return false;
    }
    markGpu(cmd, GpuMark::Start);
    if (before) {
        before(cmd, static_cast<uint32_t>(currentFrame));
        markGpu(cmd, GpuMark::SceneDone);
    }

    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = renderPass;
    renderPassInfo.framebuffer = swapchainFramebuffers[imageIndex];
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = vulkanSwapchain->getExtent();

    VkClearValue clearValue{};
    clearValue.color = clearColor;
    renderPassInfo.clearValueCount = 1;
    renderPassInfo.pClearValues = &clearValue;

    vkCmdBeginRenderPass(cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    return true;
}

bool VulkanRenderer::beginScenePass(VkCommandBuffer cmd, uint32_t imageIndex, const VkClearColorValue& clearColor,
                                    const std::function<void(VkCommandBuffer, VkExtent2D)>& drawScene) {
    // Without the depth buffer (it failed to be made) the frame is ImGui alone
    if (scenePass_ == VK_NULL_HANDLE || overlayPass_ == VK_NULL_HANDLE ||
        imageIndex >= sceneFramebuffers_.size()) {
        return beginRenderPass(cmd, imageIndex, clearColor);
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Failed to begin recording command buffer");
        return false;
    }
    markGpu(cmd, GpuMark::Start);

    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = scenePass_;
    renderPassInfo.framebuffer = sceneFramebuffers_[imageIndex];
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = vulkanSwapchain->getExtent();

    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = clearColor;
    clearValues[1].depthStencil = {1.0f, 0};
    renderPassInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
    renderPassInfo.pClearValues = clearValues.data();

    vkCmdBeginRenderPass(cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    if (drawScene) {
        FRAME_PROFILE_SCOPE("Scene");
        drawScene(cmd, vulkanSwapchain->getExtent());
    }
    vkCmdEndRenderPass(cmd);
    markGpu(cmd, GpuMark::SceneDone);

    beginOverlayPass(cmd, imageIndex);
    return true;
}

void VulkanRenderer::beginOverlayPass(VkCommandBuffer cmd, uint32_t imageIndex) {
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = overlayPass_;
    renderPassInfo.framebuffer = swapchainFramebuffers[imageIndex];
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = vulkanSwapchain->getExtent();
    vkCmdBeginRenderPass(cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
}

void VulkanRenderer::endRenderPassAndSubmit(VkCommandBuffer cmd, uint32_t imageIndex) {
    vkCmdEndRenderPass(cmd);
#if AWOWLAB_UI_CAPTURE
    recordFrameCapture(cmd, imageIndex);
#endif
    markGpu(cmd, GpuMark::End);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Failed to end command buffer - attempting recovery");
        // Submit anyway so the semaphores stay consistent
    }

    submitAndPresent(cmd, imageIndex);
}

void VulkanRenderer::submitMinimalFrame(VkCommandBuffer cmd, uint32_t imageIndex) {
    // Rendering failed after an image was acquired. An empty pass still
    // consumes the acquire semaphore and signals the fence.
    AWOW_DEBUG_LOG(VULKAN_RESOURCES, "Submitting minimal frame to maintain sync");

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;

    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Frame recovery failed to begin command buffer - sync state corrupted");
        currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
        return;
    }

    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = renderPass;
    renderPassInfo.framebuffer = swapchainFramebuffers[imageIndex];
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = vulkanSwapchain->getExtent();

    VkClearValue clearValue{};
    clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    renderPassInfo.clearValueCount = 1;
    renderPassInfo.pClearValues = &clearValue;

    vkCmdBeginRenderPass(cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(cmd);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Frame recovery failed to end command buffer - sync state corrupted");
        currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
        return;
    }

    submitAndPresent(cmd, imageIndex);
}

void VulkanRenderer::submitAndPresent(VkCommandBuffer cmd, uint32_t imageIndex) {
    FRAME_PROFILE_SCOPE("Submit and present");
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

    VkSemaphore waitSemaphores[] = {vulkanSync->getImageAvailableSemaphore(currentFrame)};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;

    VkSemaphore signalSemaphores[] = {vulkanSync->getRenderFinishedSemaphore(currentFrame)};
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;

    VkDevice device = vulkanDevice->getLogicalDevice();
    VkFence inFlightFence = vulkanSync->getInFlightFence(currentFrame);
    vkResetFences(device, 1, &inFlightFence);

    VkResult submitResult = vkQueueSubmit(vulkanDevice->getGraphicsQueue(), 1, &submitInfo, inFlightFence);
    if (submitResult != VK_SUCCESS) {
        // The fence was reset but nothing will signal it now. Put a signalled
        // one in its place or the next wait on this slot never returns.
        vulkanSync->recreateInFlightFence(device, currentFrame);
        if (submitResult == VK_ERROR_DEVICE_LOST) {
            handleDeviceLost("queue submit");
        } else {
            AWOW_LOG_ERROR("Vulkan", "Failed to submit command buffer, result=" +
                           std::to_string(static_cast<int>(submitResult)));
        }
        return;
    }

#if AWOWLAB_UI_CAPTURE
    finishFrameCapture();
#endif

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;

    VkSwapchainKHR swapchains[] = {vulkanSwapchain->getSwapchain()};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapchains;
    presentInfo.pImageIndices = &imageIndex;

    VkResult result = vkQueuePresentKHR(vulkanDevice->getPresentQueue(), &presentInfo);

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || framebufferResized) {
        AWOW_DEBUG_LOG(VULKAN_RESOURCES, "Present triggered swapchain recreate");
        framebufferResized = false;
        recreateSwapchain();
    } else if (result == VK_ERROR_DEVICE_LOST) {
        handleDeviceLost("present");
    } else if (result != VK_SUCCESS) {
        AWOW_LOG_ERROR("Vulkan", "Failed to present, result=" + std::to_string(static_cast<int>(result)));
    }

    currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
    perf::frameEnd();
}

void VulkanRenderer::drawFrame() {
    ensureSceneResources();
    const MapVisualizer* map = getMapVisualizer();
    const bool filming = map && map->filmSize();
    if (!filming) film_.reset();
    imguiManager->drawFontsFor(filming ? planner::PlanView::filmScale(static_cast<float>(map->filmSize()->height)) : 1.0f);
    auto frame = beginFrame();
    if (!frame.success) {
        // A film goes on while the window is minimised
        if (filming && !deviceLost) {
            imguiManager->newFrame();
            drawFilm();
            ImGui::EndFrame();
        }
        return;
    }

    imguiManager->newFrame();
    if (filming) drawFilm();

    // recordCommandBuffer handles full render pass (begin, 3D + ImGui render, end)
    if (!recordCommandBuffer(frame.commandBuffer, frame.imageIndex)) {
        AWOW_LOG_ERROR("Vulkan", "Failed to record command buffer in drawFrame");
        submitMinimalFrame(frame.commandBuffer, frame.imageIndex);
        return;
    }

    submitAndPresent(frame.commandBuffer, frame.imageIndex);
}

bool VulkanRenderer::drawFrameWithEncounterSelector(UIEncounterSelector* selector) {
    auto frame = beginFrame();
    if (!frame.success) return false;

    imguiManager->newFrame(false);
    bool selectionMade = false;
    {
        FRAME_PROFILE_SCOPE("Encounter list");
        selectionMade = selector->render();
    }

    constexpr VkClearColorValue darkGray = {{0.1f, 0.1f, 0.1f, 1.0f}};
    if (!beginRenderPass(frame.commandBuffer, frame.imageIndex, darkGray)) {
        submitMinimalFrame(frame.commandBuffer, frame.imageIndex);
        return false;
    }

    imguiManager->render(frame.commandBuffer);
    endRenderPassAndSubmit(frame.commandBuffer, frame.imageIndex);

    return selectionMade;
}

bool VulkanRenderer::drawFrameWithLandingPage(UILandingPage* landingPage) {
    auto frame = beginFrame();
    if (!frame.success) return false;

    imguiManager->newFrame(false);
    bool selectionMade = false;
    {
        FRAME_PROFILE_SCOPE("Home page");
        selectionMade = landingPage->render();
    }

    if (!beginRenderPass(frame.commandBuffer, frame.imageIndex, pageClearColour())) {
        submitMinimalFrame(frame.commandBuffer, frame.imageIndex);
        return false;
    }

    imguiManager->render(frame.commandBuffer);
    endRenderPassAndSubmit(frame.commandBuffer, frame.imageIndex);

    return selectionMade;
}

bool VulkanRenderer::drawFrameWithFightSelector(UIWarcraftLogsPanel* fightSelector) {
    auto frame = beginFrame();
    if (!frame.success) return false;

    imguiManager->newFrame(false);
    bool selectionMade = false;
    {
        FRAME_PROFILE_SCOPE("WarcraftLogs page");
        selectionMade = fightSelector->render();
    }

    constexpr VkClearColorValue landingBg = {{0.06f, 0.06f, 0.10f, 1.0f}};
    if (!beginRenderPass(frame.commandBuffer, frame.imageIndex, landingBg)) {
        submitMinimalFrame(frame.commandBuffer, frame.imageIndex);
        return false;
    }

    imguiManager->render(frame.commandBuffer);
    endRenderPassAndSubmit(frame.commandBuffer, frame.imageIndex);

    return selectionMade;
}

void VulkanRenderer::drawFrameWithProgress(const std::string& title, const std::string& message, float progress) {
    auto frame = beginFrame();
    if (!frame.success) return;

    imguiManager->newFrame(false);
    FRAME_PROFILE_SCOPE("Loading screen");
    awlui::LoadingPanel(title.empty() ? L("common.loading") : title.c_str(),
                        message.empty() ? L("loading.wait") : message.c_str(), progress);

    if (!beginRenderPass(frame.commandBuffer, frame.imageIndex, pageClearColour())) {
        submitMinimalFrame(frame.commandBuffer, frame.imageIndex);
        return;
    }

    imguiManager->render(frame.commandBuffer);
    endRenderPassAndSubmit(frame.commandBuffer, frame.imageIndex);
}

void VulkanRenderer::drawFrameWithImGuiCallback(std::function<void()> renderCallback, const BeforeUi& before) {
    auto frame = beginFrame();
    if (!frame.success) return;

    imguiManager->newFrame(false);
    {
        FRAME_PROFILE_SCOPE("Dialog");
        renderCallback();
    }

    constexpr VkClearColorValue landingBg = {{0.06f, 0.06f, 0.10f, 1.0f}};
    if (!beginRenderPass(frame.commandBuffer, frame.imageIndex, landingBg, before)) {
        submitMinimalFrame(frame.commandBuffer, frame.imageIndex);
        return;
    }

    imguiManager->render(frame.commandBuffer);
    endRenderPassAndSubmit(frame.commandBuffer, frame.imageIndex);
}


void VulkanRenderer::markGpu(VkCommandBuffer cmd, GpuMark mark) {
    static_assert(MAX_FRAMES_IN_FLIGHT == 2, "gpuSlotStarted_ and gpuSlotPending_ hold one entry per frame slot");
    const size_t slot = currentFrame;
    if (mark == GpuMark::Start) {
        gpuSlotStarted_[slot] = false;
        if (!perf::enabled()) return;
        if (gpuTimestampSupport_ < 0) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(vulkanDevice->getPhysicalDevice(), &properties);
            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(vulkanDevice->getPhysicalDevice(), &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(vulkanDevice->getPhysicalDevice(), &familyCount, families.data());
            const auto& graphics = vulkanDevice->getQueueFamilies().graphicsFamily;
            const uint32_t bits = graphics && *graphics < familyCount ? families[*graphics].timestampValidBits : 0;
            gpuTimestampSupport_ = (bits > 0 && properties.limits.timestampPeriod > 0.0f) ? 1 : 0;
            gpuTickNs_ = properties.limits.timestampPeriod;
            gpuTickMask_ = bits >= 64 ? ~0ull : ((1ull << bits) - 1);
        }
        if (gpuTimestampSupport_ != 1) return;
        if (gpuTimestamps_ == VK_NULL_HANDLE) {
            VkQueryPoolCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = 3 * MAX_FRAMES_IN_FLIGHT;
            if (vkCreateQueryPool(vulkanDevice->getLogicalDevice(), &info, nullptr, &gpuTimestamps_) != VK_SUCCESS) {
                gpuTimestamps_ = VK_NULL_HANDLE;
                gpuTimestampSupport_ = 0;
                return;
            }
        }
        const uint32_t base = static_cast<uint32_t>(slot * 3);
        vkCmdResetQueryPool(cmd, gpuTimestamps_, base, 3);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, gpuTimestamps_, base);
        gpuSlotStarted_[slot] = true;
        return;
    }
    // Only a frame whose start was marked: its queries were reset in this buffer
    if (!gpuSlotStarted_[slot]) return;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpuTimestamps_,
                        static_cast<uint32_t>(slot * 3 + static_cast<int>(mark)));
    if (mark == GpuMark::End) gpuSlotPending_[slot] = true;
}

void VulkanRenderer::readGpuTimes(size_t frame) {
    if (!gpuSlotPending_[frame] || gpuTimestamps_ == VK_NULL_HANDLE) return;
    gpuSlotPending_[frame] = false;
    // Value then availability, for start, scene done and end
    uint64_t data[6] = {};
    const VkResult result = vkGetQueryPoolResults(
        vulkanDevice->getLogicalDevice(), gpuTimestamps_, static_cast<uint32_t>(frame * 3), 3, sizeof(data), data,
        2 * sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (result != VK_SUCCESS && result != VK_NOT_READY) return;
    if (!data[1] || !data[5]) return;
    const auto ms = [this](uint64_t from, uint64_t to) {
        return static_cast<double>((to - from) & gpuTickMask_) * gpuTickNs_ / 1.0e6;
    };
    perf::gpuFrame(ms(data[0], data[4]), data[3] ? ms(data[0], data[2]) : -1.0);
}

#include "Vulkan/Rendering/VulkanRenderer.h"
#include "Core/ErrorLogger.h"
#include "Core/FrameProfilerPanel.h"
#include <GLFW/glfw3.h>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

VulkanRenderer::VulkanRenderer()
    : window(nullptr)
    , currentFrame(0)
    , framebufferResized(false)
    , renderPass(VK_NULL_HANDLE)
    , vulkanInstance(std::make_unique<VulkanInstance>())
    , vulkanDevice(std::make_unique<VulkanDevice>())
    , vulkanSwapchain(std::make_unique<VulkanSwapchain>())
    , vulkanCommands(std::make_unique<VulkanCommands>())
    , vulkanSync(std::make_unique<VulkanSync>())
    , vulkanDepthBuffer(std::make_unique<VulkanDepthBuffer>())
    , imguiManager(std::make_unique<ImGuiManager>())
{
}

VulkanRenderer::~VulkanRenderer() {
    cleanup();
}

bool VulkanRenderer::initialize(GLFWwindow* win) {
    this->window = win;

    // Only enable validation layers in Debug builds - they require Vulkan SDK installed
#ifdef NDEBUG
    constexpr bool enableValidation = false;
#else
    constexpr bool enableValidation = true;
#endif
    if (!vulkanInstance->initialize(win, enableValidation)) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize Vulkan instance - check GPU drivers");
        return false;
    }

    if (!vulkanDevice->initialize(vulkanInstance->getInstance(),
                                   vulkanInstance->getSurface())) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize Vulkan device - no compatible GPU found");
        return false;
    }
    logGpuMemory("device");
    perf::setGpuMemorySource([this]() { return vulkanDevice ? vulkanDevice->gpuMemoryInUse() : 0; });

    // Wait for valid window size before creating swapchain (e.g., window minimized at startup)
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    while (width == 0 || height == 0) {
        glfwGetFramebufferSize(window, &width, &height);
        glfwWaitEvents();
    }

    if (!vulkanSwapchain->initialize(vulkanDevice->getPhysicalDevice(),
                                      vulkanDevice->getLogicalDevice(),
                                      vulkanInstance->getSurface(),
                                      window)) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize Vulkan swapchain");
        return false;
    }
    logGpuMemory("swapchain");

    // The depth buffer waits for the first replay (createScenePasses)
    if (!createRenderPass()) {
        AWOW_LOG_ERROR("VULKAN", "Failed to create render pass");
        return false;
    }

    if (!createFramebuffers()) {
        AWOW_LOG_ERROR("VULKAN", "Failed to create framebuffers");
        return false;
    }
    logGpuMemory("render pass and framebuffers");

    auto queueFamilies = vulkanDevice->getQueueFamilies();
    if (!vulkanCommands->initialize(vulkanDevice->getLogicalDevice(),
                                     queueFamilies.graphicsFamily.value(),
                                     MAX_FRAMES_IN_FLIGHT)) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize Vulkan command buffers");
        return false;
    }

    if (!vulkanSync->initialize(vulkanDevice->getLogicalDevice(),
                                 MAX_FRAMES_IN_FLIGHT)) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize Vulkan sync objects");
        return false;
    }
    logGpuMemory("commands and sync");

    vulkanSync->initializeImageTracking(vulkanSwapchain->getImageCount());

    const VkFormat swapchainFormat = vulkanSwapchain->getImageFormat();
    imguiManager->setSrgbTarget((swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB));

    if (!imguiManager->initialize(window,
                                   vulkanInstance->getInstance(),
                                   vulkanDevice->getPhysicalDevice(),
                                   vulkanDevice->getLogicalDevice(),
                                   queueFamilies.graphicsFamily.value(),
                                   vulkanDevice->getGraphicsQueue(),
                                   renderPass,
                                   vulkanSwapchain->getMinImageCount(),
                                   static_cast<uint32_t>(vulkanSwapchain->getImageCount()))) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize ImGui");
        return false;
    }
    logGpuMemory("ImGui and fonts");

    // The 3D renderer and spell icons wait for the first replay
    // (ensureSceneResources)

    AWOW_LOG_INFO("VULKAN", "Vulkan renderer initialized successfully");
    return true;
}

void VulkanRenderer::ensureSceneResources() {
    if (sceneResourcesReady_ || !imguiManager) return;
    // Once, whatever happens: a failure is logged, not retried every frame
    sceneResourcesReady_ = true;

    if (!createScenePasses()) {
        AWOW_LOG_ERROR("VULKAN", "Failed to create the depth buffer and 3D render passes");
        return;
    }
    logGpuMemory("depth buffer");

    if (!imguiManager->initialize3DRendering(vulkanDevice->getLogicalDevice(),
                                             vulkanDevice->getPhysicalDevice(),
                                             scenePass_,
                                             vulkanDevice->getGraphicsQueue(),
                                             vulkanCommands->getCommandPool(), hasSrgbSurface())) {
        AWOW_LOG_ERROR("VULKAN", "Failed to initialize 3D rendering pipeline");
    }
    logGpuMemory("3D map renderer");

    if (!imguiManager->initializeSpellIcons(vulkanDevice->getLogicalDevice(),
                                            vulkanDevice->getPhysicalDevice(),
                                            vulkanDevice->getGraphicsQueue(),
                                            vulkanCommands->getCommandPool())) {
        AWOW_LOG_WARNING("TEXTURE", "Spell icons not found - icons will show as gray placeholders. Installed copies get them through the updater; source builds can run tools/fetch-assets.py");
        // Spell icons are optional
    }
    logGpuMemory("spell icons");
}

void VulkanRenderer::logGpuMemory(const char* label) {
#ifndef NDEBUG
    if (!vulkanDevice) return;
    const uint64_t now = vulkanDevice->gpuMemoryInUse();
    if (now == 0) return;
    const double mb = 1024.0 * 1024.0;
    char line[160];
    std::snprintf(line, sizeof(line), "GPU memory after %s: %.1f MB (%+.1f MB)", label, now / mb,
                  (static_cast<double>(now) - static_cast<double>(lastGpuMemory_)) / mb);
    AWOW_LOG_INFO("VULKAN", line);
    lastGpuMemory_ = now;
#else
    (void)label;
#endif
}

namespace {

VkRenderPass makeRenderPass(VkDevice device, const std::vector<VkAttachmentDescription>& attachments,
                            const VkSubpassDescription& subpass, const VkSubpassDependency& dependency) {
    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;

    VkRenderPass pass = VK_NULL_HANDLE;
    VkResult result = vkCreateRenderPass(device, &renderPassInfo, nullptr, &pass);
    if (result != VK_SUCCESS) {
        AWOW_LOG_ERROR("VULKAN", "vkCreateRenderPass failed with VkResult: " + std::to_string(static_cast<int>(result)));
        return VK_NULL_HANDLE;
    }
    return pass;
}

// The UI pass and the overlay pass must match here too to stay compatible.
// The source covers a scene pass drawn just before.
VkSubpassDependency colourOnlyDependency() {
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    return dependency;
}

VkAttachmentDescription colourAttachment(VkFormat format, VkAttachmentLoadOp load,
                                         VkImageLayout initial, VkImageLayout final) {
    VkAttachmentDescription colour{};
    colour.format = format;
    colour.samples = VK_SAMPLE_COUNT_1_BIT;
    colour.loadOp = load;
    colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colour.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colour.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colour.initialLayout = initial;
    colour.finalLayout = final;
    return colour;
}

}  // namespace

bool VulkanRenderer::createRenderPass() {
    // The pass every screen draws ImGui in. The overlay pass of a 3D frame
    // differs only in loading what the scene drew, which keeps the two
    // compatible: ImGui's one pipeline and these framebuffers work in both.
    VkAttachmentReference colourRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colourRef;

    const VkFormat format = vulkanSwapchain->getImageFormat();
    renderPass = makeRenderPass(vulkanDevice->getLogicalDevice(),
                                {colourAttachment(format, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)},
                                subpass, colourOnlyDependency());
    return renderPass != VK_NULL_HANDLE;
}

bool VulkanRenderer::createScenePasses() {
    VkDevice device = vulkanDevice->getLogicalDevice();
    auto extent = vulkanSwapchain->getExtent();
    if (!vulkanDepthBuffer->initialize(vulkanDevice->getPhysicalDevice(), device,
                                        extent.width, extent.height)) {
        return false;
    }
    depthReady_ = true;

    const VkFormat format = vulkanSwapchain->getImageFormat();
    VkAttachmentReference colourRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

    // The scene: colour and depth cleared, colour kept for the overlay
    VkAttachmentDescription depth{};
    depth.format = vulkanDepthBuffer->getFormat();
    depth.samples = VK_SAMPLE_COUNT_1_BIT;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription sceneSubpass{};
    sceneSubpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sceneSubpass.colorAttachmentCount = 1;
    sceneSubpass.pColorAttachments = &colourRef;
    sceneSubpass.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency sceneDependency{};
    sceneDependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    sceneDependency.dstSubpass = 0;
    sceneDependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    sceneDependency.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    sceneDependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    sceneDependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    scenePass_ = makeRenderPass(device,
                                {colourAttachment(format, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
                                 depth},
                                sceneSubpass, sceneDependency);
    if (scenePass_ == VK_NULL_HANDLE) return false;

    // ImGui over the scene, ending ready to present
    VkSubpassDescription overlaySubpass{};
    overlaySubpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    overlaySubpass.colorAttachmentCount = 1;
    overlaySubpass.pColorAttachments = &colourRef;

    overlayPass_ = makeRenderPass(device,
                                  {colourAttachment(format, VK_ATTACHMENT_LOAD_OP_LOAD,
                                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)},
                                  overlaySubpass, colourOnlyDependency());
    if (overlayPass_ == VK_NULL_HANDLE) return false;
    filmPass_ = makeRenderPass(device,
                               {colourAttachment(format, VK_ATTACHMENT_LOAD_OP_LOAD,
                                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)},
                               overlaySubpass, colourOnlyDependency());

    return createSceneFramebuffers();
}

namespace {

bool makeFramebuffers(VkDevice device, VkRenderPass pass, const std::vector<VkImageView>& colourViews,
                      VkImageView depthView, VkExtent2D extent, std::vector<VkFramebuffer>& out) {
    out.resize(colourViews.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < colourViews.size(); i++) {
        std::array<VkImageView, 2> attachments = {colourViews[i], depthView};

        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = pass;
        framebufferInfo.attachmentCount = depthView != VK_NULL_HANDLE ? 2u : 1u;
        framebufferInfo.pAttachments = attachments.data();
        framebufferInfo.width = extent.width;
        framebufferInfo.height = extent.height;
        framebufferInfo.layers = 1;

        VkResult result = vkCreateFramebuffer(device, &framebufferInfo, nullptr, &out[i]);
        if (result != VK_SUCCESS) {
            AWOW_LOG_ERROR("VULKAN", "vkCreateFramebuffer[" + std::to_string(i) + "] failed with VkResult: " + std::to_string(static_cast<int>(result)));
            return false;
        }
    }
    return true;
}

}  // namespace

bool VulkanRenderer::createFramebuffers() {
    return makeFramebuffers(vulkanDevice->getLogicalDevice(), renderPass, vulkanSwapchain->getImageViews(),
                            VK_NULL_HANDLE, vulkanSwapchain->getExtent(), swapchainFramebuffers);
}

bool VulkanRenderer::createSceneFramebuffers() {
    return makeFramebuffers(vulkanDevice->getLogicalDevice(), scenePass_, vulkanSwapchain->getImageViews(),
                            vulkanDepthBuffer->getImageView(), vulkanSwapchain->getExtent(), sceneFramebuffers_);
}

VkRenderPass VulkanRenderer::getSceneRenderPass() {
    ensureSceneResources();
    return scenePass_;
}

VkDevice VulkanRenderer::getDevice() const {
    return vulkanDevice ? vulkanDevice->getLogicalDevice() : VK_NULL_HANDLE;
}

VkPhysicalDevice VulkanRenderer::getPhysicalDevice() const {
    return vulkanDevice ? vulkanDevice->getPhysicalDevice() : VK_NULL_HANDLE;
}

VkQueue VulkanRenderer::getGraphicsQueue() const {
    return vulkanDevice ? vulkanDevice->getGraphicsQueue() : VK_NULL_HANDLE;
}

VkCommandPool VulkanRenderer::getCommandPool() const {
    return vulkanCommands ? vulkanCommands->getCommandPool() : VK_NULL_HANDLE;
}

SpellIconLoader* VulkanRenderer::getSpellIconLoader() {
    // Anything that asks for spell icons is about to draw them
    ensureSceneResources();
    return imguiManager ? imguiManager->getSpellIconLoader() : nullptr;
}

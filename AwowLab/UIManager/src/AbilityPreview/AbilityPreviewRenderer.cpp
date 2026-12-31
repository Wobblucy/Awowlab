#include "AbilityPreview/AbilityPreviewRenderer.h"
#include "Core/ErrorLogger.h"
#include "Vulkan/Buffers/VulkanBufferUtils.h"
#include <imgui_impl_vulkan.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace ability_preview {

namespace {

// Drawn in stored colours; the UI may read the same pixels as sRGB
constexpr VkFormat kColour = VK_FORMAT_R8G8B8A8_UNORM;
constexpr uint32_t kTextureSetsPerPool = 256;
constexpr uint32_t kStageVertices = 24;

enum Kind { kMesh, kParticle, kStage };
constexpr const char* kShaderFiles[] = {
    "shaders/preview_mesh_vert.spv", "shaders/preview_mesh_frag.spv", "shaders/preview_particle_vert.spv",
    "shaders/preview_particle_frag.spv", "shaders/preview_stage_vert.spv", "shaders/preview_stage_frag.spv"};

// Batch::flags the pipeline depends on
constexpr uint32_t kUnlit = 0x1, kTwoSided = 0x4, kNoDepthTest = 0x8, kNoDepthWrite = 0x10;

struct FrameData {
    Mat4 view, projection;
    std::array<float, 4> floorArea;
};

// As in preview_mesh.vert, std430
struct DrawData {
    Mat4 root;
    std::array<float, 4> colour;
    float uvScale[3][4];
    float uvShift[3][4];
    int32_t uvSet[4];
    int32_t material[4];
};
static_assert(sizeof(DrawData) == 208);

VkFormat vulkanFormat(TextureFormat format) {
    switch (format) {
        case TextureFormat::Bc1: return VK_FORMAT_BC1_RGB_UNORM_BLOCK;
        case TextureFormat::Bc1Alpha: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case TextureFormat::Bc2: return VK_FORMAT_BC2_UNORM_BLOCK;
        case TextureFormat::Bc3: return VK_FORMAT_BC3_UNORM_BLOCK;
        default: return VK_FORMAT_R8G8B8A8_UNORM;
    }
}

void blendFactors(uint32_t blend, VkPipelineColorBlendAttachmentState& state) {
    state.blendEnable = blend >= 2;
    switch (blend) {
        case 3:
            state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            break;
        case 4:
            state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            break;
        case 5:
            state.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
            state.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            break;
        case 6:
            state.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
            state.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
            break;
        case 7:
            state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            break;
        default:
            state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            break;
    }
    // Only colour is kept: the picture itself is solid
    state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    state.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
}

VkShaderModule loadShader(VkDevice device, const char* path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (bytes.empty() || bytes.size() % 4 != 0) {
        AWOW_LOG_ERROR("PREVIEW", std::string("Missing or damaged shader: ") + path);
        return VK_NULL_HANDLE;
    }
    std::vector<uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes.size();
    info.pCode = words.data();
    VkShaderModule module = VK_NULL_HANDLE;
    return vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS ? module : VK_NULL_HANDLE;
}

uint64_t keyOf(const Model& model, uint16_t index) {
    if (index >= model.textures.size()) return 0;
    const ModelTexture& t = model.textures[index];
    return uint64_t{t.id} * 4 + (t.repeatU ? 1 : 0) + (t.repeatV ? 2 : 0);
}

}  // namespace

bool AbilityPreviewRenderer::initialize(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue,
                                        VkCommandPool commandPool, bool srgbTarget) {
    return setUp(physicalDevice, device, queue, commandPool, srgbTarget, VK_NULL_HANDLE);
}

bool AbilityPreviewRenderer::initializeInto(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue,
                                            VkCommandPool commandPool, bool srgbTarget, VkRenderPass pass) {
    return pass != VK_NULL_HANDLE && setUp(physicalDevice, device, queue, commandPool, srgbTarget, pass);
}

bool AbilityPreviewRenderer::setUp(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue,
                                   VkCommandPool commandPool, bool srgbTarget, VkRenderPass pass) {
    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(physicalDevice, &features);
    if (!features.textureCompressionBC) {
        AWOW_LOG_ERROR("PREVIEW", "This graphics card has no BC texture support");
        return false;
    }
    physicalDevice_ = physicalDevice;
    device_ = device;
    queue_ = queue;
    commandPool_ = commandPool;
    srgbTarget_ = srgbTarget;
    pass_ = pass;
    ownsPass_ = pass == VK_NULL_HANDLE;
    linearOut_ = !ownsPass_ && srgbTarget;

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &properties);
    const VkSampleCountFlags counts =
        properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts;
    samples_ = ownsPass_ && (counts & VK_SAMPLE_COUNT_4_BIT) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    // Every card has one of the two
    VkFormatProperties depth{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D32_SFLOAT, &depth);
    depthFormat_ = (depth.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
        ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_X8_D24_UNORM_PACK32;

    bool ok = (!ownsPass_ || createPass()) && createLayouts();
    for (size_t i = 0; ok && i < shaders_.size(); ++i) ok = (shaders_[i] = loadShader(device_, kShaderFiles[i])) != VK_NULL_HANDLE;
    ok = ok && uploadTextures({}, {0});
    if (!ok) {
        AWOW_LOG_ERROR("PREVIEW", "The boss preview's renderer could not be set up");
        cleanup();
    }
    return ok;
}

bool AbilityPreviewRenderer::createPass() {
    const bool resolves = samples_ != VK_SAMPLE_COUNT_1_BIT;
    VkAttachmentDescription attachments[3]{};
    attachments[0].format = kColour;
    attachments[0].samples = samples_;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = resolves ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].finalLayout =
        resolves ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    attachments[1] = attachments[0];
    attachments[1].format = depthFormat_;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[2] = attachments[0];
    attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    const VkAttachmentReference colour{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference resolve{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colour;
    subpass.pDepthStencilAttachment = &depth;
    subpass.pResolveAttachments = resolves ? &resolve : nullptr;

    // One picture for every frame: wait for the last frame's use of it before
    // drawing, and finish drawing before the UI reads it
    VkSubpassDependency dependencies[2]{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = resolves ? 3 : 2;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    return vkCreateRenderPass(device_, &info, nullptr, &pass_) == VK_SUCCESS;
}

bool AbilityPreviewRenderer::createLayouts() {
    const VkShaderStageFlags both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkDescriptorSetLayoutBinding frame[3] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, both, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}};
    const VkDescriptorSetLayoutBinding textures{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3,
                                                VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = 3;
    layout.pBindings = frame;
    if (vkCreateDescriptorSetLayout(device_, &layout, nullptr, &frameLayout_) != VK_SUCCESS) return false;
    layout.bindingCount = 1;
    layout.pBindings = &textures;
    if (vkCreateDescriptorSetLayout(device_, &layout, nullptr, &textureLayout_) != VK_SUCCESS) return false;

    const VkDescriptorSetLayout sets[2] = {frameLayout_, textureLayout_};
    const VkPushConstantRange push{both, 0, 4 * sizeof(int32_t)};
    VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipelineLayout.setLayoutCount = 2;
    pipelineLayout.pSetLayouts = sets;
    pipelineLayout.pushConstantRangeCount = 1;
    pipelineLayout.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device_, &pipelineLayout, nullptr, &pipelineLayout_) != VK_SUCCESS) return false;

    const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSlots},
                                           {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kSlots}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = kSlots;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(device_, &pool, nullptr, &framePool_) != VK_SUCCESS) return false;
    for (Slot& slot : slots_) {
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        info.descriptorPool = framePool_;
        info.descriptorSetCount = 1;
        info.pSetLayouts = &frameLayout_;
        if (vkAllocateDescriptorSets(device_, &info, &slot.set) != VK_SUCCESS) return false;
    }

    for (uint32_t i = 0; i < samplers_.size(); ++i) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = (i & 1) ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = (i & 2) ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(device_, &info, nullptr, &samplers_[i]) != VK_SUCCESS) return false;
    }
    return true;
}

VkPipeline AbilityPreviewRenderer::pipeline(int kind, uint32_t blend, uint32_t flags) {
    flags &= kTwoSided | kNoDepthTest | kNoDepthWrite;
    const uint32_t key = static_cast<uint32_t>(kind) | blend << 4 | flags << 8;
    const auto known = pipelines_.find(key);
    if (known != pipelines_.end()) return known->second;

    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[i].module = shaders_[kind * 2 + i];
        stages[i].pName = "main";
    }

    static constexpr VkVertexInputAttributeDescription mesh[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(EffectVertex, position)},
        {1, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(EffectVertex, weights)},
        {2, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(EffectVertex, bones)},
        {3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(EffectVertex, normal)},
        {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(EffectVertex, uv)}};
    static constexpr VkVertexInputAttributeDescription particle[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleVertex, position)},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleVertex, uv)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleVertex, uvThird)},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleVertex, colour)}};
    const VkVertexInputBindingDescription binding{
        0, static_cast<uint32_t>(kind == kMesh ? sizeof(EffectVertex) : sizeof(ParticleVertex)), VK_VERTEX_INPUT_RATE_VERTEX};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (kind != kStage) {
        input.vertexBindingDescriptionCount = 1;
        input.pVertexBindingDescriptions = &binding;
        input.vertexAttributeDescriptionCount =
            static_cast<uint32_t>(kind == kMesh ? std::size(mesh) : std::size(particle));
        input.pVertexAttributeDescriptions = kind == kMesh ? mesh : particle;
    }

    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = kind == kMesh && !(flags & kTwoSided) ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = samples_;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = !(flags & kNoDepthTest);
    depth.depthWriteEnable = depth.depthTestEnable && !(flags & kNoDepthWrite);
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState attachment{};
    blendFactors(blend, attachment);
    VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blending.attachmentCount = 1;
    blending.pAttachments = &attachment;
    constexpr VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blending;
    info.pDynamicState = &dynamic;
    info.layout = pipelineLayout_;
    info.renderPass = pass_;
    VkPipeline made = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &made) != VK_SUCCESS) {
        AWOW_LOG_ERROR("PREVIEW", "Failed to create a pipeline, key=" + std::to_string(key));
        made = VK_NULL_HANDLE;
    }
    pipelines_[key] = made;   // null when it failed, so it is tried once
    return made;
}

// --- Memory -----------------------------------------------------------------------

bool AbilityPreviewRenderer::createImage(uint32_t width, uint32_t height, uint32_t mips, VkFormat format,
                                         VkSampleCountFlagBits samples, VkImageUsageFlags usage,
                                         VkImageCreateFlags flags, VkImageAspectFlags aspect, Image& out) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.flags = flags;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = mips;
    info.arrayLayers = 1;
    info.samples = samples;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    if (vkCreateImage(device_, &info, nullptr, &out.image) != VK_SUCCESS) {
        out.image = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements needs{};
    vkGetImageMemoryRequirements(device_, out.image, &needs);
    const auto type = vulkan_buffers::findMemoryType(physicalDevice_, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = needs.size;
    memory.memoryTypeIndex = type.value_or(0);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {aspect, 0, mips, 0, 1};
    if (!type || vkAllocateMemory(device_, &memory, nullptr, &out.memory) != VK_SUCCESS) {
        out.memory = VK_NULL_HANDLE;
        destroy(out);
        return false;
    }
    vkBindImageMemory(device_, out.image, out.memory, 0);
    view.image = out.image;
    if (vkCreateImageView(device_, &view, nullptr, &out.view) != VK_SUCCESS) {
        out.view = VK_NULL_HANDLE;
        destroy(out);
        return false;
    }
    return true;
}

void AbilityPreviewRenderer::destroy(Image& image) {
    if (image.view != VK_NULL_HANDLE) vkDestroyImageView(device_, image.view, nullptr);
    if (image.image != VK_NULL_HANDLE) vkDestroyImage(device_, image.image, nullptr);
    if (image.memory != VK_NULL_HANDLE) vkFreeMemory(device_, image.memory, nullptr);
    image = {};
}

void AbilityPreviewRenderer::destroy(Buffer& buffer) {
    // Freeing the memory unmaps it
    vulkan_buffers::destroyBuffer(device_, buffer.buffer, buffer.memory);
    buffer = {};
}

void AbilityPreviewRenderer::destroy(Target& target) {
    if (target.descriptor != VK_NULL_HANDLE && ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData) {
        ImGui_ImplVulkan_RemoveTexture(target.descriptor);
    }
    if (target.framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, target.framebuffer, nullptr);
    if (target.shown != VK_NULL_HANDLE) vkDestroyImageView(device_, target.shown, nullptr);
    destroy(target.colour);
    destroy(target.depth);
    destroy(target.resolved);
    target = {};
}

// Room for `size` bytes, always mapped. The slot's last use has finished.
bool AbilityPreviewRenderer::reserve(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (buffer.size >= size) return true;
    destroy(buffer);
    size += size / 2;   // so a growing scene doesn't do this every frame
    if (!vulkan_buffers::createBuffer(device_, physicalDevice_, size, usage,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                      buffer.buffer, buffer.memory)) {
        return false;
    }
    if (vkMapMemory(device_, buffer.memory, 0, size, 0, &buffer.mapped) != VK_SUCCESS) {
        destroy(buffer);
        return false;
    }
    buffer.size = size;
    return true;
}

bool AbilityPreviewRenderer::createTarget(uint32_t width, uint32_t height, Target& out) {
    const bool resolves = samples_ != VK_SAMPLE_COUNT_1_BIT;
    const VkImageUsageFlags shown = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    bool ok = createImage(width, height, 1, kColour, VK_SAMPLE_COUNT_1_BIT, shown, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, out.resolved) &&
              createImage(width, height, 1, depthFormat_, samples_,
                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, 0,
                          VK_IMAGE_ASPECT_DEPTH_BIT, out.depth);
    if (ok && resolves) {
        ok = createImage(width, height, 1, kColour, samples_,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, 0,
                         VK_IMAGE_ASPECT_COLOR_BIT, out.colour);
    }
    if (ok) {
        const VkImageView views[3] = {resolves ? out.colour.view : out.resolved.view, out.depth.view, out.resolved.view};
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = pass_;
        info.attachmentCount = resolves ? 3 : 2;
        info.pAttachments = views;
        info.width = width;
        info.height = height;
        info.layers = 1;
        ok = vkCreateFramebuffer(device_, &info, nullptr, &out.framebuffer) == VK_SUCCESS;
    }
    if (ok) {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = out.resolved.image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        // The window's surface turns linear light into sRGB, so read as sRGB there
        info.format = srgbTarget_ ? VK_FORMAT_R8G8B8A8_SRGB : kColour;
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        ok = vkCreateImageView(device_, &info, nullptr, &out.shown) == VK_SUCCESS;
    }
    if (!ok) {
        destroy(out);
        return false;
    }
    out.descriptor = ImGui_ImplVulkan_AddTexture(samplers_[0], out.shown, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    out.width = width;
    out.height = height;
    return true;
}

void AbilityPreviewRenderer::resize(uint32_t width, uint32_t height) {
    if (device_ == VK_NULL_HANDLE || width == 0 || height == 0) return;
    if (target_.width == width && target_.height == height) return;
    Target made;
    if (!createTarget(width, height, made)) {
        AWOW_LOG_ERROR("PREVIEW", "No memory for a " + std::to_string(width) + "x" + std::to_string(height) + " picture");
        return;
    }
    // Frames in flight may still show the old one
    if (target_.width != 0) {
        target_.framesLeft = kSlots + 1;
        retired_.push_back(target_);
    }
    target_ = made;
}

ImTextureID AbilityPreviewRenderer::image() const { return (ImTextureID)target_.descriptor; }

// --- Models and textures ------------------------------------------------------------

// Id 0 is a white pixel, for models that name no texture
bool AbilityPreviewRenderer::uploadTextures(const PreviewPack& pack, const std::vector<uint32_t>& ids) {
    static constexpr uint8_t whitePixel[4] = {255, 255, 255, 255};
    TextureView whiteView;
    whiteView.width = whiteView.height = 1;
    whiteView.mips = 1;
    whiteView.data = whitePixel;
    whiteView.size = sizeof(whitePixel);

    struct Upload {
        VkImage image;
        const TextureView* source;
        std::vector<VkBufferImageCopy> copies;
    };
    std::vector<Upload> uploads;
    VkDeviceSize total = 0;
    bool complete = true;
    for (const uint32_t id : ids) {
        const TextureView* view = id == 0 ? &whiteView : pack.texture(id);
        if (!view) {
            complete = false;
            continue;
        }
        Image image;
        if (!createImage(view->width, view->height, view->mips, vulkanFormat(view->format), VK_SAMPLE_COUNT_1_BIT,
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT, image)) {
            complete = false;
            continue;
        }
        Upload upload{image.image, view, {}};
        for (uint32_t mip = 0; mip < view->mips; ++mip) {
            VkBufferImageCopy copy{};
            copy.bufferOffset = total;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
            copy.imageExtent = {std::max(1u, uint32_t{view->width} >> mip), std::max(1u, uint32_t{view->height} >> mip), 1};
            upload.copies.push_back(copy);
            total += (mipBytes(view->format, view->width, view->height, mip) + 15) & ~size_t{15};
        }
        textureBytes_ += view->size;
        uploads.push_back(std::move(upload));
        if (id == 0) white_ = image;
        else textures_[id] = image;
    }
    if (uploads.empty()) return complete;

    Buffer staging;
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = commandPool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    bool ok = reserve(staging, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
              vkAllocateCommandBuffers(device_, &allocate, &cmd) == VK_SUCCESS;
    if (ok) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &begin);
        for (const Upload& upload : uploads) {
            const uint8_t* from = upload.source->data;
            for (uint32_t mip = 0; mip < upload.source->mips; ++mip) {
                const size_t bytes = mipBytes(upload.source->format, upload.source->width, upload.source->height, mip);
                std::memcpy(static_cast<uint8_t*>(staging.mapped) + upload.copies[mip].bufferOffset, from, bytes);
                from += bytes;
            }
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = upload.image;
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &barrier);
            vkCmdCopyBufferToImage(cmd, staging.buffer, upload.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   static_cast<uint32_t>(upload.copies.size()), upload.copies.data());
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                                 0, nullptr, 1, &barrier);
        }
        vkEndCommandBuffer(cmd);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        ok = vkQueueSubmit(queue_, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(queue_) == VK_SUCCESS;
    }
    if (cmd != VK_NULL_HANDLE) vkFreeCommandBuffers(device_, commandPool_, 1, &cmd);
    destroy(staging);
    if (!ok) {
        // Never filled, so they must not be drawn with
        for (const uint32_t id : ids) {
            const auto it = textures_.find(id);
            if (it == textures_.end()) continue;
            destroy(it->second);
            textures_.erase(it);
        }
    }
    return ok && complete;
}

VkDescriptorSet AbilityPreviewRenderer::allocate(VkDescriptorSetLayout layout) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!texturePools_.empty()) {
        info.descriptorPool = texturePools_.back();
        if (vkAllocateDescriptorSets(device_, &info, &set) == VK_SUCCESS) return set;
    }
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * kTextureSetsPerPool};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = kTextureSetsPerPool;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    VkDescriptorPool made = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device_, &pool, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
    texturePools_.push_back(made);
    info.descriptorPool = made;
    return vkAllocateDescriptorSets(device_, &info, &set) == VK_SUCCESS ? set : VK_NULL_HANDLE;
}

VkDescriptorSet AbilityPreviewRenderer::writeTextures(const std::array<VkDescriptorImageInfo, 3>& images) {
    const VkDescriptorSet set = allocate(textureLayout_);
    if (set == VK_NULL_HANDLE) return set;
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 3;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = images.data();
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    return set;
}

VkDescriptorSet AbilityPreviewRenderer::textureSet(const TextureKey& key) {
    const auto known = textureSets_.find(key);
    if (known != textureSets_.end()) return known->second;
    std::array<VkDescriptorImageInfo, 3> images{};
    for (int i = 0; i < 3; ++i) {
        const auto it = textures_.find(static_cast<uint32_t>(key[i] / 4));
        images[i] = {samplers_[key[i] % 4], it == textures_.end() ? white_.view : it->second.view,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    return textureSets_[key] = writeTextures(images);
}

bool AbilityPreviewRenderer::prepare(const PreviewPack& pack, const EffectScene& scene) {
    if (device_ == VK_NULL_HANDLE) return false;
    std::vector<const Model*> wanted;
    std::vector<uint32_t> ids;
    for (const EffectScene::Instance& n : scene.instances()) {
        if (models_.contains(n.model->id) || std::ranges::find(wanted, n.model) != wanted.end()) continue;
        wanted.push_back(n.model);
        for (const ModelTexture& t : n.model->textures) {
            if (t.id != 0 && !textures_.contains(t.id) && std::ranges::find(ids, t.id) == ids.end()) ids.push_back(t.id);
        }
    }
    bool ok = uploadTextures(pack, ids);

    for (const Model* m : wanted) {
        GpuModel made;
        // A model can be particles alone
        if (m->indexCount > 0 &&
            (!vulkan_buffers::createFilledBuffer(device_, physicalDevice_, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, m->vertices,
                                                 m->vertexCount * sizeof(EffectVertex), made.vertices.buffer,
                                                 made.vertices.memory) ||
             !vulkan_buffers::createFilledBuffer(device_, physicalDevice_, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, m->indices,
                                                 m->indexCount * sizeof(uint32_t), made.indices.buffer, made.indices.memory))) {
            destroy(made.vertices);
            ok = false;
        }
        for (const Batch& b : m->batches) {
            made.batchTextures.push_back(textureSet({keyOf(*m, b.texture[0]), keyOf(*m, b.texture[1]), keyOf(*m, b.texture[2])}));
        }
        for (const Emitter& e : m->emitters) {
            TextureKey key{};
            for (size_t i = 0; i < std::min<size_t>(3, e.textures.size()); ++i) key[i] = keyOf(*m, e.textures[i]);
            made.emitterTextures.push_back(textureSet(key));
        }
        models_.emplace(m->id, std::move(made));
    }
    if (!ok) AWOW_LOG_ERROR("PREVIEW", "Some of an ability's models or textures could not be loaded");
    return ok;
}

void AbilityPreviewRenderer::freeModels() {
    for (auto& [id, model] : models_) {
        destroy(model.vertices);
        destroy(model.indices);
    }
    models_.clear();
    for (auto& [id, image] : textures_) destroy(image);
    textures_.clear();
    textureSets_.clear();
    floorSet_ = VK_NULL_HANDLE;
    for (VkDescriptorPool pool : texturePools_) vkDestroyDescriptorPool(device_, pool, nullptr);
    texturePools_.clear();
    textureBytes_ = 0;
}

void AbilityPreviewRenderer::clear() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    freeModels();
}

void AbilityPreviewRenderer::setFloor(VkImageView view, VkSampler sampler, std::array<float, 2> centre,
                                      std::array<float, 2> size) {
    floor_ = {sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    floorArea_ = view == VK_NULL_HANDLE ? std::array<float, 4>{} : std::array<float, 4>{centre[0], centre[1], size[0], size[1]};
    floorSet_ = VK_NULL_HANDLE;   // the old one goes with its pool
}

void AbilityPreviewRenderer::cleanup() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    freeModels();
    destroy(white_);
    destroy(target_);
    for (Target& t : retired_) destroy(t);
    retired_.clear();
    for (Slot& slot : slots_) {
        destroy(slot.frame);
        destroy(slot.draws);
        destroy(slot.bones);
        destroy(slot.particles);
        slot.set = VK_NULL_HANDLE;
    }
    for (auto& [key, made] : pipelines_) vkDestroyPipeline(device_, made, nullptr);
    pipelines_.clear();
    for (VkShaderModule& shader : shaders_) {
        vkDestroyShaderModule(device_, shader, nullptr);
        shader = VK_NULL_HANDLE;
    }
    for (VkSampler& sampler : samplers_) {
        vkDestroySampler(device_, sampler, nullptr);
        sampler = VK_NULL_HANDLE;
    }
    vkDestroyDescriptorPool(device_, framePool_, nullptr);
    vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, frameLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device_, textureLayout_, nullptr);
    if (ownsPass_) vkDestroyRenderPass(device_, pass_, nullptr);
    framePool_ = VK_NULL_HANDLE;
    pipelineLayout_ = VK_NULL_HANDLE;
    frameLayout_ = textureLayout_ = VK_NULL_HANDLE;
    pass_ = VK_NULL_HANDLE;
    floor_ = {};
    floorArea_ = {};
    device_ = VK_NULL_HANDLE;
}

// --- Drawing ------------------------------------------------------------------------

bool AbilityPreviewRenderer::fill(Slot& slot, const std::vector<const EffectScene*>& scenes, const Camera& camera) {
    draws_.clear();
    particleVertices_.clear();
    particleDraws_.clear();
    perScene_.clear();
    size_t boneCount = 0;
    for (const EffectScene* scene : scenes) {
        scene->draws(camera, sceneDraws_);
        scene->particles(camera, sceneVertices_, sceneParticleDraws_);
        const uint32_t vertices = static_cast<uint32_t>(particleVertices_.size());
        for (ParticleDraw& d : sceneParticleDraws_) d.firstVertex += vertices;
        perScene_.push_back({static_cast<uint32_t>(particleDraws_.size()), static_cast<uint32_t>(sceneParticleDraws_.size()),
                             static_cast<uint32_t>(draws_.size()), static_cast<uint32_t>(sceneDraws_.size())});
        draws_.insert(draws_.end(), sceneDraws_.begin(), sceneDraws_.end());
        particleVertices_.insert(particleVertices_.end(), sceneVertices_.begin(), sceneVertices_.end());
        particleDraws_.insert(particleDraws_.end(), sceneParticleDraws_.begin(), sceneParticleDraws_.end());
        for (const EffectScene::Instance& n : scene->instances()) boneCount += n.bones.size();
    }

    const VkDeviceSize drawBytes = std::max<size_t>(1, draws_.size()) * sizeof(DrawData);
    const VkDeviceSize boneBytes = std::max<size_t>(1, boneCount) * sizeof(Mat4);
    const VkDeviceSize particleBytes = particleVertices_.size() * sizeof(ParticleVertex);
    const bool ready = reserve(slot.frame, sizeof(FrameData), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) &&
                       reserve(slot.draws, drawBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
                       reserve(slot.bones, boneBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
                       (particleBytes == 0 || reserve(slot.particles, particleBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));

    if (!ready) return false;

    const FrameData frame{camera.view, camera.projection, floorArea_};
    std::memcpy(slot.frame.mapped, &frame, sizeof(frame));
    if (particleBytes) std::memcpy(slot.particles.mapped, particleVertices_.data(), particleBytes);

    std::unordered_map<const EffectScene::Instance*, int32_t> firstBone;
    int32_t at = 0;
    for (const EffectScene* scene : scenes) {
        for (const EffectScene::Instance& n : scene->instances()) {
            if (!n.visible) continue;
            std::memcpy(static_cast<Mat4*>(slot.bones.mapped) + at, n.bones.data(), n.bones.size() * sizeof(Mat4));
            firstBone[&n] = at;
            at += static_cast<int32_t>(n.bones.size());
        }
    }
    for (size_t i = 0; i < draws_.size(); ++i) {
        const auto& [instance, batch] = draws_[i];
        DrawData d{};
        d.root = instance->root;
        d.colour = EffectScene::colour(*instance, *batch);
        for (int k = 0; k < 3; ++k) {
            const std::array<float, 6> uv = EffectScene::uvTransform(*instance, batch->uvTrack[k]);
            std::copy_n(uv.data(), 4, d.uvScale[k]);
            std::copy_n(uv.data() + 4, 2, d.uvShift[k]);
            d.uvSet[k] = batch->uvSet[k];
        }
        d.uvSet[3] = batch->edgeFade;
        d.material[0] = static_cast<int32_t>(batch->combiner);
        d.material[1] = batch->blend;
        d.material[2] = (batch->flags & kUnlit) ? 0 : 1;
        d.material[3] = firstBone[instance];
        std::memcpy(static_cast<DrawData*>(slot.draws.mapped) + i, &d, sizeof(d));
    }

    const VkDescriptorBufferInfo buffers[3] = {{slot.frame.buffer, 0, VK_WHOLE_SIZE},
                                               {slot.draws.buffer, 0, VK_WHOLE_SIZE},
                                               {slot.bones.buffer, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = slot.set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &buffers[i];
    }
    vkUpdateDescriptorSets(device_, 3, writes, 0, nullptr);
    if (floorSet_ == VK_NULL_HANDLE) {
        const VkDescriptorImageInfo white{samplers_[0], white_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        floorSet_ = writeTextures({floor_.imageView == VK_NULL_HANDLE ? white : floor_, white, white});
    }
    return true;
}

void AbilityPreviewRenderer::draw(VkCommandBuffer cmd, const Slot& slot, VkExtent2D extent, bool stage) {
    const VkViewport viewport{0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    const VkRect2D area{{0, 0}, extent};
    vkCmdSetScissor(cmd, 0, 1, &area);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &slot.set, 0, nullptr);
    const auto use = [&](VkPipeline p, VkDescriptorSet textures, std::array<int32_t, 4> push) {
        if (p == VK_NULL_HANDLE || textures == VK_NULL_HANDLE) return false;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 1, 1, &textures, 0, nullptr);
        vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), push.data());
        return true;
    };
    constexpr VkDeviceSize zero = 0;

    if (stage && use(pipeline(kStage, 0, 0), floorSet_, {})) vkCmdDraw(cmd, kStageVertices, 1, 0, 0);
    const int32_t linear = linearOut_ ? 1 : 0;

    for (const SceneDraws& scene : perScene_) {
        const Model* bound = nullptr;
        for (uint32_t i = scene.firstDraw; i < scene.firstDraw + scene.draws; ++i) {
            const auto& [instance, batch] = draws_[i];
            // Faded out: what a see-through draw would add is nothing, and one that isn't see-through can't fade, so it goes at the end
            if ((batch->blend != 0 || instance->fade <= 0.0f) && EffectScene::colour(*instance, *batch)[3] < 0.003f) continue;
            const auto model = models_.find(instance->model->id);
            if (model == models_.end() || model->second.indices.buffer == VK_NULL_HANDLE) continue;
            const size_t index = static_cast<size_t>(batch - instance->model->batches.data());
            if (!use(pipeline(kMesh, batch->blend, batch->flags), model->second.batchTextures[index],
                     {static_cast<int32_t>(i), 0, 0, linear})) {
                continue;
            }
            if (bound != instance->model) {
                bound = instance->model;
                vkCmdBindVertexBuffers(cmd, 0, 1, &model->second.vertices.buffer, &zero);
                vkCmdBindIndexBuffer(cmd, model->second.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            }
            vkCmdDrawIndexed(cmd, batch->indexCount, 1, batch->firstIndex, 0, 0);
        }

        if (scene.particleDraws) vkCmdBindVertexBuffers(cmd, 0, 1, &slot.particles.buffer, &zero);
        for (uint32_t i = 0; i < scene.particleDraws; ++i) {
            const ParticleDraw& d = particleDraws_[scene.firstParticleDraw + i];
            const auto model = models_.find(d.model->id);
            if (model == models_.end()) continue;
            const size_t index = static_cast<size_t>(d.emitter - d.model->emitters.data());
            const int32_t mode = d.emitter->textures.size() < 3 ? 0 : (d.emitter->flags & 0x40000000u) ? 2 : 1;
            if (use(pipeline(kParticle, d.emitter->blend, kNoDepthWrite), model->second.emitterTextures[index],
                    {mode, d.emitter->blend, 0, linear})) {
                vkCmdDraw(cmd, d.vertexCount, 1, d.firstVertex, 0);
            }
        }
    }
}

void AbilityPreviewRenderer::record(VkCommandBuffer cmd, uint32_t slotIndex, const EffectScene& scene, const Camera& camera) {
    if (device_ == VK_NULL_HANDLE || target_.width == 0) return;
    for (Target& t : retired_) {
        if (--t.framesLeft == 0) destroy(t);
    }
    std::erase_if(retired_, [](const Target& t) { return t.width == 0; });

    Slot& slot = slots_[slotIndex % kSlots];
    const bool ready = fill(slot, {&scene}, camera);

    // Even with nothing to draw the pass runs, so the UI has a picture to read
    VkClearValue clears[3]{};
    clears[0].color = {{0.05f, 0.05f, 0.05f, 1.0f}};
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass_;
    begin.framebuffer = target_.framebuffer;
    begin.renderArea.extent = {target_.width, target_.height};
    begin.clearValueCount = 2;
    begin.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    if (ready) draw(cmd, slot, begin.renderArea.extent, true);
    vkCmdEndRenderPass(cmd);
}

void AbilityPreviewRenderer::recordInto(VkCommandBuffer cmd, uint32_t slotIndex, VkExtent2D extent,
                                        const std::vector<const EffectScene*>& scenes, const Camera& camera) {
    if (device_ == VK_NULL_HANDLE || ownsPass_ || scenes.empty()) return;
    Slot& slot = slots_[slotIndex % kSlots];
    if (fill(slot, scenes, camera)) draw(cmd, slot, extent, false);
}

}  // namespace ability_preview

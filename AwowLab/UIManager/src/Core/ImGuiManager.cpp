#include "Core/ImGuiManager.h"
#include "Core/MapVisualizer.h"
#include "Core/UnifiedSettings.h"
#include "Core/ErrorLogger.h"
#include "Core/LocalizationManager.h"
#include "Core/FrameProfiler.h"
#include "Core/FrameProfilerPanel.h"
#include "Vulkan/Textures/VulkanTextureManager.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Layout.h"
#include "../../Database/EventDatabase.h"
#include "../../Database/OutputWriter.h"
#include "AnnotationManager/include/TriggerEvaluators/TriggerEvaluatorCommon.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cstdio>
#include <set>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr const char* kRegularFontPath = "data/fonts/NotoSans-Regular.ttf";

// Fixed base size; user scaling is applied through FontGlobalScale
constexpr float kBaseFontSize = 16.0f;

// A real 36px font for headers, because SetWindowFontScale blurs
constexpr float kHeaderFontSize = 36.0f;

// Latin, Latin Extended and Cyrillic cover the European client locales
constexpr ImWchar kLatinCyrillicRanges[] = {
    0x0020, 0x00FF,  // Basic Latin + Latin-1 Supplement (Western European languages)
    0x0100, 0x017F,  // Latin Extended-A (Polish, Czech, Hungarian, etc.)
    0x0180, 0x024F,  // Latin Extended-B
    0x0400, 0x04FF,  // Cyrillic (Russian, Ukrainian, etc.)
    0x2000, 0x206F,  // General Punctuation (includes bullet, em dash, etc.)
    0
};

// CJK fonts, bundled first and then the Windows system font
constexpr const char* kChineseSimplifiedFontPaths[] = {"data/fonts/NotoSansSC-Regular.ttf", "C:\\Windows\\Fonts\\msyh.ttc"};
constexpr const char* kChineseTraditionalFontPaths[] = {"data/fonts/NotoSansTC-Regular.ttf", "C:\\Windows\\Fonts\\msjh.ttc"};
constexpr const char* kKoreanFontPaths[] = {"data/fonts/NotoSansKR-Regular.ttf", "C:\\Windows\\Fonts\\malgun.ttf"};

// AddFontFromFileTTF on a missing file trips ImGui's font-atlas error path,
// so every optional font is checked first
bool fileExists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f) { fclose(f); return true; }
    return false;
}

// Merges the first font that exists into the font added before it
template <size_t N>
void mergeFirstAvailableFont(ImGuiIO& io, const char* const (&paths)[N], float fontSize, const ImWchar* ranges) {
    ImFontConfig mergeConfig;
    mergeConfig.MergeMode = true;
    mergeConfig.PixelSnapH = true;

    for (const char* path : paths) {
        if (fileExists(path)) {
            io.Fonts->AddFontFromFileTTF(path, fontSize, &mergeConfig, ranges);
            return;
        }
    }
}

// The CJK characters in the languages' own names ("한국어", "简体中文",
// "繁體中文"), so the language menu can show them whatever the atlas holds
// otherwise. A dozen glyphs; the ranges live as long as the atlas does.
std::vector<ImWchar> gLocaleNameRanges;

const ImWchar* localeNameRanges() {
    std::set<uint32_t> codepoints;
    for (int i = 0; i < static_cast<int>(Locale::COUNT); ++i) {
        const char* name = LocalizationManager::getLocaleDisplayName(static_cast<Locale>(i));
        const char* end = name + std::strlen(name);
        while (name < end) {
            unsigned int cp = 0;
            const int length = ImTextCharFromUtf8(&cp, name, end);
            if (length <= 0) break;
            name += length;
            if (cp >= 0x2E80) codepoints.insert(cp);
        }
    }
    gLocaleNameRanges.clear();
    for (uint32_t cp : codepoints) {
        gLocaleNameRanges.push_back(static_cast<ImWchar>(cp));
        gLocaleNameRanges.push_back(static_cast<ImWchar>(cp));
    }
    gLocaleNameRanges.push_back(0);
    return gLocaleNameRanges.data();
}

// The fonts awlui's text roles draw with: Medium for labels, subheadings
// and headings, SemiBold for screen titles, Mono for numbers in columns.
// Each falls back if its file is missing: headings to Regular, titles to
// `display` (the 36px Regular added before), the rest to the body font.
//
// Called from both the initial load and the CJK atlas rebuild: Clear()
// destroys every ImFont, so the handles awlui holds must be re-added and
// re-registered each time the atlas is rebuilt.
void addAwluiFonts(ImGuiIO& io, float baseFontSize, const ImWchar* ranges, ImFont* display) {
    constexpr const char* kMediumPath = "data/fonts/NotoSans-Medium.ttf";
    constexpr const char* kSemiBoldPath = "data/fonts/NotoSans-SemiBold.ttf";
    constexpr const char* kMonoPath = "data/fonts/NotoSansMono-Regular.ttf";
    const bool haveMedium = fileExists(kMediumPath);

    awlui::theme::FontSet set;
    set.body = io.Fonts->Fonts.Size > 0 ? io.Fonts->Fonts[0] : nullptr;
    set.display = fileExists(kSemiBoldPath)
        ? io.Fonts->AddFontFromFileTTF(kSemiBoldPath, awlui::theme::FontSizeDisplay, nullptr, ranges)
        : display;
    if (haveMedium) {
        set.medium = io.Fonts->AddFontFromFileTTF(kMediumPath, baseFontSize, nullptr, ranges);
    }
    set.heading = io.Fonts->AddFontFromFileTTF(haveMedium ? kMediumPath : kRegularFontPath,
                                               awlui::theme::FontSizeHeading, nullptr, ranges);
    if (fileExists(kMonoPath)) {
        set.mono = io.Fonts->AddFontFromFileTTF(kMonoPath, baseFontSize - 1.0f, nullptr, ranges);
        set.monoSmall = io.Fonts->AddFontFromFileTTF(kMonoPath, awlui::theme::FontSizeCaption, nullptr, ranges);
    }
    if (haveMedium) {
        set.caption = io.Fonts->AddFontFromFileTTF(kMediumPath, awlui::theme::FontSizeCaption, nullptr, ranges);
    }
    awlui::theme::setFonts(set);
}

// Neutral surfaces with a reserved amber accent. See AwowLab/AwlUI/include/AwlUI/Theme.h for the
// "accent is reserved" rules; the color tokens below come from
// awlui::theme so the base theme and custom widgets share a
// palette (unmigrated Combos read the same as migrated Buttons).
void applyAppTheme() {
    ImGui::StyleColorsDark();

    namespace T = awlui::theme;
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding    = T::RadiusCard;
    style.FrameRounding     = T::RadiusControl;
    style.PopupRounding     = T::RadiusControl;
    style.ScrollbarRounding = T::RadiusPill;
    style.GrabRounding      = T::RadiusPill;
    style.TabRounding       = T::RadiusControl;
    style.ChildRounding     = T::RadiusControl;

    style.WindowPadding    = ImVec2(T::SpaceL, T::SpaceL);   // 16,16
    style.FramePadding     = ImVec2(T::SpaceM, 6.0f);        // 12,6
    style.ItemSpacing      = ImVec2(T::SpaceM, T::SpaceS);   // 12,8
    style.ItemInnerSpacing = ImVec2(T::SpaceS, T::SpaceXS);  // 8,4
    style.ScrollbarSize    = 12.0f;
    style.GrabMinSize      = 12.0f;

    // No built-in borders: custom widgets draw their own
    style.WindowBorderSize = 0.0f;
    style.FrameBorderSize  = 0.0f;
    style.PopupBorderSize  = T::BorderThin;   // keep popup outline for legibility
    style.TabBorderSize    = 0.0f;

    style.AntiAliasedLines = true;
    style.AntiAliasedFill  = true;

    ImVec4* colors = style.Colors;

    auto withAlpha = [](ImVec4 c, float a) {
        return ImVec4(c.x, c.y, c.z, a);
    };

    // Windows are opaque: a see-through one let the text of the panel behind
    // it read through its own. (The overlay sets its own style.)
    colors[ImGuiCol_WindowBg]  = T::Surface0;
    colors[ImGuiCol_ChildBg]   = withAlpha(T::Surface0, 0.55f);
    colors[ImGuiCol_PopupBg]   = T::Surface1;
    colors[ImGuiCol_MenuBarBg] = T::Surface1;

    colors[ImGuiCol_Border]       = T::BorderSubtle;
    colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.15f);

    // Frames (built-in combos, inputs): neutral idle, subtle hover, subtle press. No amber tint -
    // reserved for the ButtonActive state below.
    colors[ImGuiCol_FrameBg]        = T::Surface2;
    colors[ImGuiCol_FrameBgHovered] = T::Surface3;
    colors[ImGuiCol_FrameBgActive]  = T::Surface3;

    colors[ImGuiCol_TitleBg]          = T::Surface1;
    colors[ImGuiCol_TitleBgActive]    = T::Surface2;
    colors[ImGuiCol_TitleBgCollapsed] = withAlpha(T::Surface1, 0.70f);

    // Tabs: the active tab keeps amber, matching the underline on
    // migrated awlui::TabBar.
    colors[ImGuiCol_Tab]                = T::Surface1;
    colors[ImGuiCol_TabHovered]         = T::Surface3;
    colors[ImGuiCol_TabActive]          = T::AccentActive;
    colors[ImGuiCol_TabUnfocused]       = T::Surface1;
    colors[ImGuiCol_TabUnfocusedActive] = T::Surface2;

    // Headers (Selectable, CollapsingHeader): active is amber, matching
    // the keyboard nav focus signal.
    colors[ImGuiCol_Header]        = T::Surface2;
    colors[ImGuiCol_HeaderHovered] = T::Surface3;
    colors[ImGuiCol_HeaderActive]  = T::AccentActive;

    // Built-in buttons: active is amber. awlui::Button(Primary) draws its own amber fill even at
    // idle - this base color only affects unmigrated call sites.
    colors[ImGuiCol_Button]        = T::Surface2;
    colors[ImGuiCol_ButtonHovered] = T::Surface3;
    colors[ImGuiCol_ButtonActive]  = T::AccentActive;

    colors[ImGuiCol_ScrollbarBg]          = withAlpha(T::Surface0, 0.40f);
    colors[ImGuiCol_ScrollbarGrab]        = T::Surface3;
    colors[ImGuiCol_ScrollbarGrabHovered] = withAlpha(T::TextSecondary, 0.60f);
    colors[ImGuiCol_ScrollbarGrabActive]  = T::TextSecondary;

    // Sliders, checkmarks, plots and nav focus use the reserved amber
    colors[ImGuiCol_SliderGrab]       = T::Accent;
    colors[ImGuiCol_SliderGrabActive] = T::AccentActive;

    colors[ImGuiCol_CheckMark] = T::Accent;

    // Separators turn amber while a splitter is dragged
    colors[ImGuiCol_Separator]        = T::BorderSubtle;
    colors[ImGuiCol_SeparatorHovered] = T::BorderStrong;
    colors[ImGuiCol_SeparatorActive]  = T::AccentActive;

    colors[ImGuiCol_ResizeGrip]        = withAlpha(T::TextSecondary, 0.30f);
    colors[ImGuiCol_ResizeGripHovered] = withAlpha(T::TextSecondary, 0.60f);
    colors[ImGuiCol_ResizeGripActive]  = T::Accent;

    colors[ImGuiCol_Text]           = T::TextPrimary;
    colors[ImGuiCol_TextDisabled]   = T::TextMuted;
    colors[ImGuiCol_TextSelectedBg] = T::AccentSubtle;

    colors[ImGuiCol_PlotLines]            = T::Accent;
    colors[ImGuiCol_PlotLinesHovered]     = T::AccentHover;
    colors[ImGuiCol_PlotHistogram]        = T::Accent;
    colors[ImGuiCol_PlotHistogramHovered] = T::AccentHover;

    colors[ImGuiCol_TableHeaderBg]     = T::Surface2;
    colors[ImGuiCol_TableBorderStrong] = T::BorderStrong;
    colors[ImGuiCol_TableBorderLight]  = T::BorderSubtle;
    colors[ImGuiCol_TableRowBg]        = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_TableRowBgAlt]     = withAlpha(T::Surface1, 0.40f);

    colors[ImGuiCol_DragDropTarget]        = T::Accent;
    colors[ImGuiCol_NavHighlight]          = T::Accent;
    colors[ImGuiCol_NavWindowingHighlight] = T::AccentHover;
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.02f, 0.02f, 0.02f, 0.50f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.01f, 0.01f, 0.01f, 0.65f);
}

} // namespace

ImGuiManager::ImGuiManager()
    : descriptorPool(VK_NULL_HANDLE)
    , isWhite(false)
    , mapVisualizer(std::make_unique<MapVisualizer>())
{
}

ImGuiManager::~ImGuiManager() {
}

bool ImGuiManager::initialize(GLFWwindow* window, VkInstance instance,
                              VkPhysicalDevice physicalDevice, VkDevice device,
                              uint32_t queueFamily, VkQueue graphicsQueue,
                              VkRenderPass renderPass, uint32_t minImageCount, uint32_t imageCount) {

    // Kept for rebuilding the font atlas later
    device_ = device;
    graphicsQueue_ = graphicsQueue;

    VkDescriptorPoolSize pool_sizes[] = {
        { VK_DESCRIPTOR_TYPE_SAMPLER, 1000 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kImGuiTextureSlots },
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000 },
        { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000 }
    };

    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool_info.maxSets = kImGuiTextureSlots;
    pool_info.poolSizeCount = std::size(pool_sizes);
    pool_info.pPoolSizes = pool_sizes;

    if (vkCreateDescriptorPool(device, &pool_info, nullptr, &descriptorPool) != VK_SUCCESS) {
        AWOW_LOG_ERROR("ImGui", "Failed to create ImGui descriptor pool");
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
#if defined(NDEBUG) && !AWOWLAB_UI_CAPTURE
    io.ConfigDebugHighlightIdConflicts = false;     // a box for developers
#endif

    // On first run the text size starts at the monitor's Windows scale:
    // GLFW makes the app DPI aware, so at 150% it would otherwise draw at
    // 100% in real pixels
    auto& settings = SettingsCache::instance();
    if (!settings.get().fontScaleSaved) {
        float scaleX = 1.0f;
        float scaleY = 1.0f;
        glfwGetWindowContentScale(window, &scaleX, &scaleY);
        settings.get().fontScale = awlui::NearestUiScale(scaleX);
        settings.get().fontScaleSaved = true;
        settings.markDirty();
    }
    savedFontScale_ = settings.get().fontScale;
    fontDensity_ = std::max(1.0f, savedFontScale_);

    // A CJK locale gets the CJK fonts up front. Other locales load just the
    // glyphs they need later, when player names call for them.
    takeLanguageGlyphs();
    addFonts();

    applyAppTheme();

    io.FontGlobalScale = savedFontScale_;

    ImGui_ImplGlfw_InitForVulkan(window, true);

    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.Instance = instance;
    init_info.PhysicalDevice = physicalDevice;
    init_info.Device = device;
    init_info.QueueFamily = queueFamily;
    init_info.Queue = graphicsQueue;
    init_info.DescriptorPool = descriptorPool;
    init_info.RenderPass = renderPass;
    init_info.MinImageCount = minImageCount;
    init_info.ImageCount = imageCount;
    init_info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init_info.UseDynamicRendering = false;
    init_info.CheckVkResultFn = [](VkResult result) {
        if (result != VK_SUCCESS) {
            AWOW_LOG_ERROR("ImGui", "Vulkan call failed in the ImGui backend, result=" +
                           std::to_string(static_cast<int>(result)));
        }
    };

    ImGui_ImplVulkan_Init(&init_info);

    return true;
}

#if AWOWLAB_UI_CAPTURE
void ImGuiManager::useScriptedInput(GLFWwindow* window, float secondsPerFrame) {
    ImGui_ImplGlfw_RestoreCallbacks(window);
    scriptedWindow_ = window;
    scriptedFrameSeconds_ = secondsPerFrame;
}
#endif

void ImGuiManager::newFrame(bool renderMapVisualizer) {
    followTextSize();
    ImGui_ImplVulkan_NewFrame();
    // The font atlas is on the GPU by now. Its pixels on the CPU side are
    // only needed to upload it again, and a rebuild makes them afresh, so
    // they don't need to sit in memory meanwhile
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    if (atlas->TexPixelsAlpha8 || atlas->TexPixelsRGBA32) {
        atlas->ClearTexData();
    }
#if AWOWLAB_UI_CAPTURE
    if (scriptedWindow_) {
        // What ImGui_ImplGlfw_NewFrame does, minus reading the real mouse
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(scriptedWindow_, &width, &height);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DeltaTime = scriptedFrameSeconds_;
        if (beforeFilmed_) beforeFilmed_();
    } else {
        ImGui_ImplGlfw_NewFrame();
    }
#else
    ImGui_ImplGlfw_NewFrame();
#endif
    ImGui::NewFrame();
    // Shortcuts are only read inside a frame
    textSizeKeys();

    // Skipped while the landing page or encounter selector is up
    if (renderMapVisualizer && mapVisualizer) {
        mapVisualizer->render();
    }
}

void ImGuiManager::render(VkCommandBuffer commandBuffer) {
    // Every screen draws through here, so the profiler panel works on all of them
    perf::handleToggleKey();
    perf::renderPanel();

    FRAME_PROFILE_SCOPE("UI draw");
#if AWOWLAB_UI_CAPTURE
    if (afterFilmed_) afterFilmed_();
#endif
    ImGui::Render();
    if (srgbTarget_) {
        awlui::ConvertDrawDataToLinear(ImGui::GetDrawData());
    }
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);
}

bool ImGuiManager::initialize3DRendering(VkDevice device, VkPhysicalDevice physicalDevice, VkRenderPass renderPass,
                                          VkQueue graphicsQueue, VkCommandPool commandPool, bool srgbTarget) {
    if (mapVisualizer) {
        return mapVisualizer->initialize3D(device, physicalDevice, renderPass, graphicsQueue, commandPool, srgbTarget);
    }
    return false;
}

bool ImGuiManager::initializeSpellIcons(VkDevice device, VkPhysicalDevice physicalDevice,
                                         VkQueue graphicsQueue, VkCommandPool commandPool) {
    if (mapVisualizer) {
        return mapVisualizer->initializeSpellIcons(device, physicalDevice, graphicsQueue,
                                                    commandPool, descriptorPool);
    }
    return false;
}

void ImGuiManager::render3D(VkDevice device, VkCommandBuffer commandBuffer, VkExtent2D extent) {
    if (mapVisualizer) {
        mapVisualizer->render3D(device, commandBuffer, extent);
    }
}

void ImGuiManager::cleanup(VkDevice device) {
    if (mapVisualizer) {
        mapVisualizer->cleanup3D(device);
    }

    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    if (descriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, descriptorPool, nullptr);
    }
}

void ImGuiManager::loadEventDatabase(const EventDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadEventDatabase(db);
    }
}

void ImGuiManager::loadSpellCastDatabase(const SpellCastDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadSpellCastDatabase(db);
    }
}

bool ImGuiManager::loadSpellGCDData(const std::string& csvPath) {
    if (mapVisualizer) {
        return mapVisualizer->loadSpellGCDData(csvPath);
    }
    return false;
}

void ImGuiManager::loadResourceDatabase(const ResourceDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadResourceDatabase(db);
    }
}

void ImGuiManager::loadCombatDatabase(const CombatDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadCombatDatabase(db);
    }
}

void ImGuiManager::loadDeathDatabase(const DeathDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadDeathDatabase(db);
    }
}

void ImGuiManager::loadAuraDatabase(const AuraDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadAuraDatabase(db);
    }
}

void ImGuiManager::loadDispelDatabase(const DispelDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadDispelDatabase(db);
    }
}

void ImGuiManager::loadAvoidanceDatabase(const AvoidanceDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadAvoidanceDatabase(db);
    }
}

void ImGuiManager::loadEmoteDatabase(const EmoteDatabase* db) {
    if (mapVisualizer) {
        mapVisualizer->loadEmoteDatabase(db);
    }
}

void ImGuiManager::loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo) {
    if (mapVisualizer) {
        mapVisualizer->loadCombatantInfo(combatantInfo);
    }
}

void ImGuiManager::generateFallbackColors() {
    if (mapVisualizer) {
        mapVisualizer->generateFallbackColors();
    }
}

void ImGuiManager::loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId) {
    if (mapVisualizer) {
        mapVisualizer->loadMapChangeEvents(mapChanges, encounterId);
    }
}

void ImGuiManager::loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap) {
    if (mapVisualizer) {
        mapVisualizer->loadSpellNameMap(spellNameMap);
    }
}

void ImGuiManager::loadGuidToNameMap(const std::unordered_map<std::string, std::string>& guidToNameMap) {
    // Player names may need CJK glyphs the atlas doesn't have yet
    if (!guidToNameMap.empty()) {
        std::vector<std::string> names;
        names.reserve(guidToNameMap.size());
        for (const auto& [guid, name] : guidToNameMap) {
            names.push_back(name);
        }
        loadCjkFontsForStrings(names);
    }

    if (mapVisualizer) {
        mapVisualizer->loadGuidToNameMap(guidToNameMap);
    }
}

void ImGuiManager::loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId) {
    if (mapVisualizer) {
        mapVisualizer->loadActorNpcIdMap(actorIdToNpcId);
    }
}

void ImGuiManager::loadHealthScalingData(uint64_t avgPlayerHealth,
                                          const std::unordered_map<std::string, uint64_t>& actorMaxHealth) {
    if (mapVisualizer) {
        mapVisualizer->loadHealthScalingData(avgPlayerHealth, actorMaxHealth);
    }
}

void ImGuiManager::setExtractedData(const ExtractedData* data) {
    if (mapVisualizer) {
        mapVisualizer->setExtractedData(data);
    }
}

void ImGuiManager::setExportCallback(std::function<SnapshotSaveResult(
    const ExtractedData*,
    const std::vector<Annotation>&,
    const std::vector<AutoAnnotationTrigger>&,
    const std::vector<CachedAnnotationEvent>&,
    int32_t, int32_t)> callback) {
    if (mapVisualizer) {
        mapVisualizer->setExportCallback(std::move(callback));
    }
}

bool ImGuiManager::shouldReturnToEncounterSelector() const {
    if (mapVisualizer) {
        return mapVisualizer->shouldReturnToEncounterSelector();
    }
    return false;
}

bool ImGuiManager::shouldReturnToLandingPage() const {
    if (mapVisualizer) {
        return mapVisualizer->shouldReturnToLandingPage();
    }
    return false;
}

void ImGuiManager::resetNavigationFlags() {
    if (mapVisualizer) {
        mapVisualizer->resetNavigationFlags();
    }
}

bool ImGuiManager::shouldRefreshEncounters() const {
    if (mapVisualizer) {
        return mapVisualizer->shouldRefreshEncounters();
    }
    return false;
}

void ImGuiManager::resetRefreshFlag() {
    if (mapVisualizer) {
        mapVisualizer->resetRefreshFlag();
    }
}

void ImGuiManager::unloadDatabases() {
    if (mapVisualizer) {
        mapVisualizer->unloadDatabases();
    }
}

SpellIconLoader* ImGuiManager::getSpellIconLoader() {
    return mapVisualizer ? mapVisualizer->getSpellIconLoader() : nullptr;
}

AutoAnnotationTriggerManager* ImGuiManager::getAutoAnnotationTriggerManager() {
    return mapVisualizer ? mapVisualizer->getAutoAnnotationTriggerManager() : nullptr;
}

void ImGuiManager::processTextureCleanup() {
    if (mapVisualizer) {
        mapVisualizer->processTextureCleanup();
    }
}

bool ImGuiManager::isCjkLocale(const std::string& locale) {
    return locale.starts_with("zh_") ||  // zh_CN, zh_TW, zh_HK
           locale.starts_with("ko_") ||  // ko_KR
           locale.starts_with("ja_");    // ja_JP
}

std::set<uint32_t> ImGuiManager::scanForCjkCharacters(const std::vector<std::string>& strings) {
    std::set<uint32_t> cjkChars;

    for (const auto& str : strings) {
        size_t i = 0;
        while (i < str.size()) {
            uint32_t codepoint = 0;
            unsigned char c = str[i];

            if ((c & 0x80) == 0) {
                codepoint = c;
                i += 1;
            } else if ((c & 0xE0) == 0xC0) {
                if (i + 1 < str.size()) {
                    codepoint = ((c & 0x1F) << 6) | (str[i + 1] & 0x3F);
                }
                i += 2;
            } else if ((c & 0xF0) == 0xE0) {
                // 3-byte sequences cover the CJK ranges
                if (i + 2 < str.size()) {
                    codepoint = ((c & 0x0F) << 12) |
                                ((str[i + 1] & 0x3F) << 6) |
                                (str[i + 2] & 0x3F);
                }
                i += 3;
            } else if ((c & 0xF8) == 0xF0) {
                if (i + 3 < str.size()) {
                    codepoint = ((c & 0x07) << 18) |
                                ((str[i + 1] & 0x3F) << 12) |
                                ((str[i + 2] & 0x3F) << 6) |
                                (str[i + 3] & 0x3F);
                }
                i += 4;
            } else {
                i += 1; // Invalid, skip
            }

            if ((codepoint >= 0x4E00 && codepoint <= 0x9FFF) ||  // CJK Unified
                (codepoint >= 0x3400 && codepoint <= 0x4DBF) ||  // CJK Extension A
                (codepoint >= 0xAC00 && codepoint <= 0xD7A3) ||  // Hangul
                (codepoint >= 0x3040 && codepoint <= 0x309F) ||  // Hiragana
                (codepoint >= 0x30A0 && codepoint <= 0x30FF)) {  // Katakana
                cjkChars.insert(codepoint);
            }
        }
    }

    return cjkChars;
}

bool ImGuiManager::loadCjkFontsForStrings(const std::vector<std::string>& strings) {
    ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
    ImFont* body = atlas.Fonts.empty() ? nullptr : atlas.Fonts[0];
    bool missing = false;
    for (uint32_t cp : scanForCjkCharacters(strings)) {
        // Kept even when the language's ranges have it: they may go again
        const bool added = loadedCjkCodepoints_.insert(cp).second;
        missing |= added && !(body && body->FindGlyphNoFallback(static_cast<ImWchar>(cp)));
    }
    if (!missing) return false;

    rebuildFontAtlas();
    return true;
}

bool ImGuiManager::takeLanguageGlyphs() {
    const auto& strings = LocalizationManager::instance();
    if (strings.getLocale() == glyphLocale_) return false;
    glyphLocale_ = strings.getLocale();
    const bool wasFull = fullCjkLoaded_;
    fullCjkLoaded_ = isCjkLocale(LocalizationManager::getLocaleCode(glyphLocale_));
    // The common range is Simplified Chinese: a third of the Traditional
    // interface isn't in it, so the texts' own characters come too
    languageCodepoints_ = fullCjkLoaded_ ? scanForCjkCharacters(strings.localeTexts()) : std::set<uint32_t>();
    return fullCjkLoaded_ || wasFull;
}

void ImGuiManager::addFonts() {
    ImGuiIO& io = ImGui::GetIO();

    // Fonts[0]: base font
    if (!io.Fonts->AddFontFromFileTTF(kRegularFontPath, kBaseFontSize, nullptr, kLatinCyrillicRanges)) {
        AWOW_LOG_WARNING("ImGui", "Could not load NotoSans-Regular.ttf, falling back to default font");
        io.Fonts->AddFontDefault();
    }

    // A language's own script only: both together make a texture four times
    // the size. Names in the other come one by one, as they do in English.
    if (fullCjkLoaded_ && glyphLocale_ == Locale::ko_KR) {
        mergeFirstAvailableFont(io, kKoreanFontPaths, kBaseFontSize, io.Fonts->GetGlyphRangesKorean());
    } else if (fullCjkLoaded_) {
        // Both Chinese variants use the ChineseSimplifiedCommon range
        // (~2,500 characters instead of 20k+ for the full set) to keep
        // memory down
        const ImWchar* chineseRanges = io.Fonts->GetGlyphRangesChineseSimplifiedCommon();
        mergeFirstAvailableFont(io, kChineseSimplifiedFontPaths, kBaseFontSize, chineseRanges);
        mergeFirstAvailableFont(io, kChineseTraditionalFontPaths, kBaseFontSize, chineseRanges);
    }

    // The glyphs player names and the language's texts have needed so far,
    // and the languages' names for the language menu. ImGui ranges are
    // [start, end] pairs ending in 0; each codepoint gets its own pair.
    // Merging skips a glyph the font already has.
    std::set<uint32_t> wanted = loadedCjkCodepoints_;
    wanted.insert(languageCodepoints_.begin(), languageCodepoints_.end());
    for (const ImWchar* name = localeNameRanges(); *name; name += 2) wanted.insert(*name);
    cjkRange_.clear();
    for (uint32_t cp : wanted) {
        cjkRange_.push_back(static_cast<ImWchar>(cp));
        cjkRange_.push_back(static_cast<ImWchar>(cp));
    }
    cjkRange_.push_back(0);
    // The Chinese font covers most CJK; the Korean one adds Hangul
    mergeFirstAvailableFont(io, kChineseSimplifiedFontPaths, kBaseFontSize, cjkRange_.data());
    mergeFirstAvailableFont(io, kChineseTraditionalFontPaths, kBaseFontSize, cjkRange_.data());
    mergeFirstAvailableFont(io, kKoreanFontPaths, kBaseFontSize, cjkRange_.data());

    // Fonts[1]: header font. CJK is only merged at the base size to save
    // memory; ShareCjkGlyphs() below gives it to the other fonts.
    ImFont* display = io.Fonts->AddFontFromFileTTF(kRegularFontPath, kHeaderFontSize, nullptr, kLatinCyrillicRanges);

    // Clear() before a rebuild freed the fonts awlui points at
    addAwluiFonts(io, kBaseFontSize, kLatinCyrillicRanges, display);

    // Glyphs drawn at the text size, so 150% is crisp rather than a
    // stretched 100%; sizes and spacing stay as they are
    for (ImFontConfig& config : io.Fonts->ConfigData) config.RasterizerDensity = fontDensity_;

    io.Fonts->Build();
    awlui::theme::ShareCjkGlyphs(*io.Fonts);
}

void ImGuiManager::rebuildFontAtlas() {
    if (device_ == VK_NULL_HANDLE) {
        AWOW_LOG_WARNING("ImGui", "Cannot rebuild font atlas - no Vulkan device");
        return;
    }

    // The font texture may still be in use by an in-flight frame
    vkDeviceWaitIdle(device_);

    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    addFonts();

    ImGui_ImplVulkan_DestroyFontsTexture();
    ImGui_ImplVulkan_CreateFontsTexture();
}

void ImGuiManager::textSizeKeys() {
    ImGuiIO& io = ImGui::GetIO();
    // Ctrl+= and Ctrl+- step the text size anywhere, Ctrl+0 puts it back
    const int step = awlui::UiScaleStepIndex(io.FontGlobalScale);
    const int at = step >= 0 ? step : awlui::UiScaleStepIndex(awlui::NearestUiScale(io.FontGlobalScale));
    if ((awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_Equal) ||
         awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_KeypadAdd)) && at + 1 < awlui::kUiScaleStepCount) {
        awlui::RequestUiScale(awlui::kUiScaleSteps[at + 1]);
    } else if ((awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_Minus) ||
                awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_KeypadSubtract)) && at > 0) {
        awlui::RequestUiScale(awlui::kUiScaleSteps[at - 1]);
    } else if (awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_0) ||
               awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_Keypad0)) {
        awlui::RequestUiScale(1.0f);
    }
}

void ImGuiManager::followTextSize() {
    ImGuiIO& io = ImGui::GetIO();
    // Whoever changed it, the size is saved here
    const double now = ImGui::GetTime();
    if (io.FontGlobalScale != savedFontScale_) {
        savedFontScale_ = io.FontGlobalScale;
        fontScaleChangedAt_ = now;
        auto& cache = SettingsCache::instance();
        cache.get().fontScale = savedFontScale_;
        cache.markDirty();
    }
    // and the fonts drawn again at it once it has held for a moment, or at
    // once for a language they lack the characters of
    const float density = std::max({1.0f, savedFontScale_, filmDensity_});
    const bool resized = density != fontDensity_ && now - fontScaleChangedAt_ >= 0.15;
    if (resized) fontDensity_ = density;
    if (takeLanguageGlyphs() || resized) rebuildFontAtlas();
}

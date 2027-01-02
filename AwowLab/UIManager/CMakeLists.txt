cmake_minimum_required(VERSION 3.12)
project(UIManager LANGUAGES CXX)

# Find Vulkan
find_package(Vulkan REQUIRED)

# Fetch GLFW
include(FetchContent)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
)

# Configure GLFW options
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(glfw)

# Fetch TinyObjLoader (header-only OBJ parser). Pinned to the commit the
# release branch pointed at when we last took it; the branch itself moves.
FetchContent_Declare(
    tinyobjloader
    GIT_REPOSITORY https://github.com/tinyobjloader/tinyobjloader.git
    GIT_TAG 45636bdcef1a4fec140346b90c0b50bf0bc3e23b
)
FetchContent_MakeAvailable(tinyobjloader)

# Disable warnings-as-errors for tinyobjloader (third-party dependency)
if(TARGET tinyobjloader)
    target_compile_options(tinyobjloader PRIVATE /W0)
endif()

# Fetch ImGui
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.5
)
FetchContent_MakeAvailable(imgui)

# Create ImGui library
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
    # Item hooks for the debug UI capture mode; empty in other builds
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/ImGuiItemLog.cpp
)

target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

target_link_libraries(imgui PUBLIC glfw Vulkan::Vulkan)

# Meter/overlay UI core - the subset of UIManager the live overlay needs.
# Kept as its own static library so the standalone overlay executable can
# link just these files; this source list is the overlay's boundary for
# UIManager code.
add_library(UIMeterCore STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Color/ActorColorGenerator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/PanelColumn.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/ReplayLayout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Overlay/OverlayWindow.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Overlay/UIOverlayControls.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Overlay/UIStalenessIndicator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/UIActorBreakdownPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/UIAvoidanceBreakdownPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/UIDeathRecapPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/UIMeterPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/UIMeterPanel_Ledger.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/UIMeterPanel_Views.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Settings/UIMobWeightPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Settings/UIPhaseEditorPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/ContextMenus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellContextMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellGroupSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellLinkOpener.cpp
)

target_include_directories(UIMeterCore
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(UIMeterCore
    PUBLIC
        glfw
        Vulkan::Vulkan
        imgui
        awlui
        Parser
        Database
)

target_precompile_headers(UIMeterCore PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/../pch.h>"
)

set_target_properties(UIMeterCore PROPERTIES
    UNITY_BUILD ON
    UNITY_BUILD_BATCH_SIZE 16
)

# Build UIManager as a static library
add_library(UIManager STATIC
    # Core - Window and UI Management
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/BrowserHelper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/WindowManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/GameSpellNames.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/UIManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/ImGuiManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/MapVisualizer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/FrameDataProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/FrameProfilerPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/RenderingCoordinator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/UIWindowManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/SpellStateComputer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/MapChangeController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/HostileSpellCollector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Replay/SubjectMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/NoteIconOverlay.cpp

    # Vulkan Core - Instance and Surface
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Core/VulkanInstance.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Core/VulkanDebug.cpp

    # Vulkan Device - Physical and Logical Device
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Device/VulkanDevice.cpp

    # Vulkan Commands - Command Pools and Buffers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Commands/VulkanCommands.cpp

    # Vulkan Sync - Synchronization Primitives
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Sync/VulkanSync.cpp

    # Vulkan Swapchain - Swapchain and Depth Buffer
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Swapchain/VulkanSwapchain.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Swapchain/VulkanDepthBuffer.cpp

    # Vulkan Pipeline - Graphics Pipeline
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Pipeline/VulkanPipeline3D.cpp

    # Vulkan Buffers - Buffer Management
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Buffers/VulkanBufferManager3D.cpp

    # Vulkan Rendering - High-level Rendering
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/VulkanRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/VulkanRenderer/DatabaseLoading.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/VulkanRenderer/FrameRendering.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/VulkanRenderer/FrameCapture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/VulkanRenderer/Filming.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/FilmTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Rendering/VulkanRenderer/SwapchainManagement.cpp

    # Vulkan Textures - Texture Management (main app only; the overlay
    # renders through the ImGui Vulkan backend, which manages its own
    # font atlas, so UIMeterCore needs no texture upload code)
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Textures/VulkanTextureManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellIconLoader.cpp

    # Benchmark report card (main app only - the overlay has no encounter to
    # compare against)
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/UIBenchmarkReportCard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/UIClassificationReview.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/ReportCardTabs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/SpellRoleNames.cpp
    # The breakdown's roles, from the classification store
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Combat/StoredBreakdownRoles.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/UIMentorPreview.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/UIPrepareWizard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Benchmark/ReportContextBuilder.cpp

    # Camera System
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Camera/Camera3D.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Camera/CameraController.cpp

    # Animation System
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Animation/ActorPositionInterpolator.cpp

    # Color System

    # Playback System
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Playback/PlaybackController.cpp

    # Input System
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Input/MouseRaycaster.cpp

    # Rendering Components
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Rendering/Minimap2D.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Rendering/SceneRenderer3D.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Rendering/Rendering3D/FloorRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Rendering/Rendering3D/ActorRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Rendering/Rendering3D/SelectionRingRenderer.cpp

    # Boss preview
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/AbilityPreviewRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/ArtSetupPage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/BossPreviewScreen.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/SpellFactLines.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/NoteEffects.cpp

    # Progress report
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Progress/ProgressScreen.cpp

    # Fight planner
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/BossBook.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/CastTip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/FilmMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PageFiles.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanFilm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanLine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanMarks.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanMenus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanMisses.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanShow.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/FloorPen.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanPick.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlannerScreen.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PullPage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/ShareMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/TakeMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/RaidMenu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanTimeline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanBuild.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanBetween.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanCharacters.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PlanWho.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Planner/PullGuide.cpp

    # UI Panels
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/PlaybackBand.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/UIActorSelector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Cooldowns/UIPlayerPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Cooldowns/CooldownIcons.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/PullRoster.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpecIconLoader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UIEncounterSelector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Frames/UIRaidFramePanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Frames/UIEnemyGridPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/UnitLookSheet.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/MapNotes/MapNotesPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/MapNotes/MapNotesAutomatic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/MapNotes/MapNotesPlaced.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/ActorAppearanceSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/WorldMapTextureManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/EncounterTextureManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UILandingPage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UILandingPage_Baseline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UILandingPage_Settings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UILandingPage_Compare.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UILandingPage_Cleanup.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/LandingPage/RecentFights.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/LandingPage/PullList.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/GroupRoster.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Debug/UIDeathsPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Debug/UIAuraDebugPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/WarcraftLogs/UIWarcraftLogsPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/WarcraftLogs/ReportStrip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellGCDDatabase.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellPlaces.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/SpellPlacesModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/BossCastFilter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/UISpellsSheet.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Cooldowns/UIRaidCooldownPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Frames/UIPlayerBuffPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Frames/UIPlayerDebuffPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/NameplateSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/FacingIndicatorSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/RaidFrameConfig.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/BossTimerSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/BossTimerStrip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Settings/UISettingsHub.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Settings/SettingsRows.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/Navigation/UIHelpPanel.cpp

    # Boss preview
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/PackWords.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/PreviewPack.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/EffectScene.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/CreatureLooks.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/CreatureMotion.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/AbilityPreview/NotePlays.cpp

    # PlayAlong Module
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/UserCloneActor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/PlayAlongInputHandler.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/UIPlayerSelector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/PlayAlongLayer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/PlayAlongSetup.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/UI/Panels/WarcraftLogs/UISpendConfirm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/PlayAlongKeybindSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PlayAlong/PlayAlongFeedbackSystem.cpp

    # Custom Model Loading (TinyObjLoader)
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/BakedModelPack.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/PackFile.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/CustomModelLoader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/CustomShapeRegistry.cpp
)

target_include_directories(UIManager
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${tinyobjloader_SOURCE_DIR}
    PRIVATE
        # The home page asks where the tools save their files
        ${portable-file-dialogs_SOURCE_DIR}
)

# Link against the meter core plus GLFW, Vulkan, ImGui, Parser, Database,
# warcraftlogs_manager, AnnotationManager and AssetManager
target_link_libraries(UIManager
    PUBLIC
        UIMeterCore
        glfw
        Vulkan::Vulkan
        imgui
        Parser
        Database
        warcraftlogs_manager
        AnnotationManager
        AssetManager
        GameFiles
    PRIVATE
        awowlab_build_options  # Whether this build has the updater
        dwmapi                 # The title bar's colour
)

# Precompiled header for faster compilation (STL, Vulkan, ImGui compiled once)
target_precompile_headers(UIManager PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/../pch.h>"
)

# Unity build for faster compilation (batches source files together)
set_target_properties(UIManager PROPERTIES
    UNITY_BUILD ON
    UNITY_BUILD_BATCH_SIZE 16
)
# Sixteen files at once are past the compiler's usual limit in Debug
if(MSVC)
    target_compile_options(UIManager PRIVATE /bigobj)
endif()

# VulkanTextureManager.cpp compiles the stb_image implementation
# (STB_IMAGE_IMPLEMENTATION). Keep it out of the unity batches so the
# define can't leak into other files that include stb_image.h.
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Vulkan/Textures/VulkanTextureManager.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

# These include windows.h: the frame profiler for process CPU and memory, the
# packs to map their files
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Core/FrameProfilerPanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Geometry/PackFile.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

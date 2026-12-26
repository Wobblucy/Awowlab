#include "Core/WindowManager.h"
#include "Core/FramePacing.h"
#include "Core/ErrorLogger.h"
#include "UI/UISettings.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Theme.h"
#include <GLFW/glfw3.h>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3native.h>
#endif

WindowManager::WindowManager(int width, int height, const std::string& title)
    : window(nullptr)
    , width(width)
    , height(height)
    , title(title)
    , framebufferResized(false)
{
}

WindowManager::~WindowManager() {
    saveWindowSize();
    cleanup();
}

// GLFW error callback - logs errors to our error system
static void glfwErrorCallback(int error, const char* description) {
    AWOW_LOG_ERROR("GLFW", "Error " + std::to_string(error) + ": " + std::string(description));
}

// Windows draws the title bar, light by default. Dark, in the colour of the
// app's own bar right below it, the two read as one.
static void matchTitleBar(GLFWwindow* window) {
#ifdef _WIN32
    HWND hwnd = glfwGetWin32Window(window);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    // Windows 11 only. Windows 10 refuses it and keeps its own dark grey.
    const ImU32 bar = awlui::ColourOnScreen(awlui::theme::Surface1);
    const COLORREF caption = RGB((bar >> IM_COL32_R_SHIFT) & 0xFF, (bar >> IM_COL32_G_SHIFT) & 0xFF,
                                 (bar >> IM_COL32_B_SHIFT) & 0xFF);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
#else
    (void)window;
#endif
}

bool WindowManager::initialize() {
    // Set before glfwInit so init failures are reported too
    glfwSetErrorCallback(glfwErrorCallback);

    if (!glfwInit()) {
        AWOW_LOG_ERROR("GLFW", "Failed to initialize GLFW - windowing system initialization failed");
        return false;
    }

    if (glfwVulkanSupported()) {
        AWOW_LOG_INFO("GLFW", "Vulkan support: YES");
    } else {
        AWOW_LOG_ERROR("GLFW", "Vulkan support: NO - vulkan-1.dll may be missing or GPU drivers need update");
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);  // Vulkan, so no OpenGL context
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);  // Until its title bar is dark, or it flashes white

#if AWOWLAB_UI_CAPTURE
    // Without a frame a window can be taller than the screen, for pictures bigger than it
    if (std::getenv("AWOWLAB_CAPTURE_NO_FRAME") || std::getenv("AWOWLAB_SESSION")) glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
#endif

    window = glfwCreateWindow(width, height, title.c_str(), nullptr, nullptr);
    if (!window) {
        AWOW_LOG_ERROR("GLFW", "Failed to create GLFW window (" + std::to_string(width) + "x" + std::to_string(height) + ")");
        glfwTerminate();
        return false;
    }

    glfwSetWindowUserPointer(window, this);
    glfwSetFramebufferSizeCallback(window, framebufferResizeCallback);
    matchTitleBar(window);
#if AWOWLAB_UI_CAPTURE
    // A filmed session (Core/SessionFilm.h) stays off the screen
    if (std::getenv("AWOWLAB_SESSION")) return true;
#endif
    glfwShowWindow(window);

    return true;
}

bool WindowManager::shouldClose() const {
    return glfwWindowShouldClose(window);
}

void WindowManager::pollEvents() const {
    glfwPollEvents();
}

void WindowManager::waitEvents(double timeoutSeconds) const {
#if AWOWLAB_UI_CAPTURE
    if (std::getenv("AWOWLAB_SESSION")) return glfwPollEvents();
#endif
    glfwWaitEventsTimeout(timeoutSeconds);
}

void WindowManager::waitForNextFrame(bool playing) {
#if AWOWLAB_UI_CAPTURE
    if (std::getenv("AWOWLAB_SESSION")) return glfwPollEvents();
#endif
    while (!shouldClose()) {
        // Asked again after every event, so the click that brings the window
        // back is not held up by the background rate
        const bool inUse = glfwGetWindowAttrib(window, GLFW_FOCUSED) != 0 ||
                           glfwGetWindowAttrib(window, GLFW_HOVERED) != 0;
        // A minimised window draws nothing, so its loop only has to keep up
        // with settings and pending files
        int framebufferWidth = 0, framebufferHeight = 0;
        glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
        const bool minimised = framebufferWidth == 0 || framebufferHeight == 0;
        const double remaining = lastFrameTime_ +
                                 frame_pacing::frameSeconds(inUse && !minimised, playing && !minimised) -
                                 glfwGetTime();
        if (remaining <= 0.0) break;
        // Too short to sleep reliably
        if (remaining > 0.001) glfwWaitEventsTimeout(remaining);
    }
    lastFrameTime_ = glfwGetTime();
    glfwPollEvents();
}

void WindowManager::setWindowTitle(const std::string& newTitle) {
    title = newTitle;
    if (window) {
        glfwSetWindowTitle(window, title.c_str());
    }
}

void WindowManager::framebufferResizeCallback(GLFWwindow* window, int width, int height) {
    auto manager = reinterpret_cast<WindowManager*>(glfwGetWindowUserPointer(window));
    if (manager) {
        manager->framebufferResized = true;
        manager->width = width;
        manager->height = height;
    }
}

void WindowManager::cleanup() {
    if (window) {
        glfwDestroyWindow(window);
        window = nullptr;
    }
    glfwTerminate();
}

void WindowManager::saveWindowSize() {
    if (!window) return;

    // Window size, not framebuffer size, which differs on high-DPI displays
    int windowWidth, windowHeight;
    glfwGetWindowSize(window, &windowWidth, &windowHeight);

    bool isMaximized = glfwGetWindowAttrib(window, GLFW_MAXIMIZED) != 0;

    // A minimized window reports 0x0
    if (windowWidth > 0 && windowHeight > 0) {
        WindowSizeSettings settings;
        settings.width = windowWidth;
        settings.height = windowHeight;
        settings.maximized = isMaximized;
        settings.saveToFile();
    }
}

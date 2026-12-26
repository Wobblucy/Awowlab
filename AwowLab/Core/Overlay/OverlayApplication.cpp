#include "OverlayApplication.h"
#include "Core/ErrorLogger.h"
#include "Core/UnifiedSettings.h"
#include "Core/MobWeightSettings.h"
#include "Core/PhaseSettings.h"
#include "Core/PhaseResolver.h"
#include "Core/LocalizationManager.h"
#include "Core/SettingsSync.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "UI/SpellContextMenu.h"
#include <imgui.h>
#include <GLFW/glfw3.h>
#include <cstring>
#include <cstdlib>
#include <unordered_set>
#include <algorithm>
#include <optional>
#include <atomic>
#include <chrono>
#include <thread>
#include <filesystem>

#include "Core/Overlay/PullEndHook.h"

#ifdef _WIN32
#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#endif

namespace {

#ifdef _WIN32
// Show Windows folder picker dialog
std::filesystem::path showFolderPickerDialog(const wchar_t* title) {
    std::filesystem::path result;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool needsUninit = SUCCEEDED(hr);

    IFileOpenDialog* pFileOpen = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                          IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

    if (SUCCEEDED(hr)) {
        DWORD options;
        pFileOpen->GetOptions(&options);
        pFileOpen->SetOptions(options | FOS_PICKFOLDERS);
        pFileOpen->SetTitle(title);

        hr = pFileOpen->Show(nullptr);
        if (SUCCEEDED(hr)) {
            IShellItem* pItem;
            hr = pFileOpen->GetResult(&pItem);
            if (SUCCEEDED(hr)) {
                PWSTR pszFilePath;
                hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath);
                if (SUCCEEDED(hr)) {
                    result = pszFilePath;
                    CoTaskMemFree(pszFilePath);
                }
                pItem->Release();
            }
        }
        pFileOpen->Release();
    }

    if (needsUninit) {
        CoUninitialize();
    }
    return result;
}
#endif

// Which breakdown a meter row opens, given the meter's current view
CombatMetricType breakdownMetricFor(MeterViewType view) {
    switch (view) {
        case MeterViewType::HealingDone:
        case MeterViewType::Overhealing:
            return CombatMetricType::HealingDone;
        case MeterViewType::HealingTaken:
            // "who healed X" - synthesizes a per-spell breakdown from every
            // source that healed this actor.
            return CombatMetricType::HealingReceived;
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenByAbility:
            return CombatMetricType::DamageTaken;
        case MeterViewType::DamageTakenBy:
            // Rows here are players ranked by the damage they DID to the
            // selected enemy, so their drill-down is damage dealt - their
            // abilities against that target - not the damage they took.
            return CombatMetricType::DamageDealt;
        case MeterViewType::FriendlyFire:
            // Restrict the actor's damage breakdown to hits on player targets
            // so the drill-down only lists FF-relevant spells.
            return CombatMetricType::FriendlyFire;
        default:
            return CombatMetricType::DamageDealt;
    }
}

} // anonymous namespace

// Clamp a saved locale to what the overlay's built-in font can render.
// The language picker only ever offers Latin/Cyrillic locales, but the app
// (or a settings file left over from an older build) can carry a CJK
// choice, which would render as empty boxes - fall those back to English.
Locale overlayDisplayableLocale(Locale locale) {
    switch (locale) {
        case Locale::ko_KR:
        case Locale::zh_CN:
        case Locale::zh_TW:
            return Locale::en_US;
        default:
            return locale;
    }
}

OverlayApplication::OverlayApplication() {
    window_ = std::make_unique<OverlayWindow>();
    vulkan_ = std::make_unique<OverlayVulkanContext>();
    logManager_ = std::make_unique<LiveLogManager>();
    stats_ = std::make_unique<LiveCombatStats>();
    colorGen_ = std::make_shared<ActorColorGenerator>();
    meterPanel_ = std::make_unique<UIMeterPanel>(1);  // Instance 1
    meterPanel_->setVisible(true);  // Always visible in overlay mode
    // The overlay draws the phase controls in its own top header row,
    // so keep the meter body from drawing a duplicate set.
    meterPanel_->setPhaseControlsExternal(true);
    deathRecapPanel_ = std::make_unique<UIDeathRecapPanel>();
    breakdownPanel_ = std::make_unique<UIActorBreakdownPanel>();
    avoidanceBreakdownPanel_ = std::make_unique<UIAvoidanceBreakdownPanel>();
    mobWeightPanel_ = std::make_unique<UIMobWeightPanel>();
    phaseEditorPanel_ = std::make_unique<UIPhaseEditorPanel>();
    controls_ = std::make_unique<UIOverlayControls>();
    staleness_ = std::make_unique<UIStalenessIndicator>();
}

OverlayApplication::~OverlayApplication() {
    saveSettings();

    if (logManager_) {
        logManager_->stop();
    }

    if (vulkan_) {
        vulkan_->cleanup();
    }

    if (window_) {
        window_->destroy();
    }
}

void OverlayApplication::setLogsFolder(const std::filesystem::path& folder) {
    logsFolder_ = folder;
}

int OverlayApplication::run() {
    loadSettings();

    if (!initWindow()) {
        AWOW_LOG_WARNING("OVERLAY", "Failed to create overlay window");
        return 1;
    }

    if (!initLogManager()) {
        AWOW_LOG_WARNING("OVERLAY", "Failed to initialize log manager");
        return 1;
    }

    // Register the system-wide lock toggle. Failure is non-fatal - the
    // user can still lock via the button; they just have to avoid
    // locking without a way back out.
    registerGlobalHotkeys();

    // Main loop (30 FPS target)
    constexpr double TARGET_FRAME_TIME = 1.0 / 30.0;
    double lastFrameTime = glfwGetTime();

    while (!window_->shouldClose()) {
        double currentTime = glfwGetTime();
        double elapsed = currentTime - lastFrameTime;
        if (elapsed < TARGET_FRAME_TIME) {
            double sleepTime = TARGET_FRAME_TIME - elapsed;
            if (sleepTime > 0.001) {
                glfwWaitEventsTimeout(sleepTime);
            }
            continue;
        }
        lastFrameTime = currentTime;

        processFrame();
    }

    unregisterGlobalHotkeys();
    return 0;
}

bool OverlayApplication::initWindow() {
    const auto& saved = SettingsCache::instance().get();
    const int width = saved.overlayWidth > 0 ? saved.overlayWidth : 450;
    const int height = saved.overlayHeight > 0 ? saved.overlayHeight : 600;

    if (!window_->create(width, height, "AwowLab Overlay")) {
        return false;
    }

    window_->setAlwaysOnTop(true);
    window_->setOpacity(0.85f);
    restoreWindowPlace();

    // Hand the bundled font (if any) to the Vulkan context before it
    // builds the ImGui atlas
    if (uiFontData_ && uiFontSize_ > 0) {
        vulkan_->setUiFont(uiFontData_, uiFontSize_);
    }

    if (!vulkan_->init(window_->getWindow())) {
        AWOW_LOG_WARNING("OVERLAY", "Failed to initialize Vulkan context");
        return false;
    }

    // Scale up UI text/elements by 50%. The bundled font is baked at the
    // scaled size already (crisper than scaling a 13 px bitmap); the
    // built-in fallback font only exists at 13 px, so scale it at runtime.
    ImGui::GetIO().FontGlobalScale = vulkan_->hasCustomFont() ? 1.0f : 1.5f;

    return true;
}

bool OverlayApplication::initLogManager() {
    if (logsFolder_.empty()) {
        // Check if we have a saved logs folder from settings
        const auto& savedFolder = SettingsCache::instance().get().overlayLogsFolder;
        if (!savedFolder.empty() && std::filesystem::exists(savedFolder)) {
            logsFolder_ = savedFolder;
        }
    }

    if (logsFolder_.empty()) {
#ifdef _WIN32
        // Prompt user to select their WoW Logs folder
        logsFolder_ = showFolderPickerDialog(L"Select WoW Combat Log Folder");

        if (logsFolder_.empty()) {
            AWOW_LOG_WARNING("OVERLAY", "No logs folder selected.");
            return false;
        }

        saveLogsFolderSetting();
#else
        AWOW_LOG_WARNING("OVERLAY", "No logs folder specified. Use --logs <path> to specify.");
        return false;
#endif
    }

    return startWatching();
}

void OverlayApplication::saveLogsFolderSetting() {
    // Flushed straight away so the next launch comes up on this folder
    SettingsCache::instance().get().overlayLogsFolder = logsFolder_.string();
    SettingsCache::instance().markDirty();
    SettingsCache::instance().flush();
}

bool OverlayApplication::startWatching() {
    wireLogManagerCallbacks();

    // Snap to the newest segment of whatever log is on disk so the most
    // recent run shows immediately (see selectNewestSegment).
    autoSelectNewestPending_ = true;

    if (!logManager_->start(logsFolder_)) {
        return false;
    }

    if (auto* session = logManager_->getSession()) {
        stats_->attachSession(session);
    }
    applyTrackedDefensives();

    AWOW_LOG_INFO("OVERLAY", std::string("Monitoring: ") + logsFolder_.string());
    return true;
}

void OverlayApplication::applyTrackedDefensives() {
    if (!logManager_) return;
    auto* session = logManager_->getSession();
    if (!session) return;
    const auto& ids = SettingsCache::instance().get().trackedDefensiveSpellIds;
    session->setTrackedDefensiveIds(
        std::unordered_set<uint32_t>(ids.begin(), ids.end()));
}

void OverlayApplication::wireLogManagerCallbacks() {
    if (!logManager_) return;

    logManager_->setOnDataUpdate([this]() {
        // Refresh stats and update cached snapshot when new data arrives.
        // Rebuilding the stat databases mutates state the render thread
        // reads under tryLockActorMap, so hold the same lock while
        // swapping. Safe here: every onDataUpdate fires after the session
        // has released the lock.
        if (auto* session = logManager_->getSession()) {
            auto actorMapLock = session->lockActorMap();
            stats_->refresh();
        }
        if (auto* session = logManager_->getSession()) {
            std::lock_guard<std::mutex> lock(snapshotMutex_);
            cachedSnapshot_ = session->getSnapshot();
        }

        // First update after an attach: if the log we just loaded is a
        // finished session (nothing streaming into "Current" yet), snap
        // to its most recent segment so the newest log's data shows on
        // open instead of an empty meter.
        if (autoSelectNewestPending_) {
            selectNewestSegment();
        }
    });

    // A finished pull is not frozen into a historical view: the live view
    // keeps showing it until the next pull starts, and switching views
    // from this poll-thread callback could re-enter the lock poll() holds.

    // Hand finished pulls to whoever registered an interest. Nothing does in
    // the standalone build, so this costs a null check per pull there.
    logManager_->setOnPullEnd([this](const PullSegment& segment) {
        if (!overlay::hasPullEndHook()) return;

        auto* logSession = logManager_ ? logManager_->getSession() : nullptr;
        if (!logSession) return;

        overlay::firePullEnd(segment, logSession->getLogPath().string());
    });
}

void OverlayApplication::selectNewestSegment() {
    // Only auto-select once per attach, and never override a segment the
    // user already picked.
    if (!autoSelectNewestPending_ || selectedSegment_ != SEGMENT_CURRENT) {
        autoSelectNewestPending_ = false;
        return;
    }

    if (logManager_) {
        if (auto* session = logManager_->getSession()) {
            // Updates also arrive while the scan is still finding pulls. The
            // newest is only known at its end, so stay armed until then.
            if (session->isScanningSegments()) {
                return;
            }
            // If the session is actively streaming (WoW is writing right
            // now), "Current" already shows live data - leave it there and
            // stop trying.
            if (session->isInCombat() || session->resumesOpenPull()) {
                autoSelectNewestPending_ = false;
                return;
            }
        }
    }

    size_t historySize = 0;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        historySize = cachedSnapshot_.pullHistory.size();
    }
    if (historySize == 0) {
        // Nothing to select yet; the scan may still be finding segments.
        // Stay armed so a later update can pick the newest one.
        return;
    }

    // Newest segment is the last entry (history is oldest-first). For an
    // M+ run that's its "Overall"; for a raid it's the last boss pull.
    // Skip trailing "No combat" placeholders (abandoned keys) - there's
    // nothing to show in them, so land on the newest real segment instead.
    size_t newest = SIZE_MAX;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        const auto& hist = cachedSnapshot_.pullHistory;
        for (size_t i = hist.size(); i-- > 0;) {
            if (hist[i].segmentType != PullSegmentType::EmptyRun) {
                newest = i;
                break;
            }
        }
    }
    if (newest == SIZE_MAX) {
        // Every segment is an empty run - nothing worth auto-opening.
        autoSelectNewestPending_ = false;
        return;
    }
    selectedSegment_ = newest;
    viewMode_ = StatsViewMode::HistoricalPull;
    if (stats_) {
        stats_->selectHistoricalPull(newest);
    }
    autoSelectNewestPending_ = false;
}

void OverlayApplication::changeLogFolder(const std::filesystem::path& newFolder) {
    if (newFolder.empty()) return;

    std::error_code ec;
    if (!std::filesystem::is_directory(newFolder, ec)) return;

    // Nothing to do if the user re-picked the folder already being watched.
    if (!logsFolder_.empty() &&
        std::filesystem::equivalent(newFolder, logsFolder_, ec)) {
        return;
    }

    // Tear down the old watcher and stand a fresh one up on the new folder
    // the way launch does, so the meter reattaches without a restart. Clear
    // the stale snapshot so the old folder's numbers don't linger while the
    // new scan spins up.
    logManager_->stop();
    logsFolder_ = newFolder;
    saveLogsFolderSetting();
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        cachedSnapshot_ = LiveLogSession::Snapshot{};
    }
    selectedSegment_ = SEGMENT_CURRENT;

    if (!startWatching()) {
        AWOW_LOG_WARNING("OVERLAY", std::string("Failed to start monitoring: ") + logsFolder_.string());
    }
}

void OverlayApplication::processFrame() {
    window_->pollEvents();
    rememberWindowPlace();
    SettingsCache::instance().tick();
    takeSettingsFromApp();

    // System-wide lock toggle. Runs outside any ImGui frame because it
    // just consumes a flag set by the keyboard hook. The Ctrl+arrow /
    // Ctrl+Shift+L overlay-focus keys need an active ImGui frame, so
    // they run from renderUI().
    pumpGlobalHotkeyMessages();

    if (!vulkan_->beginFrame()) {
        return;  // Skip frame if swapchain needs recreation
    }

    // Render ImGui UI (includes drag handling via ImGui)
    renderUI();

    vulkan_->renderImGui();
    vulkan_->endFrame();
}

#ifdef _WIN32
namespace {
    // A low-level keyboard hook catches the global lock chord (Ctrl+Shift+L)
    // while the game has focus. RegisterHotKey would not work: GLFW's message
    // pump drains WM_HOTKEY without forwarding it.
    std::atomic<bool> g_hotkeyToggleRequested{false};
    HHOOK g_keyboardHook = nullptr;

    LRESULT CALLBACK keyboardHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
        if (nCode == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
            auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
            if (kb && kb->vkCode == 'L') {
                bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                if (ctrl && shift) {
                    g_hotkeyToggleRequested.store(true);
                }
            }
        }
        return CallNextHookEx(g_keyboardHook, nCode, wParam, lParam);
    }
}
#endif

void OverlayApplication::registerGlobalHotkeys() {
#ifdef _WIN32
    // WH_KEYBOARD_LL runs on this thread; the hook proc executes in the
    // context of whichever thread receives keyboard input, so we only
    // set a flag and let the main loop act on it. Failure is non-fatal.
    if (!g_keyboardHook) {
        g_keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardHookProc,
                                           GetModuleHandleW(nullptr), 0);
    }
#endif
}

void OverlayApplication::unregisterGlobalHotkeys() {
#ifdef _WIN32
    if (g_keyboardHook) {
        UnhookWindowsHookEx(g_keyboardHook);
        g_keyboardHook = nullptr;
    }
#endif
}

void OverlayApplication::pumpGlobalHotkeyMessages() {
#ifdef _WIN32
    // Consume the flag set by the low-level keyboard hook.
    if (g_hotkeyToggleRequested.exchange(false)) {
        if (window_) {
            window_->setClickThrough(!window_->isClickThrough());
        }
    }
#endif
}

void OverlayApplication::pollLocalHotkeys() {
    // Called from renderUI while a frame is being drawn, so a key fires once
    // per press. Works whenever the overlay has keyboard focus.

    // Escape closes whichever drill-down window is currently open.
    // Priority order: actor breakdown, avoidance, death - only closes
    // one per press so back-to-back windows don't all disappear at once.
    if (awlui::KeyPressed(ImGuiKey_Escape, /*repeat*/ false)) {
        if (breakdownPanel_ && breakdownPanel_->isOpen()) {
            breakdownPanel_->close();
        } else if (avoidanceBreakdownPanel_ && avoidanceBreakdownPanel_->isOpen()) {
            avoidanceBreakdownPanel_->close();
        } else if (deathRecapPanel_ && deathRecapPanel_->isOpen()) {
            deathRecapPanel_->close();
        }
    }

    // Ctrl+Left/Right cycles the current meter's view.
    if (!awlui::CtrlHeld()) return;
    if (awlui::KeyPressed(ImGuiKey_LeftArrow, /*repeat*/ false)) {
        cycleMeterView(-1);
    }
    if (awlui::KeyPressed(ImGuiKey_RightArrow, /*repeat*/ false)) {
        cycleMeterView(+1);
    }
    // The same chord handled in the window, for when another app has
    // claimed it globally. Needs the overlay to have focus.
    if (awlui::ShiftHeld() && awlui::KeyPressed(ImGuiKey_L, false)) {
        if (window_) window_->setClickThrough(!window_->isClickThrough());
    }
}

void OverlayApplication::cycleMeterView(int direction) {
    if (!meterPanel_) return;
    // Ordered list of the views we surface in the overlay. Matches the
    // per-panel dropdown so cycling and clicking end up on the same
    // things.
    static constexpr MeterViewType kCycleOrder[] = {
        MeterViewType::DamageDealt, MeterViewType::HealingDone,
        MeterViewType::DamageTaken, MeterViewType::DamageTakenBy,
        MeterViewType::FriendlyFire, MeterViewType::EnemyDamage,
        MeterViewType::Overhealing, MeterViewType::HealingTaken,
        MeterViewType::Absorbs, MeterViewType::EnemyHealing,
        MeterViewType::Dispels, MeterViewType::Interrupts,
        MeterViewType::CCBreaks, MeterViewType::Deaths,
        MeterViewType::Avoidance,
    };
    constexpr int count = static_cast<int>(sizeof(kCycleOrder) / sizeof(kCycleOrder[0]));

    auto& cfg = meterPanel_->getConfig();
    int idx = 0;
    for (int i = 0; i < count; ++i) {
        if (kCycleOrder[i] == cfg.view_type) { idx = i; break; }
    }
    idx = (idx + direction + count) % count;
    cfg.view_type = kCycleOrder[idx];
}

void OverlayApplication::updateModalAutoGrow() {
    if (!window_) return;

    // Room for the outer overlay's header row (drag handle, staleness
    // dot, lock toggle, segment/view combos) plus a small side pad for
    // modal margins. Anything above the modal has to fit here.
    constexpr int kHeaderPad = 100;
    constexpr int kSidePad = 40;

    // Look at each panel's measured size from its last render frame.
    // Zero means "hasn't rendered yet" - use a generous first-open
    // fallback so the initial frame isn't cramped. Once the modal
    // renders once, subsequent frames use the actual laid-out size.
    int wantW = 0;
    int wantH = 0;
    auto want = [&](ImVec2 measured, int fallbackW, int fallbackH) {
        int w = measured.x > 0 ? static_cast<int>(measured.x) : fallbackW;
        int h = measured.y > 0 ? static_cast<int>(measured.y) : fallbackH;
        if (w > wantW) wantW = w;
        if (h > wantH) wantH = h;
    };

    // Actor Breakdown needs the widest layout: chart on top, spell
    // table (415px fixed columns + stretch Spell column + row scrollbar)
    // and a 280px sidebar side by side, plus header + footer. First
    // open uses 1600x1000 so nothing clips before the panel has been
    // measured; subsequent frames follow the true size.
    if (breakdownPanel_ && breakdownPanel_->isOpen()) {
        want(breakdownPanel_->getLastMeasuredSize(), 1600, 1000);
    }
    if (avoidanceBreakdownPanel_ && avoidanceBreakdownPanel_->isOpen()) {
        want(avoidanceBreakdownPanel_->getLastMeasuredSize(), 900, 650);
    }
    if (deathRecapPanel_ && deathRecapPanel_->isOpen()) {
        want(deathRecapPanel_->getLastMeasuredSize(), 900, 650);
    }
    if (mobWeightPanel_ && mobWeightPanel_->isVisible()) {
        want(mobWeightPanel_->getLastMeasuredSize(), 540, 500);
    }
    if (phaseEditorPanel_ && phaseEditorPanel_->isVisible()) {
        // Fixed target, not the live measured size: the editor window is
        // AlwaysAutoResize, so feeding its measured size back into the OS
        // grow made the two chase each other and jitter every frame. A
        // fixed roomy target lets the OS window settle once while the
        // auto-sizing editor floats inside it.
        want(ImVec2(0, 0), 620, 620);
    }
    if (settingsOpen_) {
        // Small popup; make sure the OS window has room even if the user
        // shrank it below the settings window's footprint.
        want(ImVec2(settingsMeasuredW_, settingsMeasuredH_), 420, 360);
    }

    bool wantsBig = (wantW > 0);

    // First transition: save current geometry.
    if (wantsBig && !modalGrowActive_) {
        window_->getPosition(savedWindowX_, savedWindowY_);
        window_->getSize(savedWindowW_, savedWindowH_);
        modalGrowActive_ = true;
    }

    if (wantsBig) {
        // Recompute target every frame so the OS window tracks the
        // modal size if the user drags to resize it.
        int newW = wantW + kSidePad;
        int newH = wantH + kHeaderPad;

        int newX = savedWindowX_;
        int newY = savedWindowY_;

        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (monitor) {
            int workX = 0, workY = 0, workW = 0, workH = 0;
            glfwGetMonitorWorkarea(monitor, &workX, &workY, &workW, &workH);
            if (workW > 0 && workH > 0) {
                // Cap at 95% of monitor work area.
                int maxW = (workW * 95) / 100;
                int maxH = (workH * 95) / 100;
                if (newW > maxW) newW = maxW;
                if (newH > maxH) newH = maxH;
                // Center each frame so growing the modal keeps it
                // visible on the primary monitor.
                newX = workX + (workW - newW) / 2;
                newY = workY + (workH - newH) / 2;
            }
        }

        // Only nudge the OS window when the size actually changed so
        // we're not fighting Windows over every frame.
        int curW = 0, curH = 0;
        window_->getSize(curW, curH);
        if (curW != newW || curH != newH) {
            window_->setSize(newW, newH);
            window_->setPosition(newX, newY);
        }
    } else if (modalGrowActive_) {
        // Transition: big -> small. Restore whatever the user had.
        if (savedWindowW_ > 0 && savedWindowH_ > 0) {
            window_->setSize(savedWindowW_, savedWindowH_);
            window_->setPosition(savedWindowX_, savedWindowY_);
        }
        modalGrowActive_ = false;
    }
}

void OverlayApplication::renderPullEndBanner() {
// A pull was analysed on a worker thread. Picked up here rather than
// there, so nothing touches the UI off the render thread.
    const auto banner = overlay::consumePullEndBanner();
    if (banner.ready) {
        pullBanner_ = banner;
        pullBannerUntil_ = awlui::Now() + 30.0;
    }

    if (pullBannerUntil_ > awlui::Now() && !pullBanner_.headline.empty()) {
        awlui::Banner(pullBanner_.favourable ? awlui::Status::Success : awlui::Status::Error,
                      pullBanner_.headline.c_str());
        if (!pullBanner_.detail.empty()) {
            awlui::Muted(pullBanner_.detail.c_str());
        }
    }
}

void OverlayApplication::renderSegmentSelector(const std::vector<PullSegment>& pullHistory) {
    // While the initial log scan runs, say so right in the segment
    // selector - segments stream into the list as they're found, so
    // the count ticking up doubles as a progress indicator
    bool scanningLog = false;
    if (logManager_) {
        if (auto* session = logManager_->getSession()) {
            scanningLog = session->isScanningSegments();
        }
    }

    if (scanningLog) {
        awlui::Spinner("");
        awlui::SameLineGap(4.0f);
    }

    std::string previewLabel = L("overlay.segment_current");
    if (scanningLog && selectedSegment_ == SEGMENT_CURRENT) {
        if (pullHistory.empty()) {
            previewLabel = L("overlay.scanning");
        } else {
            previewLabel = LF("overlay.scanning_found_fmt", pullHistory.size());
        }
    } else if (selectedSegment_ < pullHistory.size()) {
        // Oldest first, numbered as in the list below
        previewLabel = "#" + std::to_string(selectedSegment_ + 1) + " " + pullHistory[selectedSegment_].label;
    }

    const float s = awlui::Scale();
    awlui::MenuButton("##Segment", previewLabel.c_str(), awlui::TextRole::Label, 220.0f * s);
    if (awlui::BeginMenuPopup("##Segment")) {
        awlui::MenuItemSpec live;
        live.label = L("overlay.segment_live");
        live.checked = selectedSegment_ == SEGMENT_CURRENT;
        if (awlui::MenuItem(live)) {
            selectedSegment_ = SEGMENT_CURRENT;
            viewMode_ = StatsViewMode::CurrentPull;
            stats_->clearHistoricalPullSelection();
        }

        if (!pullHistory.empty()) {
            awlui::MenuSeparator();

            // One segment's row. Shared by the M+ runs' segments and the
            // standalone raid boss pulls.
            auto drawSegmentRow = [&](size_t idx, size_t displayNum) {
                const auto& pull = pullHistory[idx];

                // An abandoned key has no combat to show - a greyed row that
                // can't be picked, a marker that the run happened
                awlui::MenuItemSpec row;
                if (pull.segmentType == PullSegmentType::EmptyRun) {
                    row.label = L("overlay.no_log_writes");
                    row.enabled = false;
                    awlui::PushId(static_cast<int>(idx));
                    awlui::MenuItem(row);
                    awlui::PopId();
                    return;
                }

                // Boss pulls in full colour, a dungeon's whole run in blue,
                // trash plainer
                const ImVec4 colour = pull.segmentType == PullSegmentType::DungeonOverall ? awlui::theme::Info
                                      : pull.segmentType == PullSegmentType::BossPull     ? awlui::theme::TextPrimary
                                                                                          : awlui::theme::TextSecondary;
                const std::string label = "#" + std::to_string(displayNum) + " " + pull.label +
                                          ((pull.isEncounter && pull.success) ? " *" : "");
                const std::string duration = pull.getDurationString();
                row.label = label.c_str();
                row.figure = duration.c_str();
                row.colour = &colour;
                row.checked = selectedSegment_ == idx;
                awlui::PushId(static_cast<int>(idx));
                if (awlui::MenuItem(row)) {
                    selectedSegment_ = idx;
                    viewMode_ = StatsViewMode::HistoricalPull;
                    stats_->selectHistoricalPull(idx);
                }
                awlui::PopId();
            };

            // Walk newest-first. M+ segments (dungeonName set) group under
            // one run per dungeonRunId; standalone raid boss pulls are rows
            // of their own. Segments keep newest-at-top order within their
            // run. Parsing stays lazy - a segment only parses when its row
            // is clicked (selectHistoricalPull).
            size_t displayNum = pullHistory.size();
            for (size_t i = 0; i < pullHistory.size(); ) {
                size_t idx = pullHistory.size() - 1 - i;
                const auto& head = pullHistory[idx];

                if (head.dungeonName.empty()) {
                    // Ungrouped (raid boss / trash without a run)
                    drawSegmentRow(idx, displayNum--);
                    ++i;
                    continue;
                }

                // Collect this run's contiguous span (walking backwards,
                // all rows sharing dungeonRunId sit together).
                uint32_t runId = head.dungeonRunId;
                size_t runCount = 0;
                while (i + runCount < pullHistory.size()) {
                    size_t j = pullHistory.size() - 1 - (i + runCount);
                    if (pullHistory[j].dungeonRunId != runId ||
                        pullHistory[j].dungeonName.empty()) {
                        break;
                    }
                    ++runCount;
                }

                // A run is "empty" (an abandoned key WoW wrote no combat
                // for) when every segment under it is an EmptyRun marker.
                bool runIsEmpty = true;
                for (size_t k = 0; k < runCount; ++k) {
                    size_t ci = pullHistory.size() - 1 - (i + k);
                    if (pullHistory[ci].segmentType != PullSegmentType::EmptyRun) {
                        runIsEmpty = false;
                        break;
                    }
                }

                // The run: "Algeth'ar Academy +12", its length at the right
                // (from dungeonEndTime_ms, nothing while live). An empty run
                // says there were no log writes and can't be opened.
                std::string header = head.dungeonName;
                if (head.keystoneLevel > 0) header += " +" + std::to_string(head.keystoneLevel);
                const int32_t runDur = (head.dungeonEndTime_ms > head.dungeonStartTime_ms)
                    ? head.dungeonEndTime_ms - head.dungeonStartTime_ms : 0;
                const std::string runFigure = runIsEmpty ? std::string(L("overlay.no_log_writes"))
                                              : runDur > 0 ? awlui::format::formatDuration(runDur)
                                                           : std::string();

                awlui::PushId(static_cast<int>(runId));
                if (i == 0 && !runIsEmpty) {
                    // The newest run is laid out in the menu, so the last
                    // pull is one click away
                    awlui::MenuCaption(header.c_str(), &awlui::theme::Info,
                                       runFigure.empty() ? nullptr : runFigure.c_str());
                    for (size_t k = 0; k < runCount; ++k) {
                        size_t childIdx = pullHistory.size() - 1 - (i + k);
                        drawSegmentRow(childIdx, displayNum - k);
                    }
                } else if (awlui::BeginSubMenu(header.c_str(), !runIsEmpty,
                                               runFigure.empty() ? nullptr : runFigure.c_str())) {
                    for (size_t k = 0; k < runCount; ++k) {
                        size_t childIdx = pullHistory.size() - 1 - (i + k);
                        drawSegmentRow(childIdx, displayNum - k);
                    }
                    awlui::EndSubMenu();
                }
                awlui::PopId();
                displayNum -= runCount;
                i += runCount;
            }
        }

        awlui::EndMenuPopup();
    }
    awlui::SameLine();  // put the panel's view combo on the same row
}

void OverlayApplication::renderUI() {
    // Grow the OS window when a drill-down modal is open so the modal
    // isn't clamped to the small at-a-glance meter size. Runs before
    // the ImGui frame is set up so the resize propagates into
    // DisplaySize the same frame.
    updateModalAutoGrow();

    // The overlay fills its OS window as a page. A page stays behind the
    // panels (mob weights, breakdowns, phase editor) when the user clicks
    // the meter - those are windows of their own and stay on top once open.
    // Its body is an area with the usual window padding.
    awlui::BeginPage("##Overlay", awlui::theme::scrim(0.94f));
    awlui::MoveTo(awlui::PageOrigin());
    awlui::BeginArea("##OverlayBody", awlui::PageSize(), ImVec2(8.0f, 8.0f));

    // Overlay-focus hotkeys (Ctrl+Left/Right cycles views,
    // Ctrl+Shift+L fallback lock toggle). Runs here, inside a frame.
    pollLocalHotkeys();

    renderPullEndBanner();

    // Drag handle at top - a hit area that moves the OS window
    awlui::HitArea("##DragHandle", ImVec2(awlui::Available().x, 16.0f));

    // Drag against the absolute desktop cursor (see screenCursor). Both the
    // window position and the cursor anchor are captured once at click; each
    // frame the window moves by how far the desktop cursor travelled since.
    // Because the anchor is in desktop space, moving the window doesn't shift
    // it, so there's no feedback and no accumulating jitter.
    static int dragStartWinX = 0, dragStartWinY = 0;
    static double dragStartCurX = 0.0, dragStartCurY = 0.0;

    if (awlui::LastItemActive()) {
        if (awlui::MouseClicked()) {
            window_->getPosition(dragStartWinX, dragStartWinY);
            screenCursor(dragStartCurX, dragStartCurY);
        }

        double curX = 0.0, curY = 0.0;
        if (screenCursor(curX, curY)) {
            window_->setPosition(dragStartWinX + static_cast<int>(curX - dragStartCurX),
                                 dragStartWinY + static_cast<int>(curY - dragStartCurY));
        }
    }

    // Show drag cursor hint
    if (awlui::LastItemHovered()) {
        awlui::SetMouseShape(awlui::MouseShape::Move);
    }

    // Close the overlay
    if (awlui::IconButton("overlay_close", awlui::icons::Close, L("overlay.close"), false)) {
        glfwSetWindowShouldClose(window_->getWindow(), GLFW_TRUE);
    }

    awlui::SameLine();

    // Staleness indicator (compact)
    auto secondsSinceWrite = logManager_ ? logManager_->getSecondsSinceLastWrite() : std::chrono::seconds(0);
    staleness_->renderCompact(secondsSinceWrite);

    awlui::SameLine();

    // Lock toggle. The top row holds only close, the staleness dot and this
    // toggle; the segment and view selectors are on the second row so the
    // top bar never overflows.
    //
    // The button's screen rect goes to OverlayWindow so it stays clickable
    // while the rest of the overlay passes clicks through to the game,
    // which is the only way back out of click-through mode.
    if (controls_ && window_) {
        bool isLocked = window_->isClickThrough();
        int btnRect[4] = {0, 0, 0, 0};
        controls_->renderLockToggle(isLocked, [this](bool locked) {
            if (window_) window_->setClickThrough(locked);
        }, btnRect);

        int winX = 0, winY = 0;
        window_->getPosition(winX, winY);
        window_->setInteractiveRect(
            btnRect[0] + winX, btnRect[1] + winY,
            btnRect[2] + winX, btnRect[3] + winY);
    }

    // Mob weighting editor toggle - live runs can tune weights without
    // switching back to the main app
    awlui::SameLine();
    const bool weightsOpen = mobWeightPanel_ && mobWeightPanel_->isVisible();
    if (awlui::IconButton("mobweights", awlui::icons::Weights, L("common.mob_weights"), weightsOpen)) {
        if (mobWeightPanel_) mobWeightPanel_->toggleVisible();
    }

    // Phase editor button + selector, sitting next to the mob-weight
    // button on the top row. The meter body suppresses its own copy
    // (setPhaseControlsExternal) so these are the only ones shown. Only
    // appears for boss segments, which is when the panel has phases.
    if (meterPanel_ && meterPanel_->getShowPhaseControls()) {
        awlui::SameLine();
        const bool editorOpen = phaseEditorPanel_ && phaseEditorPanel_->isVisible();
        if (awlui::IconButton("overlay_phase_editor", awlui::icons::Phases, L("phases.title"), editorOpen)) {
            meterPanel_->requestPhaseEditor();
        }

        if (meterPanel_->hasPhases()) {
            std::vector<const char*> phaseNames;
            phaseNames.reserve(meterPanel_->phaseCount() + 1);
            phaseNames.push_back(L("meter.phase_all"));
            for (int i = 0; i < meterPanel_->phaseCount(); ++i) {
                phaseNames.push_back(meterPanel_->phaseLabel(i));
            }
            int current = meterPanel_->getSelectedPhase() + 1;  // slot 0 = all
            awlui::SameLine();
            awlui::NextItemWidth(96.0f * awlui::Scale());
            if (awlui::Combo("##OverlayPhaseFilter", &current,
                             phaseNames.data(),
                             static_cast<int>(phaseNames.size()))) {
                meterPanel_->selectPhase(current - 1);
            }
        }
    }

    // Settings button - opens the window with the log-folder and language
    // controls. The gear is drawn, so the font needs no glyph for it.
    awlui::SameLine();
    if (awlui::IconButton("overlay_settings", awlui::icons::Gear, L("common.settings"), settingsOpen_)) {
        settingsOpen_ = !settingsOpen_;
    }

    awlui::Gap();

    // Second row: segment selector, drawn just before the meter content.
    // The panel's own view-type selector renders on the same line right
    // after this via SameLine at the top of renderEmbeddedContent.
    std::vector<PullSegment> pullHistory;
    PullSegment currentPull;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        pullHistory = cachedSnapshot_.pullHistory;
        currentPull = cachedSnapshot_.currentPull;
    }

    renderSegmentSelector(pullHistory);

    // Refresh class-color spec ids and the selected segment's phase
    // list before the meter renders. Both read the snapshot under their
    // own locks, so they're safe outside the ActorMap lock below.
    syncSpecColors();
    updatePhases();

    // Meter panel content (embedded, no separate window)
    if (stats_ && logManager_) {
        auto* session = logManager_->getSession();
        if (session) {
            // The ActorMap is being modified on another thread, so show a
            // spinner and skip the meter this frame.
            if (session->isParsingInProgress()) {
                awlui::Spinner(L("overlay.parsing"));
            } else {
                auto actorMapLock = session->tryLockActorMap();
                if (!actorMapLock.owns_lock()) {
                    // A parse started between the flag check and the lock
                    awlui::Spinner(L("overlay.parsing"));
                } else {
                    // After the startup scan there are segments but no data;
                    // a segment is only parsed once it is selected
                    const auto* combatDb = stats_->getCombatDatabase();
                    bool hasSegments = !pullHistory.empty() || !currentPull.label.empty();
                    bool hasCombatData = combatDb && !combatDb->empty();

                    if (hasSegments && !hasCombatData && selectedSegment_ == SEGMENT_CURRENT) {
                        awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextSecondary, L("overlay.select_segment"));
                        awlui::Muted(L("overlay.wait_for_events"));
                    } else {
                        // Get time range for current view mode
                        auto [startTime, endTime] = stats_->getTimeRange(viewMode_);
                        uint32_t currentTime_ms = static_cast<uint32_t>(std::max(0, endTime));

                        // Make a thread-safe local copy of guidToName and
                        // spellIdToName. Both are needed by the meter render
                        // path - spell names come straight from the combat
                        // log's own name field, so drill-downs read correctly
                        // in the client's locale without needing a
                        // SpellDataTable binary loaded in overlay mode.
                        std::unordered_map<std::string, std::string> guidToNameCopy;
                        std::unordered_map<uint32_t, std::string> spellIdToNameCopy;
                        {
                            std::lock_guard<std::mutex> lock(snapshotMutex_);
                            guidToNameCopy = cachedSnapshot_.guidToName;
                            spellIdToNameCopy = cachedSnapshot_.spellIdToName;
                        }

                        // Build string_view map from guidToNameCopy for render functions
                        std::unordered_map<std::string_view, std::string_view> guidToNameView;
                        for (const auto& [guid, name] : guidToNameCopy) {
                            guidToNameView.emplace(std::string_view(guid), std::string_view(name));
                        }

                        // The live data can still hold what came before this
                        // pull, so times are counted from the pull's own start
                        meterPanel_->setPullStart(startTime > 0 ? startTime : -1);
                        if (deathRecapPanel_) deathRecapPanel_->setPullStart(std::max(startTime, 0));

                        // Render meter content directly (skip tab bar and time mode in overlay)
                        meterPanel_->renderEmbeddedContent(
                            combatDb,
                            stats_->getDispelDatabase(),
                            colorGen_,
                            guidToNameView,
                            currentTime_ms,
                            nullptr,  // iconLoader
                            &guidToNameCopy,  // Fallback for names not in position events
                            stats_->getDeathDatabase(),
                            stats_->getResourceDatabase(),
                            stats_->getAuraDatabase(),
                            stats_->getAbsorbDatabase(),
                            stats_->getAvoidanceDatabase(),
                            startTime,  // Filter start time for segment filtering
                            endTime,    // Filter end time for segment filtering
                            &spellIdToNameCopy  // Overlay spell-name fallback
                        );

                        // Handle death / avoidance row clicks. Both meters
                        // set clickedActor_ (not breakdownRequest_) so we
                        // route them here rather than through the actor
                        // breakdown panel path below.
                        if (auto clickedGuid = meterPanel_->getClickedActor()) {
                            auto viewType = meterPanel_->getConfig().view_type;

                            if (viewType == MeterViewType::Deaths && deathRecapPanel_) {
                                auto* deathDb = stats_->getDeathDatabase();
                                if (deathDb) {
                                    // All of the actor's deaths, so the
                                    // modal can switch between them
                                    auto deathPtrs = deathDb->getPlayerDeaths();
                                    std::vector<DeathEvent> actorDeaths;
                                    std::string actorName;
                                    for (const auto* death : deathPtrs) {
                                        if (death->actor_guid == *clickedGuid) {
                                            if (actorName.empty()) actorName = death->actor_name;
                                            actorDeaths.push_back(*death);
                                        }
                                    }
                                    if (actorName.empty()) {
                                        auto it = guidToNameCopy.find(*clickedGuid);
                                        if (it != guidToNameCopy.end()) actorName = it->second;
                                    }
                                    deathRecapPanel_->open(
                                        *clickedGuid, actorName, std::move(actorDeaths), INT32_MAX);
                                }
                            }
                            else if (viewType == MeterViewType::Avoidance && avoidanceBreakdownPanel_) {
                                auto* avoidanceDb = stats_->getAvoidanceDatabase();
                                if (avoidanceDb && !avoidanceDb->empty()) {
                                    int32_t dbMin = avoidanceDb->getMinTimestamp();
                                    int32_t dbMax = avoidanceDb->getMaxTimestamp();
                                    int32_t windowStart = startTime > 0 ? startTime : dbMin;
                                    int32_t windowEnd = (endTime > 0 && endTime != INT32_MAX)
                                        ? endTime : dbMax;
                                    auto breakdown = avoidanceDb->getBreakdownForTarget(
                                        *clickedGuid, windowStart, windowEnd);

                                    // Resolve a display name for the modal header.
                                    std::string targetName;
                                    auto nameIt = guidToNameCopy.find(*clickedGuid);
                                    if (nameIt != guidToNameCopy.end()) {
                                        targetName = nameIt->second;
                                    } else {
                                        targetName = clickedGuid->substr(0, 16);
                                    }
                                    uint32_t windowMs = (windowEnd > windowStart)
                                        ? static_cast<uint32_t>(windowEnd - windowStart)
                                        : 0;
                                    avoidanceBreakdownPanel_->open(
                                        *clickedGuid, targetName, breakdown, windowMs);
                                }
                            }
                            meterPanel_->clearClickedActor();
                        }

                        if (meterPanel_->consumeMobWeightsRequest() && mobWeightPanel_) {
                            mobWeightPanel_->setVisible(true);
                        }

                        // Handle actor row click to open the full breakdown
                        // panel - same chart + spell table + drag-to-select
                        // time filter as the main app. Metric picked from
                        // the meter's current view so damage/heal/taken all
                        // route to the right query.
                        if (auto request = meterPanel_->getBreakdownRequest()) {
                            if (breakdownPanel_) {
                                breakdownPanel_->open(
                                    request->actorGuid,
                                    breakdownMetricFor(meterPanel_->getConfig().view_type));
                            }
                            meterPanel_->clearBreakdownRequest();
                        }

                        // Render death recap modal (if open)
                        if (deathRecapPanel_) {
                            deathRecapPanel_->render(
                                combatDb,
                                stats_->getResourceDatabase(),
                                colorGen_,
                                guidToNameView,
                                nullptr,  // iconLoader (not available in overlay)
                                &guidToNameCopy,
                                &spellIdToNameCopy,
                                stats_->getAuraDatabase(),
                                &SettingsCache::instance().get().trackedDefensiveSpellIds
                            );
                        }

                        // The breakdown the replay draws, over the meter's
                        // window: the segment, or the phase picked in it
                        if (breakdownPanel_ && breakdownPanel_->isOpen()) {
                            BreakdownTime time;
                            time.fromMs = meterPanel_->shownFromMs();
                            time.toMs = meterPanel_->shownToMs();
                            const int32_t dbMin = combatDb->getMinTimestamp();
                            const int32_t dbMax = combatDb->getMaxTimestamp();
                            time.pullStartMs = std::max(startTime > 0 ? startTime : dbMin, 0);
                            time.pullEndMs = (endTime > 0 && endTime != INT32_MAX) ? endTime : dbMax;
                            time.nowMs = static_cast<int32_t>(currentTime_ms);
                            time.label = meterPanel_->timeLabel();
                            time.viewName = L(UIMeterPanel::viewNameKey(meterPanel_->getConfig().view_type));
                            time.leaveOutSpells = meterPanel_->leavesOutSpells();
                            BreakdownSources sources;
                            sources.combat = combatDb;
                            sources.avoidance = stats_->getAvoidanceDatabase();
                            sources.colorGen = colorGen_;
                            sources.guidToName = &guidToNameView;
                            sources.combatGuidToName = &guidToNameCopy;
                            sources.spellNames = &spellIdToNameCopy;
                            breakdownPanel_->render(sources, time, BreakdownPlace{});
                            breakdownPanel_->consumeSeek();   // no playhead to move here
                            breakdownPanel_->consumeWholePull();
                        }

                        // Render avoidance drill-down modal (if open).
                        // Uses the pre-computed AvoidanceBreakdown so it
                        // survives DB refreshes between frames.
                        if (avoidanceBreakdownPanel_) {
                            avoidanceBreakdownPanel_->render(
                                guidToNameView,
                                nullptr,  // iconLoader
                                &guidToNameCopy,
                                &spellIdToNameCopy
                            );
                        }
                    }
                }
            }
        } else {
            awlui::Muted(L("overlay.waiting_for_log"));
        }
    }

    // Mob weighting editor - same panel the main app uses, fed from the
    // live combat database. Rendered outside the meter block so it stays
    // usable while a parse is in flight.
    if (mobWeightPanel_ && mobWeightPanel_->isVisible() && stats_) {
        std::unordered_map<std::string, std::string> weightGuidToName;
        {
            std::lock_guard<std::mutex> lock(snapshotMutex_);
            weightGuidToName = cachedSnapshot_.guidToName;
        }
        mobWeightPanel_->render(stats_->getCombatDatabase(), &weightGuidToName);

        if (mobWeightPanel_->consumeWeightsChanged()) {
            if (const auto* db = stats_->getCombatDatabase()) {
                db->refreshTargetWeights();
            }
            // The meter caches its ranked stats, so nudge it to re-aggregate
            // with the new weights this frame rather than on the next tick.
            if (meterPanel_) meterPanel_->invalidateStatsCache();
            // Write through immediately so the main app sees the edit
            // and nothing is lost if the overlay is closed abruptly
            SettingsCache::instance().flush();
        }
    }

    // Boss phase editor - the meter's "+" button toggles it. Only
    // reachable for boss segments (the phase controls are hidden
    // otherwise, so the button can't be clicked).
    if (meterPanel_ && phaseEditorPanel_) {
        if (meterPanel_->consumePhaseEditorRequest()) {
            phaseEditorPanel_->toggleVisible();
        }
    }

    // "Starts a new phase here" from the breakdown table's row menu
    // funnels through SpellContextMenu just like the main app. Apply
    // it to the current boss encounter and persist.
    if (SpellContextMenu::hasPendingPhaseRequest()) {
        auto phaseRequest = SpellContextMenu::consumePhaseRequest();
        if (currentPhaseEncounterId_ != 0 && phaseRequest.spellId != 0) {
            if (phaseRequest.add) {
                PhaseSettings::instance().addRule(currentPhaseEncounterId_, phaseRequest.spellId);
            } else {
                PhaseSettings::instance().removeRule(currentPhaseEncounterId_, phaseRequest.spellId);
            }
            auto& cache = SettingsCache::instance();
            cache.get().phaseSettingsJson = PhaseSettings::instance().toJson();
            cache.markDirty();
            cache.flush();
        }
    }

    if (phaseEditorPanel_ && phaseEditorPanel_->isVisible() && stats_) {
        PhaseEditorData editorData = buildPhaseEditorData();
        phaseEditorPanel_->render(editorData);
        if (phaseEditorPanel_->consumeRulesChanged()) {
            // Edits are already saved by the panel; write through so the
            // main app sees them and rebuild happens next frame via
            // updatePhases()
            SettingsCache::instance().flush();
        }
    }

    // Settings popup - log folder + language picker. Same top-of-z-order
    // treatment as the other panels since the meter window doesn't bring
    // itself to front on focus.
    renderSettingsWindow();

    // The overlay can be dragged from any empty spot, not just the strip at
    // the top, which is easy to miss. This runs after every item is
    // submitted so the hover checks are accurate; a drag starting on a
    // control is left to the control.
    {
        static bool draggingFromBody = false;
        static int bodyDragWinX = 0, bodyDragWinY = 0;
        static double bodyDragCurX = 0.0, bodyDragCurY = 0.0;

        if (!draggingFromBody) {
            if (awlui::BackgroundClicked()) {
                draggingFromBody = true;
                window_->getPosition(bodyDragWinX, bodyDragWinY);
                screenCursor(bodyDragCurX, bodyDragCurY);
            }
        } else if (awlui::MouseDown()) {
            // Move by how far the desktop cursor travelled since the click,
            // in absolute desktop space, so moving the window can't feed
            // back into the delta (see the drag-handle note above).
            double curX = 0.0, curY = 0.0;
            if (screenCursor(curX, curY)) {
                window_->setPosition(bodyDragWinX + static_cast<int>(curX - bodyDragCurX),
                                     bodyDragWinY + static_cast<int>(curY - bodyDragCurY));
            }
        } else {
            draggingFromBody = false;
        }
    }

    awlui::EndArea();
    awlui::EndPage();
}

void OverlayApplication::renderSettingsWindow() {
    if (!settingsOpen_) return;

    // The languages the overlay can actually render. The built-in font
    // covers Latin + Cyrillic only, so Korean and Chinese are left off
    // (they'd draw as empty boxes). Each entry shows its native name.
    struct LanguageChoice {
        Locale locale;
        const char* nativeName;
    };
    // Native names as UTF-8. Hex escapes are split into separate string
    // literals where a letter follows (e.g. "...\xA7" "ais") so the
    // compiler doesn't fold the trailing letter into the hex escape.
    static const LanguageChoice kLanguages[] = {
        {Locale::en_US, "English"},
        {Locale::de_DE, "Deutsch"},
        {Locale::fr_FR, "Fran\xC3\xA7" "ais"},       // Français
        {Locale::es_MX, "Espa\xC3\xB1" "ol"},        // Español
        {Locale::pt_BR, "Portugu\xC3\xAA" "s"},      // Português
        {Locale::ru_RU, "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9"},  // Русский
    };
    constexpr int kLanguageCount = static_cast<int>(sizeof(kLanguages) / sizeof(kLanguages[0]));

    const float s = awlui::Scale();
    ImVec2 min;
    ImVec2 max;
    if (awlui::BeginToolWindow(L("common.settings"), &settingsOpen_, ImVec2(420.0f * s, 380.0f * s), false, &min, &max,
                               "overlaysettings")) {
        const float width = max.x - min.x;
        const float labelWidth = 120.0f * s;
        awlui::MoveTo(min);

        // --- Log folder ---
        const std::string folderText = logsFolder_.string();
        awlui::PathRowSpec folder;
        folder.label = L("settings.log_folder");
        folder.path = folderText.c_str();
        folder.emptyText = "-";
        folder.buttonLabel = L("settings.change_log_folder");
        folder.labelWidth = labelWidth;
        if (awlui::PathRow("##log_folder", folder, width)) {
#ifdef _WIN32
            std::filesystem::path picked =
                showFolderPickerDialog(L"Select WoW Combat Log Folder");
            // A cancelled picker or an invalid/same folder is a no-op.
            changeLogFolder(picked);
#endif
        }

        // --- Language ---
        int current = 0;
        Locale active = LocalizationManager::instance().getLocale();
        for (int i = 0; i < kLanguageCount; ++i) {
            if (kLanguages[i].locale == active) {
                current = i;
                break;
            }
        }

        const char* items[kLanguageCount];
        for (int i = 0; i < kLanguageCount; ++i) {
            items[i] = kLanguages[i].nativeName;
        }

        awlui::FormRowSpec language;
        language.label = L("settings.language");
        language.labelWidth = labelWidth;
        const awlui::FormRowFrame languageRow = awlui::FormRow(language, width);
        awlui::BeginRowValue(languageRow);
        awlui::NextItemWidth(std::min(languageRow.valueWidth, 200.0f * s));
        if (awlui::Combo("##OverlayLanguage", &current, items, kLanguageCount)) {
            Locale chosen = kLanguages[current].locale;
            LocalizationManager::instance().setLocale(chosen);
            // Persist the manual choice so it survives a restart.
            SettingsCache::instance().get().locale =
                LocalizationManager::getLocaleCode(chosen);
            SettingsCache::instance().markDirty();
            SettingsCache::instance().flush();
        }
        awlui::EndRowValue();

        // --- Tracked defensives ---
        awlui::Gap(12.0f * s);
        awlui::SectionCaption(L("settings.tracked_defensives"), nullptr, awlui::theme::TextMuted, width);
        awlui::Hint(L("settings.tracked_defensives_hint"));
        awlui::Gap(4.0f * s);

        auto& tracked = SettingsCache::instance().get().trackedDefensiveSpellIds;
        bool trackedChanged = false;

        // Each id as a chip with a remove cross. Show the log-learned name
        // when we have one so the list is readable.
        std::vector<std::string> labels;
        labels.reserve(tracked.size());
        for (uint32_t id : tracked) {
            std::string label = "#" + std::to_string(id);
            if (auto* session = logManager_ ? logManager_->getSession() : nullptr) {
                const auto& names = session->getSpellNameMap();
                auto it = names.find(id);
                if (it != names.end() && !it->second.empty()) {
                    label = it->second + "  (#" + std::to_string(id) + ")";
                }
            }
            labels.push_back(std::move(label));
        }
        std::vector<const char*> labelPtrs;
        labelPtrs.reserve(labels.size());
        for (const auto& label : labels) labelPtrs.push_back(label.c_str());

        const awlui::TagListResult edit =
            awlui::TagList("##tracked_defensives", labelPtrs.data(), static_cast<int>(labelPtrs.size()),
                           trackedDefInput_, sizeof(trackedDefInput_), L("settings.add_spell_id"), L("common.add"),
                           width);
        if (edit.removed >= 0 && edit.removed < static_cast<int>(tracked.size())) {
            tracked.erase(tracked.begin() + edit.removed);
            trackedChanged = true;
        }
        if (edit.added) {
            uint32_t id = static_cast<uint32_t>(strtoul(trackedDefInput_, nullptr, 10));
            if (id > 0 && std::find(tracked.begin(), tracked.end(), id) == tracked.end()) {
                tracked.push_back(id);
                trackedChanged = true;
            }
            trackedDefInput_[0] = '\0';
        }

        if (trackedChanged) {
            SettingsCache::instance().markDirty();
            SettingsCache::instance().flush();
            applyTrackedDefensives();  // start capturing the new set right away
        }

        awlui::MoveTo(ImVec2(min.x, max.y - awlui::theme::ControlHeight * s));
        awlui::StripButton closeButton;
        closeButton.label = L("btn.close");
        closeButton.variant = awlui::ButtonVariant::Ghost;
        if (awlui::ButtonRow("##overlay_settings_footer", &closeButton, 1, width) == 0) {
            settingsOpen_ = false;
        }

        // Laid-out size for the overlay's window auto-grow.
        const ImVec2 sz = awlui::ToolWindowSize();
        settingsMeasuredW_ = sz.x;
        settingsMeasuredH_ = sz.y;
    }
    awlui::EndToolWindow();
}

bool OverlayApplication::screenCursor(double& x, double& y) const {
    // Absolute desktop cursor position: window origin + cursor within the
    // client area. This is invariant while dragging - as the window moves
    // under a still mouse, the window origin rises by exactly what the
    // in-client cursor falls, so the sum doesn't move. Anchoring a drag to
    // this instead of ImGui's window-relative GetMousePos (which shifts
    // with the window and feeds back) is what stops the drag jitter.
    if (!window_ || !window_->getWindow()) return false;
    int winX = 0, winY = 0;
    window_->getPosition(winX, winY);
    double curX = 0.0, curY = 0.0;
    glfwGetCursorPos(window_->getWindow(), &curX, &curY);
    x = winX + curX;
    y = winY + curY;
    return true;
}

void OverlayApplication::syncSpecColors() {
    // Copy any new player specs out of the snapshot into the persistent
    // store, then hand the store's stable string_views to the color
    // generator. Doing this every frame is cheap (a handful of players)
    // and idempotent; cacheSpecId ignores repeats.
    std::unordered_map<std::string, uint16_t> specs;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        specs = cachedSnapshot_.guidToSpecId;
    }
    for (const auto& [guid, specId] : specs) {
        auto [it, inserted] = specIdStore_.try_emplace(guid, specId);
        if (inserted || it->second != specId) {
            it->second = specId;
        }
        colorGen_->cacheSpecId(std::string_view(it->first), it->second);
    }
}

void OverlayApplication::updatePhases() {
    if (!meterPanel_) return;

    // Resolve the selected segment's encounter id and pull window.
    // Phases only make sense on boss pulls (a segment carrying an
    // ENCOUNTER_START id); trash / M+ trash segments hide the phase UI.
    PullSegment selected;
    bool haveSegment = false;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        if (selectedSegment_ == SEGMENT_CURRENT) {
            selected = cachedSnapshot_.currentPull;
            haveSegment = true;
        } else if (selectedSegment_ < cachedSnapshot_.pullHistory.size()) {
            selected = cachedSnapshot_.pullHistory[selectedSegment_];
            haveSegment = true;
        }
    }

    uint32_t encounterId = (haveSegment && selected.isEncounter) ? selected.encounterId : 0;
    currentPhaseEncounterId_ = encounterId;
    // The breakdown context menu's "starts a new phase here" reads the
    // encounter id from here.
    SpellContextMenu::setCurrentEncounterId(encounterId);

    if (encounterId == 0) {
        meterPanel_->setShowPhaseControls(false);
        meterPanel_->setPhases({});
        return;
    }
    meterPanel_->setShowPhaseControls(true);

    // The meter window the overlay filters is on the same clock the
    // live capture uses (log-relative for the current pull, segment-
    // relative for a re-parsed historical pull). getTimeRange gives
    // that window for the active view mode.
    auto [startTime, endTime] = stats_->getTimeRange(viewMode_);
    currentPullStart_ms_ = startTime;
    currentPullEnd_ms_ = (endTime == INT32_MAX)
        ? (stats_->getCombatDatabase() ? stats_->getCombatDatabase()->getMaxTimestamp() : startTime)
        : endTime;

    const auto* rules = PhaseSettings::instance().rulesFor(encounterId);
    if (!rules) {
        meterPanel_->setPhases({});
        return;
    }

    // Live capture: first casts by spell id, emotes by cleaned text.
    std::unordered_map<uint32_t, LiveFirstCast> firstCasts;
    std::vector<EmoteEvent> emotes;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        firstCasts = cachedSnapshot_.firstCasts;
        emotes = cachedSnapshot_.emotes;
    }

    phase::RuleInputs inputs;
    inputs.pullStart_ms = currentPullStart_ms_;
    inputs.pullEnd_ms = currentPullEnd_ms_;
    inputs.firstCastTime = [&firstCasts](uint32_t spellId) -> std::optional<int32_t> {
        auto it = firstCasts.find(spellId);
        if (it != firstCasts.end()) return it->second.time_ms;
        return std::nullopt;
    };
    inputs.firstEmoteTime = [&emotes](std::string_view text) -> std::optional<int32_t> {
        for (const auto& e : emotes) {
            if (e.text == text) return e.timestamp_ms;
        }
        return std::nullopt;
    };

    auto resolved = phase::resolvePhases(*rules, inputs);
    std::vector<MeterPhase> phases;
    phases.reserve(resolved.size());
    for (auto& p : resolved) {
        phases.push_back(MeterPhase{std::move(p.label), p.start_ms, p.end_ms});
    }
    meterPanel_->setPhases(std::move(phases));
}

PhaseEditorData OverlayApplication::buildPhaseEditorData() {
    PhaseEditorData data;
    data.encounterId = currentPhaseEncounterId_;
    data.ruleInputs.pullStart_ms = currentPullStart_ms_;
    data.ruleInputs.pullEnd_ms = currentPullEnd_ms_;

    std::unordered_map<uint32_t, LiveFirstCast> firstCasts;
    std::vector<EmoteEvent> emotes;
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        firstCasts = cachedSnapshot_.firstCasts;
        emotes = cachedSnapshot_.emotes;
    }

    // Resolvers so the "-> 2:30 / not reached" column works
    data.ruleInputs.firstCastTime = [firstCasts](uint32_t spellId) -> std::optional<int32_t> {
        auto it = firstCasts.find(spellId);
        if (it != firstCasts.end()) return it->second.time_ms;
        return std::nullopt;
    };
    data.ruleInputs.firstEmoteTime = [emotes](std::string_view text) -> std::optional<int32_t> {
        for (const auto& e : emotes) {
            if (e.text == text) return e.timestamp_ms;
        }
        return std::nullopt;
    };

    // Distinct hostile casts, time-sorted, as candidate split points
    for (const auto& [spellId, cast] : firstCasts) {
        if (cast.hostile_source) {
            data.casts.push_back({spellId, cast.time_ms, cast.spell_name});
        }
    }
    std::sort(data.casts.begin(), data.casts.end(),
              [](const PhaseEditorData::CastRow& a, const PhaseEditorData::CastRow& b) {
                  return a.time_ms < b.time_ms;
              });

    // Emote rows, time-sorted (the snapshot copy is already sorted)
    for (const auto& e : emotes) {
        data.emotes.push_back({e.timestamp_ms, e.source_name, e.text});
    }

    return data;
}

void OverlayApplication::loadSettings() {
    // Mob weighting is configured in the main app; the overlay reads
    // the saved weights so live meters discount the same mobs. The
    // weight cache rebuilds on every stats refresh, so this only needs
    // to happen once at launch.
    MobWeightSettings::instance().fromJson(
        SettingsCache::instance().get().mobWeightSettingsJson);

    // Boss phase rules are per-encounter and shared with the main app
    // through the same settings file, so the overlay loads them the
    // same way. Edits flush back through SettingsCache::flush().
    PhaseSettings::instance().fromJson(
        SettingsCache::instance().get().phaseSettingsJson);
}

void OverlayApplication::saveSettings() {
    rememberWindowPlace();
    SettingsCache::instance().flush();
}

void OverlayApplication::takeSettingsFromApp() {
    for (const std::string& name : awow::takeSettingsFromOtherProgram()) {
        if (name == "locale") {
            if (auto locale = LocalizationManager::parseLocale(SettingsCache::instance().get().locale)) {
                LocalizationManager::instance().setLocale(overlayDisplayableLocale(*locale));
            }
        } else if (name == "trackedDefensiveSpellIds") {
            applyTrackedDefensives();
        } else if (name == "mobWeightSettingsJson") {
            if (const auto* db = stats_ ? stats_->getCombatDatabase() : nullptr) db->refreshTargetWeights();
            if (meterPanel_) meterPanel_->invalidateStatsCache();
        }
    }
}

void OverlayApplication::restoreWindowPlace() {
    const auto& saved = SettingsCache::instance().get();
    if (saved.overlayWidth <= 0) return;
    // Only where the strip the window is dragged by still lands on a screen
    // with room to grab it; a monitor unplugged since leaves it where the
    // system puts it
    constexpr int kGrab = 40;
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        glfwGetMonitorWorkarea(monitors[i], &x, &y, &w, &h);
        const int left = std::max(saved.overlayX, x);
        const int right = std::min(saved.overlayX + saved.overlayWidth, x + w);
        const bool topOnScreen = saved.overlayY >= y && saved.overlayY + kGrab <= y + h;
        if (topOnScreen && right - left >= kGrab) {
            window_->setPosition(saved.overlayX, saved.overlayY);
            return;
        }
    }
}

void OverlayApplication::rememberWindowPlace() {
    if (!window_ || !window_->isValid()) return;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    window_->getPosition(x, y);
    window_->getSize(width, height);
    if (width <= 0 || height <= 0) return;  // minimised
    auto& settings = SettingsCache::instance().get();
    if (settings.overlayX == x && settings.overlayY == y && settings.overlayWidth == width &&
        settings.overlayHeight == height) {
        return;
    }
    settings.overlayX = x;
    settings.overlayY = y;
    settings.overlayWidth = width;
    settings.overlayHeight = height;
    SettingsCache::instance().markDirty();
}

// Helper functions for command-line parsing

bool isOverlayModeRequested(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--overlay") == 0 || strcmp(argv[i], "-o") == 0) {
            return true;
        }
    }
    return false;
}

bool isOverlayModeRequested(int argc, wchar_t* argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--overlay") == 0 || wcscmp(argv[i], L"-o") == 0) {
            return true;
        }
    }
    return false;
}

std::filesystem::path getLogsFolderFromArgs(int argc, char* argv[]) {
    for (int i = 1; i < argc - 1; ++i) {
        if (strcmp(argv[i], "--logs") == 0 || strcmp(argv[i], "-l") == 0) {
            return std::filesystem::path(argv[i + 1]);
        }
    }
    return {};
}

std::filesystem::path getLogsFolderFromArgs(int argc, wchar_t* argv[]) {
    for (int i = 1; i < argc - 1; ++i) {
        if (wcscmp(argv[i], L"--logs") == 0 || wcscmp(argv[i], L"-l") == 0) {
            return std::filesystem::path(argv[i + 1]);
        }
    }
    return {};
}

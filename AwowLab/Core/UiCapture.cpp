#if AWOWLAB_UI_CAPTURE

#include "UiCapture.h"
#include "AbilityPreview/BossPreviewScreen.h"
#include "Progress/ProgressScreen.h"
#include "Core/Plan/PlanFight.h"
#include "Core/Plan/PlanFile.h"
#include "Core/FrameProfiler.h"
#include "AwlUI/Layout.h"
#include "MobWeightSettings.h"
#include "Application.h"
#include "PngWriter.h"
#include "CurrentEncounter.h"
#include "DebugConfig.h"
#include "EncounterDataLoader.h"
#include "ErrorLogger.h"
#include "LocalizationManager.h"
#include "LogSession.h"
#include "SpellNameDatabase.h"
#include "UnifiedSettings.h"
#include "Utils/ExecutablePath.h"
#include "Database/OutputWriter.h"
#include "Parser/Include/Encounter/EncounterSegment.h"
#include "UIManager/include/Core/UIManager.h"
#include "UIManager/include/Core/ImGuiManager.h"
#include "UIManager/include/Core/ImGuiItemLog.h"
#include "UIManager/include/Core/MapVisualizer.h"
#include "UIManager/include/Core/NoteIconOverlay.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "UIManager/include/Core/UIWindowManager.h"
#include "UIManager/include/Core/SnapshotSaveResult.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"
#include "UIManager/include/UI/Panels/Combat/UIMeterPanel.h"
#include "UIManager/include/UI/Panels/Combat/UIActorBreakdownPanel.h"
#include "UIManager/include/Playback/PlaybackController.h"
#include "UIManager/include/UI/SpellIconLoader.h"
#include "UIManager/include/UI/Panels/Navigation/UIEncounterSelector.h"
#include "UIManager/include/UI/Panels/Navigation/UILandingPage.h"
#include "warcraftlogs_manager/include/Auth/UserOAuthClient.h"
#include "warcraftlogs_manager/include/Storage/ResponseCache.h"
#include "FightIndex.h"
#include "WarcraftLogsSession.h"
#include "UIManager/include/UI/Panels/WarcraftLogs/UIWarcraftLogsPanel.h"
#include "Benchmark/BenchmarkSession.h"
#include "Benchmark/BenchmarkStore.h"
#include "Benchmark/SpellClassification.h"
#include "Parser/Include/Parser/SpecializationColors.h"
#include "UIManager/include/PlayAlong/UIPlayerSelector.h"
#include "UIManager/include/PlayAlong/PlayAlongKeybindSettings.h"
#include "UIManager/include/UI/Panels/WarcraftLogs/UISpendConfirm.h"
#include "UIManager/include/UI/Benchmark/ReportContextBuilder.h"
#include "UIManager/include/UI/Benchmark/UIBenchmarkReportCard.h"
#include "UIManager/include/UI/Benchmark/UIClassificationReview.h"
#include "UIManager/include/UI/Benchmark/UIMentorPreview.h"
#include "UIManager/include/UI/Benchmark/UIPrepareWizard.h"
#include "UIManager/include/UI/ActorAppearanceSettings.h"
#include "UIManager/include/UI/Panels/MapNotes/MapNotesPanel.h"
#include "Database/AnalysisPackage/PackageBuilder.h"
#include "Settings/SettingsBackup.h"
#include "Settings/WclSettings.h"
#include "Settings/SettingsExportManager.h"
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <ctime>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

namespace ui_capture {
namespace {

// Frames drawn before a capture so layout, fonts and fades settle
constexpr int kSettleFrames = 8;
// Longest wait for spell icons decoding in the background
constexpr int kMaxIconWaitFrames = 120;
// Frames a step waits for the item it clicks to appear
constexpr int kMaxFindFrames = 30;
// Fixed ImGui time step, so anything animated lands on the same frame
constexpr float kSecondsPerFrame = 1.0f / 30.0f;
// The replay screens show the fight this far in, paused
constexpr double kReplayPosition = 0.3;
// A memory cycle scrubs the fight in this many stops, then plays a little
constexpr int kCycleStops = 40;
constexpr int kCyclePlayFrames = 30;
// Frames drawn on the landing page after each return, before measuring
constexpr int kCycleLandingFrames = 20;

// Capture runs are read on the console as much as in the log file. Logged
// as a warning: an error would open the app's error popup over the next screen.
void reportError(const std::string& message) {
    AWOW_LOG_WARNING("CAPTURE", message);
    std::cerr << "UI capture: " << message << std::endl;
}

void reportInfo(const std::string& message) {
    AWOW_LOG_INFO("CAPTURE", message);
    std::cout << "UI capture: " << message << std::endl;
}

// Panel: a screen of its own drawn by a step's callback, such as a picker
// or the report card, over the test log's first encounter
enum class Stage { Landing, Encounters, Replay, Loading, Panel };

class Driver;

// How many fights the cache the page was given holds
size_t gLandingCachedCount = 0;

// One thing done to the UI before a screen is captured
struct Step {
    enum class Kind { Call, Click, RightClick, Hover, ClickPoint, Scroll, Key };
    Kind kind = Kind::Call;
    std::function<void(Driver&)> call;
    // Item targets: the item's text and, optionally, part of its window's name
    std::function<std::string()> label;
    std::string window;
    std::function<std::optional<ImVec2>(Driver&)> where;
    int button = 0;
    float wheel = 0.0f;
    ImGuiKey key = ImGuiKey_None;
};

struct Screen {
    const char* name;  // area__what, also the file name
    const char* description;
    Stage stage;
    std::vector<Step> steps;
};

// Step helpers, so the table below reads as a list of actions

Step call(std::function<void(Driver&)> fn) {
    Step step;
    step.kind = Step::Kind::Call;
    step.call = std::move(fn);
    return step;
}

// Clicks the item whose text (the part before any "##") is the string for
// a localisation key, looked up when the step runs
Step clickKey(const char* key, std::string window = {}) {
    Step step;
    step.kind = Step::Kind::Click;
    step.label = [key]() { return std::string(L(key)); };
    step.window = std::move(window);
    return step;
}

// Clicks an item by its text as it reads in English, or by its whole label
// ("##" part included) for unlabelled items such as icon buttons. Prefer
// clickKey where the text has a key.
Step click(std::string text, std::string window = {}) {
    Step step;
    step.kind = Step::Kind::Click;
    step.label = [text]() { return text; };
    step.window = std::move(window);
    return step;
}

Step rightClick(std::string text, std::string window = {}) {
    Step step = click(std::move(text), std::move(window));
    step.kind = Step::Kind::RightClick;
    return step;
}

// Leaves the mouse over an item, for sub-menus that open on hover
Step hover(std::string text, std::string window = {}) {
    Step step = click(std::move(text), std::move(window));
    step.kind = Step::Kind::Hover;
    return step;
}

// Clicks a point rather than an item, such as somewhere on the map
Step clickPoint(std::function<std::optional<ImVec2>(Driver&)> where, int button = 0) {
    Step step;
    step.kind = Step::Kind::ClickPoint;
    step.where = std::move(where);
    step.button = button;
    return step;
}

Step rightClickPoint(std::function<std::optional<ImVec2>(Driver&)> where) {
    return clickPoint(std::move(where), 1);
}

// Turns the mouse wheel over an item; negative scrolls down
Step scroll(std::string text, float wheel, std::string window = {}) {
    Step step = click(std::move(text), std::move(window));
    step.kind = Step::Kind::Scroll;
    step.wheel = wheel;
    return step;
}

// Presses and releases a key, for shortcuts
Step press(ImGuiKey key) {
    Step step;
    step.kind = Step::Kind::Key;
    step.key = key;
    return step;
}

// Brings a window to the front without clicking into it
Step focus(std::string window) {
    return call([window](Driver&) { ImGui::SetWindowFocus(window.c_str()); });
}

std::vector<Step> toolsMenu(const char* key) {
    return {clickKey("common.tools", "##SceneBar"), clickKey(key)};
}

// A panel opened the way a user opens it: from the bar's Panels menu, or
// Tools for the windows that change settings
std::vector<Step> viewMenu(const char* key) {
    const std::string_view k = key;
    if (k == "menu.spells" || k == "common.mob_weights_more") {
        return toolsMenu(key);
    }
    return {click("Panels*", "##SceneBar"), clickKey(key)};
}

// Settings from the bar's gear, on one of its tabs
std::vector<Step> settingsTab(const char* key) {
    return {clickKey("common.settings", "##SceneBar"), clickKey(key, "awl.settings")};
}

std::vector<Step> operator+(std::vector<Step> first, const std::vector<Step>& second) {
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

std::vector<Step> operator+(std::vector<Step> first, Step second) {
    first.push_back(std::move(second));
    return first;
}

std::string displayText(const std::string& label) {
    const size_t hashes = label.find("##");
    return hashes == std::string::npos ? label : label.substr(0, hashes);
}

std::string areaOf(const std::string& name) {
    const size_t split = name.find("__");
    return split == std::string::npos ? name : name.substr(0, split);
}

class Driver {
public:
    Driver(UIManager& ui, const Options& options)
        : ui_(ui)
        , renderer_(*ui.getRendererForCapture())
        , options_(options) {}

    int run(const std::vector<const Screen*>& screens);

    MapVisualizer* replay() { return replay_; }
    UILandingPage* landing() { return landing_.get(); }

    void setLocale(Locale locale) {
        LocalizationManager::instance().setLocale(locale);
        SpellNameDatabase::instance().setSpellNameLocale(locale);
    }

    // Draws one frame of whatever stage is up
    bool frame();

    // What the loading screen says while it is up
    void setLoading(std::string message, float progress) {
        loadingMessage_ = std::move(message);
        loadingProgress_ = progress;
    }

    // What a Panel screen draws each frame
    void showPanel(std::function<void()> draw, VulkanRenderer::BeforeUi before = {}) {
        panel_ = std::move(draw);
        beforePanel_ = std::move(before);
    }
    VulkanRenderer& renderer() { return renderer_; }
    bool settle();
    bool capture(const Screen& screen);

    // The test log's first encounter, parsed once, and who played in it
    const ExtractedData* panelEvents();
    std::vector<PlayAlong::PlayerInfo> roster();

    // The benchmark session with a reference from the test log: Reference
    // has its spells still to rule on, Compared has them ruled and the same
    // player compared against it. Steps only go forward, so screens that
    // want rulings pending come first in the table.
    enum class Bench { None, Reference, Compared };
    bool benchmark(Bench level);
    void writePackage();
    // A live watch of several pulls: the test pull compared again with its
    // damage scaled per pull (0 for a pull that couldn't be compared), the
    // way tools/analysis/replay-live-log.py varies looped pulls
    void liveSession(const std::vector<double>& damageScales) {
        auto& session = benchmark::BenchmarkSession::instance();
        session.clearLivePulls();
        const int32_t length = CurrentEncounter::instance().getDurationMs();
        int number = 0;
        for (double scale : damageScales) {
            ++number;
            if (scale <= 0.0) {
                session.recordSkippedLivePull(number, length, false, L("benchmark.skip_no_pick"));
                continue;
            }
            ExtractedData pull = *panelEvents();
            for (auto& event : pull.combatEvents) {
                if (event.event_type != CombatEventType::DamageDealt) continue;
                event.amount = static_cast<int64_t>(event.amount * scale);
                event.effective_amount = static_cast<int64_t>(event.effective_amount * scale);
            }
            session.compareAgainst(pull, benchPlayer_.guid, benchPlayer_.name);
            session.recordLivePull(number, length, false);
        }
    }
    // The player with a spec who cast most in the test log, and their spells
    // by how often they were cast
    PlayAlong::PlayerInfo busiestPlayer(std::vector<std::pair<uint32_t, int>>* spells = nullptr) {
        std::unordered_map<std::string, std::unordered_map<uint32_t, int>> casts;
        for (const auto& cast : panelEvents()->spellCastEvents) ++casts[cast.actor_guid][cast.spell_id];
        PlayAlong::PlayerInfo who;
        int most = -1;
        for (const auto& player : roster()) {
            int total = 0;
            for (const auto& [spell, count] : casts[player.guid]) total += count;
            if (player.specId != 0 && total > most) {
                most = total;
                who = player;
            }
        }
        if (who.guid.empty()) {
            reportError("No player with a spec in the test log");
            return who;
        }
        if (spells) {
            spells->assign(casts[who.guid].begin(), casts[who.guid].end());
            std::sort(spells->begin(), spells->end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        }
        return who;
    }

    // Play Along's setup over the replay, as Tools > Play along opens it;
    // on the busiest player's keys when `keys`
    void playAlongSetup(bool keys) {
        if (!replay_) return;
        const PlayAlong::PlayerInfo who = busiestPlayer();
        if (!replay_->openPlayAlongSetup(who.name, CurrentEncounter::instance().getName(),
                                         keys ? who.guid : std::string())) {
            reportError("The test pull has no players to play along as");
        }
    }

    // Play Along on the replay as the player with the most casts, with keys
    // 1 to 6 on their six most cast spells, at the capture's time. With
    // countdown, the play button has just been pressed.
    void playAlong(bool countdown) {
        if (!replay_) return;
        std::vector<std::pair<uint32_t, int>> spells;
        const PlayAlong::PlayerInfo who = busiestPlayer(&spells);
        if (who.guid.empty()) return;
        PlayAlong::PlayAlongKeybindSettings keybinds;
        std::unordered_set<uint32_t> used;
        for (size_t i = 0; i < spells.size(); ++i) {
            used.insert(spells[i].first);
            if (i < 6) keybinds.setKeybind(spells[i].first, {static_cast<int>(ImGuiKey_1) + static_cast<int>(i)});
        }
        keybinds.setUsedSpells(used);
        replay_->startPlayAlong(who.guid, who.name, keybinds);
        replay_->setCurrentTime(replayTime_);
        if (countdown) replay_->play();
    }
    void compareWithRulingsPending() {
        benchmark::BenchmarkSession::instance().compareAgainst(*panelEvents(), benchPlayer_.guid, benchPlayer_.name);
    }
    SpellIconLoader* icons() { return renderer_.getSpellIconLoader(); }

private:
    int runCycles();
    bool cycleOnce(bool firstCycle);
    bool showLandingForCycle();
    bool runScreen(const Screen& screen);
    bool runStep(const Screen& screen, const Step& step);
    bool clickAt(ImVec2 at, int button);
    const imgui_item_log::Item* findItem(const std::string& label, const std::string& window) const;
    void dumpItems(const Screen& screen) const;
    // The encounter --encounter picked, kept inside the log's count
    size_t encounterIndex(size_t count) const {
        if (count == 0) return 0;
        return std::min(static_cast<size_t>(options_.encounter), count - 1);
    }

    bool enterStage(Stage stage);
    bool loadReplay();
    bool loadReport(const std::string& pull, EncounterSegment& encounter, ExtractedData& data);
    bool loadPlan(const std::filesystem::path& file, EncounterSegment& encounter);
    void resetReplay();
    void resetImGuiState();

    UIManager& ui_;
    VulkanRenderer& renderer_;
    const Options& options_;

    Stage stage_ = Stage::Landing;
    std::unique_ptr<UILandingPage> landing_;
    std::string loadingMessage_;
    float loadingProgress_ = -1.0f;

    // The landing page browses reports through this. It points at a folder
    // that does not exist, so the page looks as it does before any report
    // was fetched and the real WarcraftLogs cache is never read. A screen
    // that wants cached reports would point it at a fixture folder instead.
    warcraftlogs::ResponseCache reportCache_{
        std::filesystem::temp_directory_path() / "awowlab-ui-capture-no-reports"};

public:
    // This build's own cache of fetched reports, read only, for screens of
    // the cache browser with real reports in it
    void useBuildReportCache() {
        if (!buildCache_) {
            buildCache_ = std::make_unique<warcraftlogs::ResponseCache>(
                std::filesystem::path(awow::getExecutableDirectory()) / "wcl_cache");
        }
        if (landing_) {
            landing_->setResponseCache(buildCache_.get());
            gLandingCachedCount = landing_->getCachedFightCount();
            // And the fight index this build's runs have written, as of now
            FightIndex index((std::filesystem::path(awow::getExecutableDirectory()) / "User Settings" /
                              "fight_index.json").string());
            index.load();
            const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            landing_->setRecentFightsForCapture(index.sources(), now, gLandingCachedCount);
        }
    }

private:
    std::unique_ptr<warcraftlogs::ResponseCache> buildCache_;

    std::unique_ptr<LogSession> log_;
    std::unique_ptr<UIEncounterSelector> selector_;

    // Kept alive while the replay shows them
    ExtractedData replayData_;
    std::optional<fight_plan::PlannedFight> planned_;    // when the replay is a plan's; replayData_ points into its names
    DatabaseBundle replayBundle_;
    MapVisualizer* replay_ = nullptr;
    int32_t replayTime_ = 0;
    std::vector<ImGuiID> windowOrder_;

    std::ofstream index_;

    std::function<void()> panel_;
    VulkanRenderer::BeforeUi beforePanel_;
    ExtractedData panelData_;
    bool panelDataLoaded_ = false;
    Bench bench_ = Bench::None;
    PlayAlong::PlayerInfo benchPlayer_;
};

// As the app does once an encounter is picked
void publishEncounter(const EncounterSegment& encounter) {
    auto& current = CurrentEncounter::instance();
    current.set(encounter.encounterName, encounter.encounterId,
                static_cast<uint16_t>(encounter.difficultyId), 0,
                encounter.endTimestamp_ms - encounter.startTimestamp_ms);
    current.setKill(encounter.isSuccess);
    if (encounter.isMythicPlus()) {
        current.setMythicPlusInfo(encounter.keystoneLevel);
    }
}

struct MemoryUse {
    size_t workingSet = 0;
    size_t privateBytes = 0;
    // Bytes the CRT heap has handed out and not had back; Debug CRT only
    size_t heap = 0;
};

MemoryUse memoryUse() {
    MemoryUse use;
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof(counters))) {
        use.workingSet = counters.WorkingSetSize;
        use.privateBytes = counters.PrivateUsage;
    }
#ifdef _DEBUG
    _CrtMemState state;
    _CrtMemCheckpoint(&state);
    use.heap = state.lSizes[_NORMAL_BLOCK] + state.lSizes[_CLIENT_BLOCK];
#endif
    return use;
}

std::string megabytes(size_t bytes) {
    std::ostringstream text;
    text.setf(std::ios::fixed);
    text.precision(1);
    text << static_cast<double>(bytes) / (1024.0 * 1024.0);
    return text.str();
}

std::optional<ImVec2> viewportPoint(float x, float y) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    return ImVec2(viewport->Pos.x + viewport->Size.x * x, viewport->Pos.y + viewport->Size.y * y);
}

// Floor away from the players and clear of the panels and the band: in the
// area between the bar and the band, wherever the band's height leaves it
std::optional<ImVec2> emptyMapSpot(Driver&) {
    ImVec2 max;
    const ImVec2 min = awlui::ToolWindowArea(&max);
    if (max.y <= min.y) return viewportPoint(0.62f, 0.62f);
    return ImVec2(min.x + (max.x - min.x) * 0.62f, min.y + (max.y - min.y) * 0.72f);
}

std::optional<ImVec2> playerOnMap(Driver& driver) {
    if (!driver.replay()) return std::nullopt;
    driver.replay()->lookAtPlayersForCapture();
    return driver.replay()->playerScreenPosition();
}

// The middle of the first item drawn whose label has `part` in it, in a
// window whose name has `window` in it: cells whose ids change per run
std::function<std::optional<ImVec2>(Driver&)> itemWith(std::string window, std::string part) {
    return [window, part](Driver&) -> std::optional<ImVec2> {
        for (const auto& item : imgui_item_log::items()) {
            if (!item.visible || item.window.find(window) == std::string::npos) continue;
            if (item.label.find(part) == std::string::npos) continue;
            return ImVec2((item.min.x + item.max.x) * 0.5f, (item.min.y + item.max.y) * 0.5f);
        }
        return std::nullopt;
    };
}

// Meter 1 set to a view, as its view menu would
Step meterView(MeterViewType view) {
    return call([view](Driver& driver) {
        UIWindowManager* windows = driver.replay() ? driver.replay()->getWindowManager() : nullptr;
        if (windows && windows->getMeterPanel1()) windows->getMeterPanel1()->getConfig().view_type = view;
    });
}

// Meter 1 open, whatever the layout left it as. The Panels menu would
// toggle it, and Beginner opens it already.
Step showMeter1() {
    return call([](Driver& driver) {
        UIWindowManager* windows = driver.replay() ? driver.replay()->getWindowManager() : nullptr;
        if (windows && windows->getMeterPanel1()) windows->getMeterPanel1()->setVisible(true);
    });
}

// Something done to the open breakdown, the way a user would reach it
Step onBreakdown(std::function<void(UIActorBreakdownPanel&, UIMeterPanel&)> fn) {
    return call([fn](Driver& driver) {
        UIWindowManager* windows = driver.replay() ? driver.replay()->getWindowManager() : nullptr;
        if (windows && windows->getBreakdownPanel() && windows->getMeterPanel1()) {
            fn(*windows->getBreakdownPanel(), *windows->getMeterPanel1());
        }
    });
}

// Meter 1's top row opened into its breakdown
std::vector<Step> topBreakdown() {
    return {showMeter1(), click("##line", "awl.meter1")};
}

// The replay at its first moment, where Up to now has nothing yet
Step replayAtStart() {
    return call([](Driver& driver) {
        if (MapVisualizer* replay = driver.replay()) {
            replay->setCurrentTime(replay->getPlaybackController()->getMinTime());
        }
    });
}

Step selectPlayer() {
    return clickPoint(playerOnMap);
}

// A note placed on the ground at a spot on the screen; a marker or a circle
Step addNoteAt(std::function<std::optional<ImVec2>(Driver&)> where, bool marker) {
    return call([where, marker](Driver& driver) {
        if (!driver.replay()) return;
        if (const auto at = where(driver)) driver.replay()->addNoteAtForCapture(*at, marker);
    });
}

// A note placed at a spot and its menu opened there in the same frame, so a
// camera still settling can't move the note from under the mouse
Step noteMenuAt(std::function<std::optional<ImVec2>(Driver&)> where, bool marker) {
    return call([where, marker](Driver& driver) {
        if (!driver.replay()) return;
        if (const auto at = where(driver)) {
            driver.replay()->addNoteAtForCapture(*at, marker);
            driver.replay()->openNoteMenuForCapture(*at);
        }
    });
}

// The boss cast nearest after the playhead on the band
std::optional<ImVec2> bossCastOnBand(Driver& driver) {
    UIWindowManager* windows = driver.replay() ? driver.replay()->getWindowManager() : nullptr;
    return windows ? windows->bossCastPointForCapture() : std::nullopt;
}

// Everything the game's data says, in the boss preview
Step advancedDetails() {
    return call([](Driver&) { SettingsCache::instance().get().advancedSpellDetails = true; });
}

// The mouse over the first map note's icon
Step pointAtNoteIcon() {
    return call([](Driver&) {
        if (const auto at = NoteIconOverlay::pointForCapture()) ImGui::GetIO().AddMousePosEvent(at->first, at->second);
    });
}

// Lets two frames pass, for hover delays (a submenu's dwell, a tooltip's wait)
Step pause() {
    return call([](Driver&) {});
}

// The frame profiler shown, as Ctrl+Shift+P shows it
Step profilerOn() {
    return call([](Driver&) { perf::setEnabled(true); });
}

std::vector<Step> waitFrames(int count) {
    std::vector<Step> steps;
    for (int i = 0; i < count; ++i) steps.push_back(pause());
    return steps;
}

// One logged error, the way a parse problem arrives
Step logExampleError() {
    return call([](Driver&) {
        AWOW_LOG_ERROR("PARSER", "12 lines near 0:41 could not be read (SPELL_EMPOWER_END: 29 fields, expected 31).");
        AWOW_LOG_ERROR("ICONS", "No icon for spell 1246949 (Arcane Fissure); a blank square is drawn in its place.");
    });
}

Step onWindows(std::function<void(UIWindowManager&)> fn) {
    return call([fn](Driver& driver) {
        UIWindowManager* windows = driver.replay() ? driver.replay()->getWindowManager() : nullptr;
        if (windows) fn(*windows);
    });
}

// The mouse over the `nth` item (from 0) drawn last frame with this label,
// for labels several rows share, such as a shape in each role's row
Step hoverNth(std::string label, int nth) {
    return call([label, nth](Driver&) {
        int seen = 0;
        for (const imgui_item_log::Item& item : imgui_item_log::items()) {
            if (item.label != label) continue;
            if (seen++ != nth) continue;
            ImGui::GetIO().AddMousePosEvent((item.min.x + item.max.x) * 0.5f, (item.min.y + item.max.y) * 0.5f);
            return;
        }
    });
}

// Healers on Star and a few looks of the user's own, so rows say Yours
Step someLookChanges(bool perUnit) {
    return onWindows([perUnit](UIWindowManager& w) {
        ActorAppearanceSettings& look = w.getAppearanceSettings();
        look.getRoleDefaults().healerShape = ActorShape::Star;
        if (!perUnit) return;
        look.setClassColour("DeathKnight", 0.47f, 0.63f, 1.0f);
        AppearanceOverride older;
        older.shape = ActorShape::Diamond;
        look.setSpecOverride(64, older);
    });
}

// A settings file to load: everything but the mob weights, saved now
Step chooseBackupFile() {
    return call([](Driver&) {
        auto& manager = SettingsExportManager::instance();
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "AwowLab capture" / "Ardinn raid settings.json";
        manager.exportToFile(path.string(), {"actor_appearance", "nameplate_settings", "facing_indicator",
                                             "spell_assignments", "boss_timers", "ui_layout"});
        settings_backup::SettingsBackup::instance().choose(path.string());
    });
}

// Every glyph the menus draw, at the menus' size and larger
void drawGlyphSheet() {
    const float s = awlui::Scale();
    awlui::BeginPage("##glyph_sheet", awlui::theme::Surface2);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = awlui::PageOrigin();
    const float sizes[2] = {18.0f, 32.0f};
    for (int row = 0; row < 2; ++row) {
        const float size = sizes[row] * s;
        const float y = origin.y + (60.0f + 80.0f * static_cast<float>(row)) * s;
        for (int i = 0; i < 8; ++i) {
            awlui::icons::MarkerGlyph(draw, ImVec2(origin.x + (60.0f + 56.0f * static_cast<float>(i)) * s, y), size,
                                      static_cast<awlui::theme::MarkerKind>(i));
        }
        for (int i = 0; i < 4; ++i) {
            awlui::icons::ShapeGlyph(draw, ImVec2(origin.x + (560.0f + 56.0f * static_cast<float>(i)) * s, y),
                                     size * 20.0f / 18.0f, static_cast<awlui::icons::ShapeKind>(i),
                                     ImGui::GetColorU32(awlui::theme::TextSecondary));
        }
        awlui::icons::Warning(draw, ImVec2(origin.x + 800.0f * s, y - size * 0.5f), size,
                              ImGui::GetColorU32(awlui::theme::Warn));
    }
    awlui::EndPage();
}

// --- awlui showcase --------------------------------------------------------------
// The pieces the next screens are built from, on the colours they will sit
// on: a page in Surface0 holding cards in a tool window's Surface1. Sample
// data is fixed; labels come from the language files where a key exists, so
// the German pages show real lengths.
namespace showcase {

namespace T = awlui::theme;
using awlui::TextRole;

// A key's text without the colon some older keys end with
std::string label(const char* key) {
    std::string text = L(key);
    while (!text.empty() && (text.back() == ':' || text.back() == ' ')) text.pop_back();
    return text;
}

struct State {
    // Forms
    float iconSize = 28.0f;
    float radius = 8.0f;
    float opacity = 70.0f;
    bool facing = true;
    bool ortho = true;
    int pattern = 3;
    int actorShape = 2;
    int noteShape = 0;
    ImVec4 colour = ImVec4(0.96f, 0.55f, 0.73f, 1.0f);
    ImVec4 slots[4] = {ImVec4(0.25f, 0.62f, 1.0f, 1.0f), ImVec4(0, 0, 0, 0), ImVec4(0, 0, 0, 0), ImVec4(0, 0, 0, 0)};
    int32_t interval = 3;
    int32_t lead = 65000;
    int timing = 0;
    float followSpeed = 4.0f;
    float offsetX = 2.5f;
    int32_t coneAngle = 400;
    float rotation = 45.0f;
    int32_t ripples = 3;
    int healerShape = 3;
    float scale = 1.2f;
    float disabled = 0.5f;
    // Lists
    int page = 2;
    bool spellChecks[3] = {true, true, false};
    bool open[2] = {true, true};
    bool places[5][6] = {{true, true, false, true, false, true},
                         {true, false, false, true, true, false},
                         {false, false, true, false, false, true},
                         {true, true, true, true, false, false},
                         {false, true, false, false, true, false}};
    char tag[16] = "";
    // Time
    int who = 0;
    int32_t yards = 8;
    int sentenceShape = 0;
    int32_t seconds = 6;
};

State& state() {
    static State s;
    return s;
}

// A card in a tool window's colour with a caption at its top; returns where
// its content starts
ImVec2 card(ImVec2 min, ImVec2 size, const char* title) {
    const float s = awlui::Scale();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    awlui::FillRect(min, max, T::Surface1, T::RadiusCard * s);
    awlui::StrokeRect(min, max, T::BorderSubtle, T::RadiusCard * s);
    const float pad = 16.0f * s;
    awlui::TextAt(ImVec2(min.x + pad, min.y + 12.0f * s), TextRole::Caption, title, size.x - pad * 2.0f);
    return ImVec2(min.x + pad, min.y + 12.0f * s + awlui::LineHeight(TextRole::Caption) + 12.0f * s);
}

void sliderRow(const std::string& text, const char* id, float* value, float lo, float hi, const char* fmt,
               float width, const char* help = nullptr, const char* hint = nullptr, int indent = 0) {
    awlui::FormRowSpec row;
    row.label = text.c_str();
    row.help = help;
    row.hint = hint;
    row.indent = indent;
    const awlui::FormRowFrame frame = awlui::FormRow(row, width);
    awlui::BeginRowValue(frame);
    awlui::SliderSpec spec;
    spec.lo = lo;
    spec.hi = hi;
    spec.fmt = fmt;
    spec.width = std::min(frame.valueWidth, 320.0f * awlui::Scale());
    awlui::SliderFloat(id, value, spec);
    awlui::EndRowValue();
}

void numberRow(const std::string& text, const char* id, int32_t* value, const awlui::NumberSpec& spec, float width,
               const char* error = nullptr, int indent = 0) {
    awlui::FormRowSpec row;
    row.label = text.c_str();
    row.error = error;
    row.indent = indent;
    const awlui::FormRowFrame frame = awlui::FormRow(row, width);
    awlui::BeginRowValue(frame);
    awlui::NumberField(id, value, spec, 150.0f * awlui::Scale());
    awlui::EndRowValue();
}

// Every control in a form row
void controlRows(float width) {
    State& st = state();
    const float s = awlui::Scale();
    awlui::FormSection(label("wizard.step.visual").c_str(), width);
    sliderRow(L("nameplate.last_cast_icon_size"), "##icon_size", &st.iconSize, 16.0f, 48.0f, "%.0f px", width);
    sliderRow(L("wizard.shape.radius"), "##radius", &st.radius, 1.0f, 40.0f, "%.1f yd", width);
    sliderRow(L("facing.opacity"), "##opacity", &st.opacity, 10.0f, 100.0f, "%.0f%%", width);

    {
        awlui::FormRowSpec row;
        const std::string text = L("settings.hub.facing");
        row.label = text.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, std::max(18.0f, awlui::LineHeight(TextRole::Body)));
        awlui::Toggle(L("facing.enabled"), &st.facing);
        awlui::EndRowValue();
    }
    {
        awlui::FormRowSpec row;
        const std::string text = L("camera.orthographic");
        row.label = text.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, std::max(16.0f, awlui::LineHeight(TextRole::Body)));
        awlui::Checkbox("##ortho", &st.ortho);
        awlui::EndRowValue();
    }
    {
        const std::string system = label("appearance.trace_system");
        const std::string custom = L("appearance.tab_custom_models");
        const awlui::ComboItem items[] = {
            {system.c_str(), nullptr, true, nullptr, nullptr, true},
            {L("common.solid"), "One flat fill", true, nullptr, nullptr, false},
            {L("common.striped"), "Stripes across the shape", false, "Cones only", nullptr, false},
            {L("common.hatched"), "Thin diagonal lines over a light fill", true, nullptr, nullptr, false},
            {L("wizard.visual.ripple"), "Rings moving outwards", true, nullptr, nullptr, false},
            {custom.c_str(), nullptr, true, nullptr, nullptr, true},
            {"Vexamus orb", "The model from the custom models folder", true, nullptr, nullptr, false},
        };
        awlui::FormRowSpec row;
        const std::string text = label("wizard.visual.pattern");
        row.label = text.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        awlui::Combo("Pattern", &st.pattern, items, 7);
        awlui::EndRowValue();
    }
    {
        static const char* const names[] = {"Sphere",   "Cube",    "Shield",  "Cross", "Sword", "Bow",
                                            "Cone",     "Cylinder", "Diamond", "Pyramid", "Star", "Spec icon"};
        // The chosen shape named under the row, and the row wrapping when
        // twelve cells don't fit beside the label
        awlui::FormRowSpec row;
        const std::string text = L("common.tanks");
        row.label = text.c_str();
        awlui::GlyphRowSpec glyphs;
        glyphs.nameCurrent = true;
        glyphs.wrapWidth = width - T::FormLabelWidth * s;
        row.height = awlui::GlyphRowHeight(glyphs, 12) + 8.0f * s;
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, awlui::GlyphRowHeight(glyphs, 12));
        awlui::GlyphRow("##actor_shapes", awlui::ActorShapeGlyphFn, 12, names, &st.actorShape, glyphs);
        awlui::EndRowValue();
    }
    {
        // The same twelve in a narrow column: they wrap, none fold away
        static const char* const names[] = {"Sphere",   "Cube",    "Shield",  "Cross", "Sword", "Bow",
                                            "Cone",     "Cylinder", "Diamond", "Pyramid", "Star", "Spec icon"};
        static int narrowShape = 2;
        awlui::FormRowSpec row;
        row.label = "Wrapped";
        awlui::GlyphRowSpec glyphs;
        glyphs.nameCurrent = true;
        glyphs.wrapWidth = 200.0f * s;
        row.height = awlui::GlyphRowHeight(glyphs, 12) + 8.0f * s;
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, awlui::GlyphRowHeight(glyphs, 12));
        awlui::GlyphRow("##wrapped_shapes", awlui::ActorShapeGlyphFn, 12, names, &narrowShape, glyphs);
        awlui::EndRowValue();
    }
    {
        const char* names[] = {L("common.circle"), L("common.rectangle"), L("common.cone"),
                               L("wizard.shape.line"),   L("common.star"),      L("wizard.shape.donut")};
        awlui::FormRowSpec row;
        const std::string text = L("common.shape");
        row.label = text.c_str();
        row.height = awlui::GlyphRowHeight() + 8.0f * s;
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, awlui::GlyphRowHeight());
        awlui::GlyphRow("##note_shapes", awlui::ShapeGlyphFn, 6, names, &st.noteShape);
        awlui::EndRowValue();
    }
    {
        static const ImVec4 classes[] = {
            ImVec4(0.77f, 0.12f, 0.23f, 1.0f), ImVec4(0.64f, 0.19f, 0.79f, 1.0f), ImVec4(1.00f, 0.49f, 0.04f, 1.0f),
            ImVec4(0.20f, 0.58f, 0.50f, 1.0f), ImVec4(0.67f, 0.83f, 0.45f, 1.0f), ImVec4(0.25f, 0.78f, 0.92f, 1.0f),
            ImVec4(0.00f, 1.00f, 0.60f, 1.0f), ImVec4(0.96f, 0.55f, 0.73f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f),
            ImVec4(1.00f, 0.96f, 0.41f, 1.0f), ImVec4(0.00f, 0.44f, 0.87f, 1.0f), ImVec4(0.53f, 0.53f, 0.93f, 1.0f),
            ImVec4(0.78f, 0.61f, 0.43f, 1.0f)};
        static const char* const classNames[] = {"Death Knight", "Demon Hunter", "Druid", "Evoker", "Hunter",
                                                 "Mage", "Monk", "Paladin", "Priest", "Rogue", "Shaman",
                                                 "Warlock", "Warrior"};
        static const ImVec4 roles[] = {ImVec4(0.34f, 0.55f, 0.90f, 1.0f), ImVec4(0.31f, 0.78f, 0.55f, 1.0f),
                                       ImVec4(0.86f, 0.31f, 0.27f, 1.0f), ImVec4(0.90f, 0.55f, 0.40f, 1.0f)};
        const char* roleNames[] = {L("common.tank"), L("common.healer"), L("actor.melee_dps_shape"),
                                   L("actor.ranged_dps_shape")};
        const awlui::ColourPreset presets[] = {{L("common.classes"), classes, classNames, 13},
                                               {L("appearance.preset_roles"), roles, roleNames, 4}};
        static const ImVec4 fallback(0.65f, 0.68f, 0.73f, 1.0f);
        awlui::ColourSwatchSpec spec;
        spec.presets = presets;
        spec.presetCount = 2;
        spec.defaultColour = &fallback;
        spec.defaultLabel = L("appearance.reset_default");
        spec.tooltip = "Body colour";
        spec.saveSlots = st.slots;
        spec.saveSlotCount = 4;
        spec.saveLabel = L("appearance.preset_custom");
        spec.saveTooltip = L("appearance.color_right_click_save");
        awlui::FormRowSpec row;
        const std::string text = L("facing.color");
        row.label = text.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, T::SwatchSize * s);
        awlui::ColourSwatch("##colour", &st.colour, spec);
        awlui::EndRowValue();
    }
    {
        awlui::NumberSpec count;
        count.lo = 1;
        count.hi = 30;
        count.suffix = "s";
        numberRow(label("wizard.event.trail_interval"), "##interval", &st.interval, count, width);
        awlui::NumberSpec clock;
        clock.hi = 600000;
        clock.clock = true;
        numberRow(label("wizard.position.lead_time"), "##lead", &st.lead, clock, width);
    }
    {
        const awlui::RadioItem items[] = {
            {L("wizard.event.on_applied"), "As soon as the debuff lands", true, nullptr},
            {L("wizard.event.while_active"), "Follows whoever has it", false, "Casts only"},
            {L("wizard.event.on_end"), "Where it was when it ended", true, nullptr},
        };
        const float listW = std::min(width - T::FormLabelWidth * s, 420.0f * s);
        awlui::FormRowSpec row;
        const std::string text = label("wizard.event.debuff_timing");
        row.label = text.c_str();
        row.height = awlui::RadioListHeight(items, 3, listW) + 8.0f * s;
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame, awlui::RadioListHeight(items, 3, listW));
        awlui::RadioList("##timing", items, 3, &st.timing, listW);
        awlui::EndRowValue();
    }
}

// The states a row can be in
void stateRows(float width) {
    State& st = state();
    const float s = awlui::Scale();
    awlui::FormSection("Row states", width);
    sliderRow(L("camera.follow_speed"), "##follow", &st.followSpeed, 1.0f, 10.0f, "%.1f", width,
              L("wizard.tooltip.damage_taken"));
    sliderRow(label("wizard.position.offset_x"), "##offset", &st.offsetX, -20.0f, 20.0f, "%.1f yd", width, nullptr,
              L("wizard.position.offset_hint"));
    awlui::NumberSpec angle;
    angle.lo = 1;
    angle.hi = 360;
    angle.suffix = "deg";
    numberRow(L("wizard.shape.cone_angle"), "##angle", &st.coneAngle, angle, width, L("wizard.position.facing_hint"));
    sliderRow(L("wizard.visual.rotation_speed"), "##rotation", &st.rotation, 0.0f, 360.0f, "%.0f deg/s", width,
              nullptr, nullptr, 1);
    awlui::NumberSpec ripples;
    ripples.lo = 1;
    ripples.hi = 9;
    numberRow(L("wizard.visual.ripple_count"), "##ripples", &st.ripples, ripples, width, nullptr, 2);
    {
        const awlui::ComboItem shapes[] = {{"Sphere"}, {"Cube"}, {"Shield"}, {"Cross"}, {"Sword"}, {"Bow"}};
        awlui::FormRowSpec row;
        const std::string text = L("common.healer");
        row.label = text.c_str();
        const std::string source = L("appearance.override_level_default");
        row.source = source.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        awlui::Combo("##healer_shape", &st.healerShape, shapes, 6);
        awlui::EndRowValue();
    }
    {
        awlui::FormRowSpec row;
        const std::string text = L("common.size");
        row.label = text.c_str();
        row.source = "Yours";
        row.sourceIsUser = true;
        row.revertLabel = "Use the role";
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        awlui::SliderSpec spec;
        spec.lo = 0.5f;
        spec.hi = 5.0f;
        spec.fmt = "%.1fx";
        spec.width = std::min(frame.valueWidth, 260.0f * s);
        awlui::SliderFloat("Scale slider", &st.scale, spec);
        awlui::EndRowValue();
    }
    {
        awlui::FormRowSpec row;
        const std::string text = L("camera.pan_sensitivity");
        row.label = text.c_str();
        row.enabled = false;
        row.hint = "Turned off while the camera follows a player";
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        awlui::BeginDisabled(true);
        awlui::SliderSpec spec;
        spec.width = std::min(frame.valueWidth, 320.0f * s);
        spec.fmt = "%.2f";
        awlui::SliderFloat("##pan", &st.disabled, spec);
        awlui::EndDisabled();
        awlui::EndRowValue();
    }
}

void beginPage(const char* title) {
    awlui::BeginPage("##showcase", T::Surface0);
    const float s = awlui::Scale();
    const ImVec2 o = awlui::PageOrigin();
    awlui::TextAt(ImVec2(o.x + 24.0f * s, o.y + 16.0f * s), TextRole::Heading, title);
}

float pageTop() {
    return awlui::PageOrigin().y + 16.0f * awlui::Scale() + awlui::LineHeight(TextRole::Heading) + 16.0f * awlui::Scale();
}

// Two cards side by side, each scrolling on its own
void drawForms() {
    beginPage("awlui: form rows");
    const float s = awlui::Scale();
    const ImVec2 o = awlui::PageOrigin();
    const ImVec2 size = awlui::PageSize();
    const float m = 24.0f * s;
    const float top = pageTop();
    const float height = o.y + size.y - m - top;
    const float w = (size.x - m * 3.0f) * 0.5f;
    const float inner = w - 32.0f * s;
    ImVec2 at = card(ImVec2(o.x + m, top), ImVec2(w, height), "Controls");
    awlui::MoveTo(at);
    awlui::BeginArea("##controls", ImVec2(inner, top + height - at.y - 12.0f * s));
    controlRows(inner);
    awlui::EndArea();
    at = card(ImVec2(o.x + m * 2.0f + w, top), ImVec2(w, height), "States");
    awlui::MoveTo(at);
    awlui::BeginArea("##states", ImVec2(inner, top + height - at.y - 12.0f * s));
    stateRows(inner);
    awlui::EndArea();
    awlui::EndPage();
}

void listsBody(float width, SpellIconLoader* icons) {
    State& st = state();
    const float s = awlui::Scale();
    const auto icon = [&](uint32_t id) { return icons ? icons->getSpellIcon(id) : ImTextureID{}; };
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));

    // A tree three deep, checks and where each came from
    awlui::SectionCaption(label("wizard.source.select_spell").c_str(), "3 of 5", T::TextMuted, width);
    awlui::Gap(6.0f * s);
    awlui::FigureColumn columns[1] = {{"Casts", 56.0f * s}};
    awlui::FigureLabels(nullptr, 0.0f, columns, 1, width, 22.0f * s);
    {
        awlui::LedgerLineSpec boss;
        boss.text = "Vexamus";
        boss.disclosure = true;
        boss.open = st.open[0];
        const char* bossFigures[] = {"41"};
        boss.figures = bossFigures;
        if (awlui::LedgerLine("##boss", boss, columns, 1, width, 28.0f * s).clicked) st.open[0] = !st.open[0];
        if (st.open[0]) {
            awlui::LedgerLineSpec group;
            group.text = L("common.casts");
            group.disclosure = true;
            group.open = st.open[1];
            group.indent = 20.0f * s;
            const char* groupFigures[] = {"27"};
            group.figures = groupFigures;
            if (awlui::LedgerLine("##casts", group, columns, 1, width, 28.0f * s).clicked) st.open[1] = !st.open[1];
            if (st.open[1]) {
                const uint32_t ids[] = {386173, 386201, 391977};
                const char* names[] = {"Arcane Orbs", "Mana Bombs", "Arcane Fissure"};
                const char* sources[] = {"Yours", "From roles", "Default"};
                const char* counts[3][1] = {{"12"}, {"9"}, {"6"}};
                for (int i = 0; i < 3; ++i) {
                    awlui::LedgerLineSpec spell;
                    spell.text = names[i];
                    spell.indent = 40.0f * s;
                    spell.icon = icon(ids[i]);
                    spell.checked = &st.spellChecks[i];
                    spell.source = sources[i];
                    spell.sourceIsUser = i == 0;
                    spell.revertLabel = "Use the role";
                    spell.figures = counts[i];
                    awlui::PushId(i);
                    const auto line = awlui::LedgerLine("##spell", spell, columns, 1, width, 28.0f * s);
                    if (line.checkToggled) st.spellChecks[i] = !st.spellChecks[i];
                    awlui::PopId();
                }
            }
        }
    }

    // One check per place a spell can show
    awlui::Gap(20.0f * s);
    awlui::SectionCaption(label("annotation.menu.spell_display").c_str(), nullptr, T::TextMuted, width);
    awlui::Gap(6.0f * s);
    const char* places[] = {"Raid", "Party", "Arena", "Keys", "Solo", "Overlay"};
    const float placeX0 = width - 6.0f * 64.0f * s + 32.0f * s;
    awlui::ColumnLabel labels[7];
    labels[0] = {"Spell", 40.0f * s, false};
    for (int p = 0; p < 6; ++p) {
        labels[p + 1] = {places[p], placeX0 + p * 64.0f * s + awlui::TextWidth(TextRole::Caption, places[p]) * 0.5f, true};
    }
    awlui::ColumnLabels(labels, 7, width, 24.0f * s);
    const uint32_t spellIds[] = {31884, 642, 1022, 6940, 633};
    const char* spellNames[] = {"Avenging Wrath", "Divine Shield", "Blessing of Protection", "Blessing of Sacrifice",
                                "Lay on Hands"};
    for (int r = 0; r < 5; ++r) {
        awlui::PushId(r);
        const awlui::RowState row = awlui::BeginRow("##row", width, 32.0f * s);
        awlui::CellIcon(row, 8.0f * s, icon(spellIds[r]), 22.0f * s);
        awlui::CellText(row, 40.0f * s, placeX0 - 60.0f * s, TextRole::Body, spellNames[r]);
        for (int p = 0; p < 6; ++p) {
            awlui::PushId(p);
            const bool usable = !(r == 2 && p == 2);
            if (awlui::CellCheck(row, "##place", placeX0 + p * 64.0f * s, st.places[r][p],
                                 usable ? nullptr : "Not shown in arenas", usable)) {
                st.places[r][p] = !st.places[r][p];
            }
            awlui::PopId();
        }
        awlui::EndRow();
        awlui::PopId();
    }
    // A group partly on, and where a row's value came from at its right end
    {
        static bool partly = true;
        awlui::LedgerLineSpec group;
        group.text = "Zul'jan";
        group.disclosure = true;
        group.checked = &partly;
        group.checkMixed = true;
        const char* groupFigures[] = {"2 of 3"};
        group.figures = groupFigures;
        awlui::LedgerLine("##mixed", group, columns, 1, width, 28.0f * s);
        for (int r = 0; r < 2; ++r) {
            awlui::PushId(100 + r);
            const awlui::RowState row = awlui::BeginRow("##source", width, 28.0f * s, r == 0);
            awlui::CellText(row, 40.0f * s, 200.0f * s, TextRole::Body, r == 0 ? "Divine Steed" : "Rebuke");
            awlui::CellSource(row, width - 8.0f * s, r == 0 ? "Yours" : "From roles", r == 0, "Use the role");
            awlui::EndRow();
            awlui::PopId();
        }
    }
    awlui::PopSpacing();

    // Cooldowns cooling with a wedge, names to pick, and the band's Next line
    awlui::Gap(20.0f * s);
    awlui::SectionCaption("Cooling, names, next", nullptr, T::TextMuted, width);
    awlui::Gap(8.0f * s);
    {
        const ImVec2 at = awlui::Cursor();
        const float fractions[] = {-1.0f, 0.9f, 0.6f, 0.3f, 0.05f};
        for (int i = 0; i < 5; ++i) {
            awlui::SpellIconSpec cooling;
            cooling.texture = icon(spellIds[i]);
            cooling.size = 22.0f;
            cooling.state = i == 0 ? awlui::SpellIconState::Ready : awlui::SpellIconState::Cooling;
            cooling.remainingMs = i == 0 ? 0 : 94000 / (i * i);
            cooling.coolFraction = fractions[i];
            cooling.shortCountdown = true;
            awlui::PushId(200 + i);
            awlui::SpellIconAt("##cooling", ImVec2(at.x + static_cast<float>(i) * 26.0f * s, at.y), cooling);
            awlui::PopId();
        }
        awlui::MoveTo(ImVec2(at.x, at.y + 30.0f * s));
        const char* names[] = {"Wellcast", "Mononoke", "Babychomper", "Ishthevampyr", "Carlos", "Ouu-Tichondrius"};
        const ImVec4 colours[] = {T::Info, T::Info, T::Warn, T::TextSecondary, T::Info, T::Success};
        awlui::NameChips("##chips", names, colours, 6, std::min(width, 420.0f * s));
        awlui::Gap(8.0f * s);
        const ImVec2 line = awlui::Cursor();
        awlui::NextCast next[3];
        const char* nextNames[] = {"Serpent Storm", "Blood Tithe", "Coiling Quake"};
        const char* countdowns[] = {"2.4s", "11s", "14s"};
        for (int i = 0; i < 3; ++i) {
            next[i].icon = icon(spellIds[i]);
            next[i].name = nextNames[i];
            next[i].countdown = countdowns[i];
            next[i].inMs = i == 0 ? 2400 : 11000;
        }
        awlui::NextCasts("##next", "Next", next, 3, line, ImVec2(line.x + std::min(width, 600.0f * s), line.y + 28.0f * s),
                         150.0f, 3000, nullptr);
        awlui::MoveTo(ImVec2(line.x, line.y + 32.0f * s));
    }

    // A list of ids as chips
    awlui::Gap(20.0f * s);
    awlui::SectionCaption("Spells to leave out", nullptr, T::TextMuted, width);
    awlui::Gap(8.0f * s);
    const char* chips[] = {"Shield Wall 871", "Divine Shield 642", "Ice Block 45438", "Cloak of Shadows 31224",
                           "Anti-Magic Shell 48707"};
    awlui::TagList("##leave_out", chips, 5, st.tag, sizeof(st.tag), "Spell id", "Add", width);

    // A file in a form row, cut from the left
    awlui::Gap(20.0f * s);
    awlui::PathRowSpec path;
    path.label = L("common.models_folder");
    path.path = R"(D:\Games\AwowLab\Custom models\Season 3\Raid\Vexamus)";
    path.detail = "12 models, 2 could not be read";
    path.detailColour = T::Warn;
    path.buttonLabel = L("home.change");
    awlui::PathRow("##models", path, std::min(width, 640.0f * s));

    // The footer of a step
    awlui::Gap(24.0f * s);
    awlui::StripButton buttons[3];
    buttons[0].label = L("common.cancel");
    buttons[0].variant = awlui::ButtonVariant::Ghost;
    buttons[0].shortcut = "Esc";
    buttons[1].label = L("common.back");
    buttons[2].label = L("common.next");
    buttons[2].variant = awlui::ButtonVariant::Primary;
    awlui::ButtonRow("##footer", buttons, 3, width, 1);
    awlui::Gap(12.0f * s);
}

void drawLists(SpellIconLoader* icons) {
    beginPage("awlui: lists");
    State& st = state();
    const float s = awlui::Scale();
    const ImVec2 o = awlui::PageOrigin();
    const ImVec2 size = awlui::PageSize();
    const float m = 24.0f * s;
    const float top = pageTop();
    const float w = std::min(size.x - m * 2.0f, 1200.0f * s);
    const ImVec2 at = card(ImVec2(o.x + m, top), ImVec2(w, o.y + size.y - m - top), "Split pane");
    awlui::MoveTo(at);
    awlui::BeginArea("##lists", ImVec2(w - 32.0f * s, o.y + size.y - m - 12.0f * s - at.y));
    awlui::BeginSplitPane("##split", 0.0f, true);
    {
        const char* keys[] = {"settings.hub.display",    "settings.hub.appearance", "settings.hub.actors",
                              "common.nameplates", "settings.hub.facing",     "common.camera",
                              "settings.hub.import_export"};
        const float indents[] = {0.0f, 0.0f, 16.0f, 16.0f, 16.0f, 0.0f, 0.0f};
        const float listW = awlui::Available().x - 8.0f * s;
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        for (int i = 0; i < 7; ++i) {
            awlui::LedgerLineSpec line;
            line.text = L(keys[i]);
            line.indent = indents[i] * s;
            line.cursor = st.page == i;
            awlui::PushId(i);
            if (awlui::LedgerLine("##page", line, nullptr, 0, listW, 30.0f * s).clicked) st.page = i;
            awlui::PopId();
        }
        awlui::PopSpacing();
    }
    awlui::SplitPaneRight();
    listsBody(awlui::Available().x - 16.0f * s, icons);
    awlui::EndSplitPane();
    awlui::EndArea();
    awlui::EndPage();
}

void drawTime(SpellIconLoader* icons) {
    beginPage("awlui: icons, cells and time");
    State& st = state();
    const float s = awlui::Scale();
    const ImVec2 o = awlui::PageOrigin();
    const ImVec2 size = awlui::PageSize();
    const float m = 24.0f * s;
    const float top = pageTop();
    const auto icon = [&](uint32_t id) { return icons ? icons->getSpellIcon(id) : ImTextureID{}; };
    const float colW = (size.x - m * 3.0f) * 0.5f;

    // Spell icons in their four states, at three sizes
    ImVec2 at = card(ImVec2(o.x + m, top), ImVec2(colW, 250.0f * s), "Spell icons");
    const awlui::SpellIconState states[] = {awlui::SpellIconState::Plain, awlui::SpellIconState::Ready,
                                           awlui::SpellIconState::Cooling, awlui::SpellIconState::Active};
    const char* stateNames[] = {"Plain", "Ready", "Cooling", "Active"};
    const float sizes[] = {24.0f, 32.0f, 40.0f};
    for (int k = 0; k < 4; ++k) {
        awlui::TextAt(ImVec2(at.x + k * 72.0f * s, at.y), TextRole::Caption, stateNames[k]);
    }
    float y = at.y + 22.0f * s;
    for (int z = 0; z < 3; ++z) {
        for (int k = 0; k < 4; ++k) {
            awlui::SpellIconSpec spec;
            spec.texture = icon(k == 3 ? 31884 : 642);
            spec.size = sizes[z];
            spec.state = states[k];
            spec.remainingMs = k == 2 ? (z == 0 ? 4200 : z == 1 ? 12400 : 65000) : 0;
            spec.stacks = k == 3 ? 3 : 0;
            awlui::PushId(z * 4 + k);
            awlui::SpellIconAt("##state", ImVec2(at.x + k * 72.0f * s, y), spec);
            awlui::PopId();
        }
        y += (sizes[z] + 10.0f) * s;
    }
    // Thirty icons in a grid, every one drawn
    {
        static const uint32_t ids[] = {871,   642,   45438, 31224, 48707, 1022,  6940,  633,   31884, 2825,
                                       47788, 33206, 98008, 740,   64843, 115310, 108280, 97462, 196718, 51052,
                                       12975, 22812, 61336, 48792, 198589, 586,   1856,  5277,  118038, 19236};
        awlui::SpellIconSpec grid[30];
        for (int i = 0; i < 30; ++i) {
            grid[i].texture = icon(ids[i]);
            grid[i].size = 28.0f;
            grid[i].state = i % 7 == 3 ? awlui::SpellIconState::Cooling : awlui::SpellIconState::Plain;
            grid[i].remainingMs = i % 7 == 3 ? 21000 : 0;
            grid[i].dimmed = i % 11 == 5;
        }
        awlui::MoveTo(ImVec2(at.x + 310.0f * s, at.y));
        float h = 0.0f;
        awlui::SpellIconGrid("##grid", grid, 30, colW - 32.0f * s - 310.0f * s, 4.0f * s, &h);
    }

    // Unit cells
    at = card(ImVec2(o.x + m * 2.0f + colW, top), ImVec2(colW, 250.0f * s), "Unit cells");
    {
        awlui::SpellIconSpec auras[3];
        auras[0].texture = icon(1022);
        auras[0].stacks = 2;
        auras[1].texture = icon(6940);
        auras[1].state = awlui::SpellIconState::Active;
        auras[2].texture = icon(33206);
        awlui::UnitCellSpec units[6];
        const char* names[] = {"Kirrow", "Shenlai", "Vexadrin", "Moonwhisper", "Thalgrim", "Ashka"};
        const ImVec4 colours[] = {ImVec4(0.96f, 0.55f, 0.73f, 1.0f), ImVec4(0.00f, 1.00f, 0.60f, 1.0f),
                                  ImVec4(0.64f, 0.19f, 0.79f, 1.0f), ImVec4(1.00f, 0.49f, 0.04f, 1.0f),
                                  ImVec4(0.78f, 0.61f, 0.43f, 1.0f), ImVec4(0.25f, 0.78f, 0.92f, 1.0f)};
        for (int i = 0; i < 6; ++i) {
            units[i].name = names[i];
            units[i].colour = colours[i];
            units[i].power = 0.7f;
        }
        units[1].health = 0.28f;
        units[1].absorb = 0.18f;
        units[1].powerColour = awlui::theme::Info;
        units[2].dead = true;
        units[3].faded = true;
        units[3].health = 0.8f;
        units[4].selected = true;
        units[4].health = 0.55f;
        units[4].icons = auras;
        units[4].iconCount = 3;
        units[5].held = true;
        units[5].health = 0.9f;
        const ImVec2 cell(150.0f * s, 56.0f * s);
        for (int i = 0; i < 6; ++i) {
            awlui::MoveTo(ImVec2(at.x + (i % 3) * (cell.x + 10.0f * s), at.y + (i / 3) * (cell.y + 12.0f * s)));
            awlui::PushId(i);
            awlui::UnitCell("##unit", cell, units[i]);
            awlui::PopId();
        }
    }

    // A window of time moving with the playhead, and a health chart before a death
    const float row2 = top + 250.0f * s + m;
    at = card(ImVec2(o.x + m, row2), ImVec2(size.x - m * 2.0f, 230.0f * s), "Time");
    {
        const float left = at.x;
        const float right = o.x + size.x - m - 16.0f * s;
        const float split = left + (right - left) * 0.5f;
        awlui::PullAxis window;
        window.x0 = left + 110.0f * s;
        window.x1 = split - 24.0f * s;
        window.startMs = 66000;
        window.lengthMs = 16000;
        const int32_t now = 80000;
        awlui::TimeAxis(window, at.y, 22.0f * s, now);
        const uint32_t laneIds[] = {642, 31884, 1022, 633, 6940, 871, 642, 2825};
        const int32_t laneTimes[] = {67000, 68500, 71200, 72000, 74800, 77000, 78100, 81000};
        awlui::LaneIcon lane[8];
        for (int i = 0; i < 8; ++i) {
            lane[i].ms = laneTimes[i];
            lane[i].icon = icon(laneIds[i]);
            lane[i].ticksMs = &laneTimes[i];
            lane[i].tickCount = 1;
        }
        const float iconSize = 24.0f * s;
        const int rows = awlui::LaneRows(window, lane, 8, iconSize, -4.0f * s, 2);
        const float laneTop = at.y + 30.0f * s;
        awlui::TrackLane("GCD", "8 casts", window, left, split - 24.0f * s, laneTop, 28.0f * s * rows + 8.0f * s);
        awlui::IconLane(window, laneTop + 2.0f * s, 28.0f * s, rows, iconSize, lane, 8, now);
        awlui::TrackCursor(window, at.y + 22.0f * s, laneTop + 28.0f * s * rows + 8.0f * s, now);

        awlui::PullAxis death;
        death.x0 = split + 24.0f * s;
        death.x1 = right;
        death.startMs = 212000;
        death.lengthMs = 30000;
        awlui::TimeAxis(death, at.y, 22.0f * s, -1, 242000);
        int32_t times[61];
        float health[61];
        for (int i = 0; i < 61; ++i) {
            times[i] = 212000 + i * 500;
            const float t = static_cast<float>(i) / 60.0f;
            health[i] = std::clamp(1.0f - t * t * 1.1f + 0.08f * std::sin(t * 19.0f), 0.0f, 1.0f);
        }
        const ImVec4 low = awlui::theme::Danger;
        awlui::TrackArea(death, at.y + 30.0f * s, 120.0f * s, times, health, 61, 1.0f, awlui::theme::Success, 0.16f,
                         &low, 0.35f);
    }

    // A rule read as a sentence, wrapping onto a second line
    const float row3 = row2 + 230.0f * s + m;
    at = card(ImVec2(o.x + m, row3), ImVec2(std::min(size.x - m * 2.0f, 620.0f * s), 104.0f * s), "Sentence");
    awlui::MoveTo(at);
    awlui::BeginSentence("##rule", std::min(size.x - m * 2.0f - 32.0f * s, 460.0f * s));
    awlui::SentenceText("When");
    const char* bosses[] = {"Vexamus", "Arcane Curator"};
    awlui::SentenceSlot(awlui::TextMenuWidth(bosses[st.who]));
    awlui::TextMenu("##who", bosses[0], nullptr, &st.who, bosses, 2);
    awlui::SentenceText("casts Arcane Orbs, draw an");
    awlui::SentenceSlot(110.0f * s);
    awlui::NumberSpec yards;
    yards.lo = 1;
    yards.hi = 60;
    yards.suffix = "yd";
    awlui::NumberField("##yards", &st.yards, yards, 110.0f * s);
    const awlui::ComboItem shapes[] = {{L("common.circle")}, {L("common.cone")}, {L("wizard.shape.donut")}};
    awlui::SentenceSlot(awlui::ComboWidth(shapes, 3));
    awlui::Combo("##shape", &st.sentenceShape, shapes, 3);
    awlui::SentenceText("on the target for");
    awlui::SentenceSlot(100.0f * s);
    awlui::NumberSpec secs;
    secs.lo = 1;
    secs.hi = 60;
    secs.suffix = "s";
    awlui::NumberField("##for", &st.seconds, secs, 100.0f * s);
    awlui::EndSentence();
    awlui::EndPage();
}

// The spells the showcase pages draw, mapped to their icon files once
void loadIcons(SpellIconLoader* icons) {
    if (!icons) return;
    icons->loadMappingsForIds({871,   642,   45438,  31224, 48707,  1022,   6940,   633,   31884, 2825,
                               47788, 33206, 98008,  740,   64843,  115310, 108280, 97462, 196718, 51052,
                               12975, 22812, 61336,  48792, 198589, 586,    1856,   5277,  118038, 19236,
                               386173, 386201, 391977});
}

}  // namespace showcase

// Map notes, drawn by the window manager, owned by the replay
Step onMapNotes(std::function<void(MapNotesPanel&)> fn) {
    return call([fn](Driver& driver) {
        if (!driver.replay()) return;
        if (MapNotesPanel* notes = driver.replay()->mapNotesForCapture()) fn(*notes);
    });
}

// The first boss cast given a look from its menu: a rule, and its strip
Step bossCastLook(map_notes::Look look) {
    return onMapNotes([look](MapNotesPanel& notes) { notes.addBossLookForCapture(look); });
}

std::vector<Step> mapNotesWith(std::vector<Step> after) {
    std::vector<Step> steps = toolsMenu("common.map_notes");
    steps.insert(steps.end(), after.begin(), after.end());
    return steps;
}

Step addAnnotation() {
    return call([](Driver& driver) {
        if (driver.replay()) driver.replay()->addAnnotationForCapture();
    });
}

// Panels that show the selected player need one picked first
std::vector<Step> selected(std::vector<Step> steps) {
    steps.insert(steps.begin(), selectPlayer());
    return steps;
}

Step german() {
    return call([](Driver& d) { d.setLocale(Locale::de_DE); });
}

// A local time on a fixed day, so day headers and times read the same on
// every run and in every time zone
int64_t localMs(int year, int month, int day, int hour, int minute) {
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&tm)) * 1000;
}

// A returning raider's fight index, as of 23:30 on 1 November 2026: one raid
// night of progression from WarcraftLogs, tonight's own combat log, a few
// keys over two days (from a log that has since been moved) and older
// nights below
std::vector<IndexedSource> returningSources() {
    std::vector<IndexedSource> sources;
    int nextFightId = 1;
    // A report's `count` pulls from `start`, each followed by a short break,
    // with lengths that wander and grow as the night goes on
    auto report = [&](const char* code, int64_t openedAt) -> IndexedSource& {
        for (IndexedSource& source : sources) {
            if (source.id == code) return source;
        }
        IndexedSource source;
        source.kind = IndexedSource::Kind::Report;
        source.id = code;
        source.openedAtMs = openedAt;
        sources.push_back(std::move(source));
        return sources.back();
    };
    auto pulls = [&](const char* code, const char* name, uint32_t encounter, uint32_t difficulty,
                     uint32_t keystone, int count, int64_t start, bool lastKills, int64_t openedAt,
                     int32_t baseMs) {
        IndexedSource& source = report(code, openedAt);
        int64_t at = start;
        for (int i = 0; i < count; ++i) {
            IndexedPull pull;
            pull.fightId = nextFightId++;
            pull.name = name;
            pull.encounterId = encounter;
            pull.difficulty = difficulty;
            pull.keystone = keystone;
            pull.durationMs = baseMs + ((i * 37) % 11) * (baseMs / 8) + i * (baseMs / 20);
            pull.startedAtMs = at;
            pull.kill = lastKills && i == count - 1;
            at += pull.durationMs + 150000;
            source.pulls.push_back(std::move(pull));
        }
    };
    const int64_t now = localMs(2026, 11, 1, 23, 30);
    constexpr int64_t kMinute = 60000;
    pulls("Fx7kQ2Rm", "Sszorak", 3176, 5, 0, 23, localMs(2026, 11, 1, 19, 40), false, now - 20 * kMinute, 90000);
    pulls("Ks4Pz1Dv", "Temple of Sethraliss", 12290, 10, 14, 1, localMs(2026, 11, 1, 18, 28), true,
          now - 4 * 60 * kMinute, 1700000);
    pulls("Qr8Tm5Yx", "The Coiled Altar", 3178, 5, 0, 31, localMs(2026, 10, 29, 19, 30), false,
          localMs(2026, 10, 29, 23, 40), 70000);
    pulls("Qr8Tm5Yx", "Ula'tek", 3179, 5, 0, 6, localMs(2026, 10, 29, 20, 0), true,
          localMs(2026, 10, 29, 23, 40), 250000);
    pulls("Wd6Jn3Ks", "Entombed Sentinels", 3180, 4, 0, 1, localMs(2026, 10, 24, 21, 0), true,
          localMs(2026, 10, 24, 21, 30), 305000);

    // Combat logs. An empty stand-in with the name WoW would give tonight's
    // log, so its row finds its file; last night's is somewhere it isn't.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "awowlab-ui-capture-logs";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::filesystem::path tonight = folder / "WoWCombatLog-110126_194502.txt";
    std::ofstream(tonight, std::ios::app).close();

    auto logPull = [](uint32_t encounter, const char* name, uint32_t difficulty, uint32_t keystone,
                      int64_t logStart, int32_t startMs, int32_t durationMs, bool kill) {
        IndexedPull pull;
        pull.encounterId = encounter;
        pull.name = name;
        pull.difficulty = difficulty;
        pull.keystone = keystone;
        pull.startMs = startMs;
        pull.startedAtMs = logStart + startMs;
        pull.durationMs = durationMs;
        pull.kill = kill;
        return pull;
    };
    IndexedSource first;
    first.kind = IndexedSource::Kind::Log;
    first.id = tonight.string();
    first.openedAtMs = localMs(2026, 11, 1, 22, 0);
    first.startedAtMs = localMs(2026, 11, 1, 19, 45);
    const int32_t lengths[] = {215000, 262000, 301000, 391000};
    int32_t at = 60000;
    for (int i = 0; i < 4; ++i) {
        first.pulls.push_back(logPull(3177, "Vashnik the Malignant", 16, 0, first.startedAtMs, at, lengths[i], i == 3));
        at += lengths[i] + 180000;
    }
    sources.push_back(std::move(first));

    IndexedSource second;
    second.kind = IndexedSource::Kind::Log;
    second.id = "D:/Logs/WoWCombatLog-103126_210311.txt";
    second.openedAtMs = localMs(2026, 10, 31, 23, 10);
    second.startedAtMs = localMs(2026, 10, 31, 21, 3);
    second.pulls.push_back(logPull(0, "Ruby Life Pools", 8, 15, second.startedAtMs, 120000, 1120000, false));
    second.pulls.push_back(logPull(0, "Murder Row", 8, 15, second.startedAtMs, 1500000, 1240000, true));
    second.pulls.push_back(logPull(0, "Murder Row", 8, 15, second.startedAtMs, 3100000, 1200000, true));
    sources.push_back(std::move(second));

    // Groups: a mythic raid of 20, five for a key. The heroic report was
    // cached before reports listed their players, so it has none.
    using P = IndexedPlayer;
    const std::vector<IndexedPlayer> raid = {
        P{73, "Warrior"}, P{250, "DeathKnight"},
        P{65, "Paladin"}, P{256, "Priest"}, P{264, "Shaman"}, P{105, "Druid"},
        P{71, "Warrior"}, P{251, "DeathKnight"}, P{577, "DemonHunter"}, P{70, "Paladin"},
        P{259, "Rogue"}, P{263, "Shaman"}, P{269, "Monk"},
        P{62, "Mage"}, P{63, "Mage"}, P{258, "Priest"}, P{102, "Druid"}, P{254, "Hunter"},
        P{265, "Warlock"}, P{0, "Evoker"}};
    const std::vector<IndexedPlayer> key = {
        P{581, "DemonHunter"}, P{1468, "Evoker"}, P{259, "Rogue"}, P{262, "Shaman"}, P{254, "Hunter"}};
    // Ula'tek went in with a fifth healer, which widens every row's left block
    std::vector<IndexedPlayer> fiveHealers = raid;
    fiveHealers.back() = P{1468, "Evoker"};
    for (IndexedSource& source : sources) {
        for (IndexedPull& pull : source.pulls) {
            if (pull.name == "Entombed Sentinels") continue;
            pull.players = pull.keystone > 0 ? key : pull.name == "Ula'tek" ? fiveHealers : raid;
            // A full flex raid of 30, to show the widest group
            if (pull.name == "The Coiled Altar") {
                pull.players.insert(pull.players.end(), raid.begin() + 2, raid.begin() + 12);
            }
        }
    }
    return sources;
}

// The first-run check as a machine with WoW set up shows it, and as one
// without
Step setupFound() {
    return call([](Driver& driver) {
        if (UILandingPage* landing = driver.landing()) {
            SetupProbe probe;
            probe.folder = "C:/Program Files (x86)/World of Warcraft/_retail_/Logs";
            probe.folderFound = true;
            probe.advancedLogging = SetupProbe::Logging::On;
            probe.newestLog = probe.folder / "WoWCombatLog-110126_194502.txt";
            probe.newestSize = 184ull * 1024 * 1024;
            probe.newestModifiedMs = localMs(2026, 11, 1, 22, 41);
            landing->setSetupForCapture(probe);
        }
    });
}

Step setupNothing() {
    return call([](Driver& driver) {
        if (UILandingPage* landing = driver.landing()) {
            SetupProbe probe;
            probe.folder = "C:/Program Files (x86)/World of Warcraft/_retail_/Logs";
            landing->setSetupForCapture(probe);
        }
    });
}

Step returning() {
    return call([](Driver& driver) {
        if (UILandingPage* landing = driver.landing()) {
            landing->setRecentFightsForCapture(returningSources(), localMs(2026, 11, 1, 23, 30), 214);
            // Two saved references: a Fury warrior and a Mistweaver monk
            landing->setReferencesForCapture({
                {"Kirrow", "Fury \xC2\xB7 Vashnik the Malignant", IM_COL32(198, 155, 109, 255), 3177, 72,
                 "Vashnik the Malignant", "Fury", "6:31"},
                {"Shenlai", "Mistweaver \xC2\xB7 Sszorak", IM_COL32(0, 255, 152, 255), 3176, 270, "Sszorak",
                 "Mistweaver", "5:12"},
            });
        }
    });
}

// A made-up report link naming a fight, and the strip in a state as if it
// had been pasted
constexpr const char* kCaptureReportLink = "https://www.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p?fight=12";

Step reportStrip(ReportStrip::State state, std::string link, std::string message = {}) {
    return call([state, link, message](Driver& driver) {
        if (UILandingPage* landing = driver.landing()) landing->showReportStripForCapture(state, link, message);
    });
}

// Pastes text into the field that has the keyboard, with a real Ctrl+V. The
// clipboard is the capture's own and goes back to empty afterwards.
std::vector<Step> pasteText(std::string text) {
    static std::string clipboard;
    return {call([text](Driver&) {
                clipboard = text;
                ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
                    return clipboard.c_str();
                };
                ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
            }),
            press(ImGuiKey_V),
            call([](Driver&) {
                ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
                clipboard.clear();
            })};
}

// Panel screens: each step builds its panel and keeps it alive in the draw

// `raid` swaps the test log's five players for a made-up raid of twenty
Step playerPicker(bool raid) {
    return call([raid](Driver& driver) {
        auto picker = std::make_shared<PlayAlong::UIPlayerSelector>();
        std::vector<PlayAlong::PlayerInfo> players = driver.roster();
        if (raid) {
            const std::pair<const char*, uint16_t> raidPlayers[] = {
                {"Ardinn-Winterhoof-US", 250}, {"Brightvale-Area52-US", 66}, {"Lumenwyn-Tichondrius-US", 257},
                {"Tidecall-Illidan-US", 264}, {"Thornmere-Stormrage-US", 105}, {"Embrys-Area52-US", 1468},
                {"Kirrow-Zul'jin-US", 72}, {"Ashgrim-Illidan-US", 251}, {"Nyxlen-Stormrage-US", 259},
                {"Velthar-BleedingHollow-US", 577}, {"Junsu-Area52-US", 269}, {"Stormka-Tichondrius-US", 263},
                {"Dawnhelm-Illidan-US", 70}, {"Frostlace-Area52-US", 64}, {"Pyrel-Stormrage-US", 63},
                {"Quiverly-Zul'jin-US", 254}, {"Malgrin-Illidan-US", 267}, {"Hexwell-Area52-US", 265},
                {"Voidra-Tichondrius-US", 258}, {"Scalewyn-BleedingHollow-US", 1467},
            };
            players.clear();
            for (const auto& [name, spec] : raidPlayers) {
                players.push_back({std::string("Player-") + name, name, spec, parser::wclClassName(spec)});
            }
        }
        picker->setPlayers(players);
        picker->setContext({PlayAlong::PickFor::Reference, "Vashnik the Malignant \xC2\xB7 Pull 4",
                            raid ? "Kirrow-Zul'jin-US" : ""});
        picker->open();
        driver.showPanel([picker]() { picker->render(); });
    });
}

// The fight list for this build's cached report with the most pulls. Only a
// report already on disk is opened, so nothing is asked of WarcraftLogs.
Step fightList() {
    return call([](Driver& driver) {
        const std::filesystem::path exe = awow::getExecutableDirectory();
        FightIndex index((exe / "User Settings" / "fight_index.json").string());
        index.load();
        warcraftlogs::ResponseCache cache(exe / "wcl_cache");
        const IndexedSource* best = nullptr;
        for (const IndexedSource& source : index.sources()) {
            if (source.kind != IndexedSource::Kind::Report || !cache.hasCachedReport(source.id)) continue;
            if (!best || source.pulls.size() > best->pulls.size()) best = &source;
        }
        if (!best) {
            reportError("No cached report in this build for the fight list");
            return;
        }
        auto session = std::make_shared<warcraftlogs::WarcraftLogsSession>();
        session->setCacheEnabled(true, (exe / "wcl_cache").string());
        if (!session->initialize(best->id) || !session->fetchReport()) {
            reportError("The cached report " + best->id + " didn't open");
            return;
        }
        auto panel = std::make_shared<UIWarcraftLogsPanel>();
        panel->setSession(session.get());
        driver.showPanel([panel, session]() { panel->render(); });
    });
}

// A raid that doesn't exist, over four nights on The Coiled Altar
std::shared_ptr<const progress::Card> madeUpProgress(bool noted) {
    using namespace progress;
    struct Raider {
        const char* name;
        uint16_t spec;
        int careless;            // how often they stand in things, of 100
        int later = -1;          // the same by the last pull, when it changes
    };
    static constexpr Raider kRaid[] = {
        {"Brackenhide", 104, 5}, {"Stonewake", 73, 5},   {"Lumenna", 257, 4},  {"Tidecaller", 264, 14}, {"Mirelle", 65, 8},
        {"Quillon", 1468, 6},    {"Ashvane", 62, 60, 2},    {"Pyrrhic", 63, 12},  {"Duskfang", 259, 6},    {"Vexley", 265, 10},
        {"Grimwald", 252, 9},    {"Sorrel", 253, 24, 26},    {"Thornby", 102, 7},  {"Kaelith", 577, 4, 30},    {"Emberlyn", 1467, 5},
        {"Ravenna", 258, 9},     {"Hollis", 70, 13},     {"Zephyrine", 262, 6}, {"Marrow", 251, 8},     {"Oakenfist", 269, 62, 22},
    };
    // Who presses what, for which boss ability, and how often they miss it
    struct Duty {
        int phase, sec;
        const char* who;
        uint32_t spell, boss;
        int misses, later, offMs;
        int before = 0;          // when it was due for the first two nights, if elsewhere
    };
    static constexpr Duty kDuties[] = {
        {1, 24, "Lumenna", 64843, 1299684, 6, 6, 0},   {1, 40, "Tidecaller", 108280, 1283290, 8, 8, 2600},
        {1, 63, "Hollis", 31821, 1312132, 5, 5, 0},    {1, 66, "Marrow", 51052, 1299684, 55, 50, 0},
        {1, 88, "Kaelith", 196718, 1312132, 7, 7, 0},  {1, 104, "Stonewake", 97462, 1300137, 6, 6, -1800, 80},
        {1, 125, "Quillon", 363534, 1299684, 85, 0, 0}, {2, 18, "Mirelle", 31821, 1283606, 8, 8, 0},
        {2, 26, "Tidecaller", 98008, 1299684, 10, 10, 0}, {2, 44, "Lumenna", 64843, 1312132, 9, 9, 0},
        {2, 61, "Marrow", 51052, 1283606, 50, 50, 0},  {2, 75, "Quillon", 363534, 1300137, 8, 8, 0},
    };
    // The same numbers every time
    uint32_t seed = 7;
    const auto roll = [&seed](int below) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 16) % static_cast<uint32_t>(below));
    };
    constexpr int kPulls[] = {17, 25, 17, 20};
    std::vector<PullFacts> pulls;
    const auto carelessNow = [&pulls](const Raider& r) {
        return r.later < 0 ? r.careless : r.careless + (r.later - r.careless) * static_cast<int>(pulls.size()) / 78;
    };
    for (int night = 0; night < 4; ++night) {
        for (int n = 0; n < kPulls[night]; ++n) {
            PullFacts pull;
            pull.encounterId = 3429;
            pull.difficulty = 16;
            pull.startedAtMs = 1792013400000LL + night * 2 * 86400000LL + n * 540000LL;
            pull.durationMs = 90000 + night * 45000 + roll(150000 + night * 60000);
            const int64_t left = 1000 - pull.durationMs / 600 + roll(60);
            pull.units = {{257911, 1000, (std::max)(int64_t{60}, left)}};
            if (pull.durationMs > 200000) pull.marks.push_back({MarkKind::Cast, 1288624, {pull.durationMs / 2}});
            const auto spell = [&](uint32_t id, const char* name, uint8_t wide) {
                if (!pull.spell(id)) pull.spells.push_back({id, name, 1, wide});
            };
            for (const Raider& r : kRaid) {
                const int careless = carelessNow(r);
                PlayerFacts p;
                p.guid = std::string("Player-") + r.name;
                p.name = r.name;
                p.specId = r.spec;
                p.alive = {{0, pull.durationMs}};
                const auto once = [&](uint32_t id, const char* name, int often) {
                    if (roll(1000) >= often) return;
                    const int32_t ms = 15000 + roll(pull.durationMs - 30000);
                    p.hits.push_back({id, {{ms, ms, 1}}});
                    spell(id, name, 5);
                };
                once(1300137, "Toxic Deluge", careless * 5);
                once(1312132, "Malevolent Resonance", 20 + careless * (night < 2 ? 4 : 2));
                SpellHits pool{1283290, {}};
                for (int32_t ms = 12000; ms < pull.durationMs; ms += 60000 / (1 + careless / 5) + roll(4000)) pool.runs.push_back({ms, ms, 1});
                p.hits.push_back(std::move(pool));
                spell(1283290, "Noxious Ground", 10);
                SpellHits axes{1285017, {}};
                for (int32_t ms = 5000 + roll(9000); ms < pull.durationMs; ms += 6000 + roll(9000)) axes.runs.push_back({ms, ms, 1});
                p.hits.push_back(std::move(axes));
                spell(1285017, "Axegrinder", 10);
                for (const Duty& duty : kDuties) {
                    if (std::string_view(duty.who) != r.name) continue;
                    const int sec = duty.before && pulls.size() < 42 ? duty.before : duty.sec;
                    const int32_t from = duty.phase == 1 ? 0 : (pull.marks.empty() ? INT32_MAX / 2 : pull.marks.front().atMs.front());
                    if (from + sec * 1000 + 9000 > pull.durationMs) continue;
                    const int bad = duty.misses + (duty.later - duty.misses) * static_cast<int>(pulls.size()) / 78;
                    if (roll(100) < bad && roll(3)) continue;
                    const int32_t ms = from + sec * 1000 + duty.offMs + roll(3000) - 1500 + (roll(100) < bad ? 9000 + roll(8000) : 0);
                    const auto same = std::ranges::find(p.casts, duty.spell, &SpellCasts::spellId);
                    if (same == p.casts.end()) p.casts.push_back({duty.spell, {ms}});
                    else same->atMs.push_back(ms);
                }
                pull.players.push_back(std::move(p));
            }
            for (int d = 0; d < 6; ++d) {
                int who = roll(20);
                for (int again = 0; again < 3 && roll(60) > carelessNow(kRaid[who]); ++again) who = roll(20);
                pull.deaths.push_back({pull.durationMs - 30000 + d * 4000, static_cast<uint16_t>(who), d % 3 ? 1300137u : 1283290u});
            }
            if (n % 9 == 4) {
                for (PlayerFacts& p : pull.players) p.hits.push_back({1283606, {{60000, 60000, 1}}});
                spell(1283606, "Execution", 100);
            }
            pull.self = 6;
            pulls.push_back(std::move(pull));
        }
    }
    EncounterNorms norms;
    norms.load((awow::getExecutableDirectoryPath() / "data" / "encounter_norms.json").string());
    auto card = std::make_shared<Card>();
    card->encounterId = 3429;
    card->difficulty = 16;
    std::vector<DatedNote> notes;
    for (const bool first : {true, false}) {
        if (!noted) break;
        RaidNote plan{3429, 16, "The Coiled Altar", {}, {}};
        for (const Duty& d : kDuties) plan.lines.push_back({static_cast<float>(d.phase), (first && d.before ? d.before : d.sec) * 1000, {d.who}, d.spell, d.boss});
        plan.lines.push_back({1.0f, 30000, {"Wrenfield"}, 740, 0});
        plan.lines.push_back({1.0f, 50000, {"Grimwald"}, 51052, 1283290});
        plan.text = writeNote(plan) + "time:10;ph:1;tag:everyone;text:Spread;\n";
        notes.push_back({first ? pulls.front().startedAtMs : pulls[42].startedAtMs, std::move(plan)});
    }
    fillCard(*card, pulls, norms.find(3429, 16), "The Coiled Altar", writeHistory(notes));
    card->places.resize(pulls.size());
    return card;
}

// The progress report about that raid. `column` counts the mechanics, -1 is
// the early deaths; without a player nothing is chosen.
Step progressReport(bool me, const char* player = nullptr, int column = -1) {
    return call([me, player, column](Driver& driver) {
        const std::shared_ptr<const progress::Card> card = madeUpProgress(true);
        int chosen = -1;
        for (size_t i = 0; player && i < card->report.players.size(); ++i) {
            if (card->report.players[i].name == player) chosen = static_cast<int>(i);
        }
        auto screen = std::make_shared<progress::ProgressScreen>();
        std::vector<progress::Boss> bosses{{3429, 16, "The Coiled Altar", 79, 0, 0}, {3420, 16, "Sszorak", 90, 4, 0}};
        screen->showForCapture(std::move(bosses), card, me, chosen, column);
        driver.showPanel([screen]() { screen->render(); });
    });
}

// Its Assignments, by the raid's note or without one; `line` opens a cooldown
Step progressPlan(bool noted, int line = -1) {
    return call([noted, line](Driver& driver) {
        auto screen = std::make_shared<progress::ProgressScreen>();
        screen->setIcons(driver.icons());
        std::vector<progress::Boss> bosses{{3429, 16, "The Coiled Altar", 79, 0, 0}, {3420, 16, "Sszorak", 90, 4, 0}};
        screen->showPlanForCapture(std::move(bosses), madeUpProgress(noted), line);
        driver.showPanel([screen]() { screen->render(); });
    });
}

// The boss preview's first boss; with a spell, that ability stopped at `ms`
Step bossPreview(uint32_t spell, double ms) {
    return call([spell, ms](Driver& driver) {
        auto screen = std::make_shared<ability_preview::BossPreviewScreen>();
        VulkanRenderer& r = driver.renderer();
        screen->open(r.getPhysicalDevice(), r.getDevice(), r.getGraphicsQueue(), r.getCommandPool(), r.hasSrgbSurface());
        if (spell != 0 && !screen->show(spell, ms)) reportError("The boss preview has no such ability");
        driver.showPanel([screen]() { screen->render(); },
                         [screen](VkCommandBuffer cmd, uint32_t slot) { screen->record(cmd, slot); });
    });
}

// The page that gets the art from the game, as it opens or after a run
Step previewSetup(std::optional<game_files::ArtSetup::Report> report) {
    return call([report](Driver& driver) {
        auto screen = std::make_shared<ability_preview::BossPreviewScreen>();
        VulkanRenderer& r = driver.renderer();
        screen->open(r.getPhysicalDevice(), r.getDevice(), r.getGraphicsQueue(), r.getCommandPool(), r.hasSrgbSurface());
        screen->showSetupForCapture(report ? &*report : nullptr);
        driver.showPanel([screen]() { screen->render(); },
                         [screen](VkCommandBuffer cmd, uint32_t slot) { screen->record(cmd, slot); });
    });
}

// Really gets the art, by the page's own buttons, into an empty folder that is
// removed afterwards. Shows it at work, or stopped, or the previews it opens.
enum class SetupEnd { Working, Stopped, Opened };
std::vector<Step> previewSetupRun(SetupEnd end) {
    struct Run {
        std::filesystem::path folder;
        std::shared_ptr<ability_preview::BossPreviewScreen> screen;
        ~Run() {
            screen.reset();   // stops the work and lets go of the files
            std::error_code error;
            if (!folder.empty()) std::filesystem::remove_all(folder, error);
        }
    };
    // Only the panel owns it: these steps outlive the graphics device
    const auto opened = std::make_shared<std::weak_ptr<Run>>();
    const auto wait = [opened](std::chrono::seconds longest) {
        return call([opened, longest](Driver& driver) {
            const auto run = opened->lock();
            if (!run) return;
            const auto start = std::chrono::steady_clock::now();
            while (run->screen->settingUpArt() && std::chrono::steady_clock::now() - start < longest) {
                if (!driver.frame()) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
        });
    };
    std::vector<Step> steps = {call([opened](Driver& driver) {
        const auto run = std::make_shared<Run>();
        *opened = run;
        run->folder = std::filesystem::temp_directory_path() / ("awowlab_setup_" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(run->folder);
        run->screen = std::make_shared<ability_preview::BossPreviewScreen>();
        VulkanRenderer& r = driver.renderer();
        run->screen->open(r.getPhysicalDevice(), r.getDevice(), r.getGraphicsQueue(), r.getCommandPool(), r.hasSrgbSurface(), run->folder);
        driver.showPanel([run]() { run->screen->render(); },
                         [run](VkCommandBuffer cmd, uint32_t slot) { run->screen->record(cmd, slot); });
    }), clickKey("preview.setup_start")};
    steps.push_back(wait(std::chrono::seconds(end == SetupEnd::Opened ? 100 : 20)));
    if (end != SetupEnd::Working) {
        steps.push_back(clickKey(end == SetupEnd::Stopped ? "preview.setup_stop" : "preview.setup_open"));
        steps.push_back(wait(std::chrono::seconds(30)));
    }
    return steps;
}

std::string environment(const char* name) {
    char* value = nullptr;
    size_t size = 0;
    _dupenv_s(&value, &size, name);
    const std::string text(value ? value : "");
    std::free(value);
    return text;
}

// Another moment and place for the replay's screens: AWOWLAB_CAPTURE_VIEW is
// "ms from the pull|camera distance|turn|tilt", and "|x|y" after it to stand over
// a spot instead of following the raid
struct CaptureView {
    int ms = 0;
    float distance = 0, turn = 0, tilt = 0;
    std::optional<std::pair<float, float>> spot;
};
std::optional<CaptureView> captureView() {
    CaptureView view;
    float x = 0, y = 0;
    const int read = sscanf_s(environment("AWOWLAB_CAPTURE_VIEW").c_str(), "%d|%f|%f|%f|%f|%f", &view.ms,
                              &view.distance, &view.turn, &view.tilt, &x, &y);
    if (read < 4) return std::nullopt;
    if (read == 6) view.spot = {x, y};
    return view;
}

// Until the camera is where the picture is taken from and the icons are there
std::vector<Step> whenStill() {
    return std::vector<Step>{call([](Driver& driver) {
        if (const auto view = captureView()) {
            if (view->spot) driver.replay()->standOverForCapture(view->spot->first, view->spot->second, view->distance);
            driver.replay()->moveCameraForCapture(view->distance, 0.0f, 0.0f);
        }
        driver.settle();
    })} + waitFrames(30);
}

// Many frames of the boss preview, for making a video: clip_0001.png and on,
// 20 a second. AWOWLAB_PREVIEW_CLIP holds the shots, "spell:from ms:to ms,...", with
// ":frames a second" after a shot for another rate.
Step bossPreviewClip() {
    return call([](Driver& driver) {
        std::istringstream shots(environment("AWOWLAB_PREVIEW_CLIP"));
        auto screen = std::make_shared<ability_preview::BossPreviewScreen>();
        VulkanRenderer& r = driver.renderer();
        screen->open(r.getPhysicalDevice(), r.getDevice(), r.getGraphicsQueue(), r.getCommandPool(), r.hasSrgbSurface());
        driver.showPanel([screen]() { screen->render(); },
                         [screen](VkCommandBuffer cmd, uint32_t slot) { screen->record(cmd, slot); });
        int number = 0;
        for (std::string shot; std::getline(shots, shot, ',');) {
            uint32_t spell = 0;
            int from = 0, to = 0, rate = 20;
            if (sscanf_s(shot.c_str(), "%u:%d:%d:%d", &spell, &from, &to, &rate) < 3 || rate < 1) {
                reportError("AWOWLAB_PREVIEW_CLIP: can't read '" + shot + "'");
                return;
            }
            for (int i = 0; from + i * 1000 / rate < to; ++i) {
                if (!screen->show(spell, from + i * 1000 / rate)) {
                    reportError("The boss preview has no ability " + std::to_string(spell));
                    return;
                }
                if (!driver.settle()) return;
                char name[24];
                std::snprintf(name, sizeof(name), "clip_%04d", ++number);
                if (!driver.capture(Screen{name, "", Stage::Panel, {}})) return;
            }
        }
    });
}

// Opens the replay for a look at notes drawn as real effects. AWOWLAB_NOTE_CLIP is
// "rules file|from ms|to ms|camera distance", the times from the pull; the camera
// stands over the first note set to an effect. AWOWLAB_CAPTURE_REPORT picks the
// pull, see loadReport. Gives the two times, or nothing when it couldn't.
std::optional<std::pair<int32_t, int32_t>> openNoteClip(Driver& driver) {
    std::istringstream parts(environment("AWOWLAB_NOTE_CLIP"));
    std::string path, from, to, distance;
    std::getline(parts, path, '|');
    std::getline(parts, from, '|');
    std::getline(parts, to, '|');
    std::getline(parts, distance, '|');
    std::ifstream file(path);
    const std::string rules((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    MapVisualizer* replay = driver.replay();
    AutoAnnotationTriggerManager* notes = replay->getAutoAnnotationTriggerManager();
    if (distance.empty() || !notes->loadFromJson(rules)) {
        reportError("AWOWLAB_NOTE_CLIP: needs a rules file, two times and a distance");
        return std::nullopt;
    }
    const int32_t pull = replay->getPlaybackController()->getMinTime();
    const int32_t first = pull + std::atoi(from.c_str()), last = pull + std::atoi(to.c_str());
    replay->setCurrentTime(first);
    if (!driver.settle()) return std::nullopt;
    // Rules without an effect stand over their first shape, the same spot
    const auto& rulesNow = notes->getTriggers();
    const bool effects = std::any_of(rulesNow.begin(), rulesNow.end(),
                                     [](const AutoAnnotationTrigger& note) { return note.drawAs != NoteDrawAs::Shape; });
    for (const CachedAnnotationEvent& e : notes->getCachedEvents()) {
        const AutoAnnotationTrigger* note = notes->getTrigger(e.triggerId);
        if (!note || (effects && note->drawAs == NoteDrawAs::Shape) || e.timestamp_ms < (first + last) / 2) continue;
        replay->standOverForCapture(e.worldX, e.worldY, static_cast<float>(std::atof(distance.c_str())));
        break;
    }
    return std::pair{first, last};
}

// Many frames of the replay's map, for a video: note_0001.png and on, 20 a
// second. "|part|parts" after the distance makes one part of them, as replayClip.
Step noteClip() {
    return call([](Driver& driver) {
        const auto times = openNoteClip(driver);
        if (!times) return;
        const auto [first, last] = *times;
        MapVisualizer* replay = driver.replay();
        const std::string clip = environment("AWOWLAB_NOTE_CLIP");
        int part = 0, parts = 1;
        if (std::count(clip.begin(), clip.end(), '|') == 5) {
            const size_t split = clip.rfind('|', clip.rfind('|') - 1);
            sscanf_s(clip.c_str() + split, "|%d|%d", &part, &parts);
        }
        const int frames = (last - first) / 50;
        for (int i = frames * part / parts; i < frames * (part + 1) / parts; ++i) {
            replay->setCurrentTime(first + i * 50);
            if (!driver.settle()) return;
            char name[24];
            std::snprintf(name, sizeof(name), "note_%04d", i + 1);
            if (!driver.capture(Screen{name, "", Stage::Replay, {}})) return;
        }
    });
}

// Many frames of the replay as it plays, for a video: play_0001.png and on.
// AWOWLAB_REPLAY_CLIP is "from ms|to ms|frames a second|camera distance at the
// start|at the end|turn a second|tilt|part|parts", the times from the pull. A video can
// be made in several parts at once, each writing its own frames. The turn and tilt
// of AWOWLAB_CAPTURE_VIEW come before the first frame.
Step replayClip() {
    return call([](Driver& driver) {
        int from = 0, to = 0, rate = 0, part = 0, parts = 0;
        float begin = 0, finish = 0, turn = 0, tilt = 0;
        if (sscanf_s(environment("AWOWLAB_REPLAY_CLIP").c_str(), "%d|%d|%d|%f|%f|%f|%f|%d|%d", &from, &to, &rate, &begin, &finish,
                     &turn, &tilt, &part, &parts) != 9 || rate < 1 || parts < 1 || to <= from) {
            reportError("AWOWLAB_REPLAY_CLIP: needs two times, a rate, two distances, a turn, a tilt and the part");
            return;
        }
        MapVisualizer* replay = driver.replay();
        const int32_t pull = replay->getPlaybackController()->getMinTime();
        // A second and a half before the first frame, so what follows the raid has caught up
        const int frames = static_cast<int>((int64_t(to) - from) * rate / 1000);
        const int first = frames * part / parts, last = frames * (part + 1) / parts;
        const int start = from + first * 1000 / rate;
        const CaptureView side = captureView().value_or(CaptureView{});
        if (side.spot) replay->standOverForCapture(side.spot->first, side.spot->second, begin);
        replay->moveCameraForCapture(begin, side.turn, side.tilt);
        for (int ms = start - 1500; ms < start; ms += 50) {
            replay->setCurrentTime(pull + (std::max)(ms, 0));
            if (!driver.frame()) return;
        }
        for (int i = first; i < last; ++i) {
            replay->setCurrentTime(pull + from + static_cast<int32_t>(int64_t(i) * 1000 / rate));
            const float along = static_cast<float>(i) / static_cast<float>(frames);
            replay->moveCameraForCapture(begin + (finish - begin) * along * along * (3 - 2 * along), i == first ? turn * i / rate : turn / rate,
                                         i == first ? tilt : 0);
            if (!driver.settle()) return;
            char name[24];
            std::snprintf(name, sizeof(name), "play_%04d", i + 1);
            if (!driver.capture(Screen{name, "", Stage::Replay, {}})) return;
        }
    });
}

// One moment of a film: when in the video, when in the pull, and where the camera
// stands. The spot is the map's, the turn and tilt are the camera's own.
struct FilmKey {
    double video = 0, log = 0;
    std::array<double, 5> camera{};  // x, y, distance, turn, tilt
};

// Camera points are joined by a curve, so it never jerks at one; the pull's time
// goes in straight lines between them, forwards or backwards.
FilmKey filmAt(const std::vector<FilmKey>& keys, double video) {
    size_t i = 0;
    while (i + 2 < keys.size() && video >= keys[i + 1].video) ++i;
    const FilmKey &a = keys[i], &b = keys[i + 1];
    const double span = b.video - a.video, t = std::clamp((video - a.video) / span, 0.0, 1.0);
    FilmKey out{video, a.log + (b.log - a.log) * t, {}};
    for (size_t c = 0; c < out.camera.size(); ++c) {
        // The slope at a point is the one between its neighbours, flat at both ends
        const auto slope = [&](size_t k) {
            if (k == 0 || k + 1 == keys.size()) return 0.0;
            return (keys[k + 1].camera[c] - keys[k - 1].camera[c]) / (keys[k + 1].video - keys[k - 1].video) * span;
        };
        const double t2 = t * t, t3 = t2 * t;
        out.camera[c] = (2 * t3 - 3 * t2 + 1) * a.camera[c] + (t3 - 2 * t2 + t) * slope(i) +
                        (3 * t2 - 2 * t3) * b.camera[c] + (t3 - t2) * slope(i + 1);
    }
    return out;
}

// Many frames of the replay filmed along a path: film_0001.png and on. AWOWLAB_FILM is
// "file|frames a second|part|parts". Each line of the file is one FilmKey: "video ms,
// ms from the pull, x, y, distance, turn, tilt". A line "scene" hides the panels, as H
// does, and "notes FILE" films with that rules file. A film can be made in several
// parts at once, each writing its own frames. With a line "play", Play Along is on
// and its keys are pressed on time; the camera then looks at the clone, not at x and y.
Step filmClip() {
    return call([](Driver& driver) {
        std::istringstream parts(environment("AWOWLAB_FILM"));
        std::string path, numbers;
        std::getline(parts, path, '|');
        std::getline(parts, numbers);
        int rate = 0, part = 0, count = 0;
        std::vector<FilmKey> keys;
        bool scene = false, playing = false;
        std::string rulesPath;
        std::ifstream file(path);
        for (std::string line; std::getline(file, line);) {
            FilmKey k;
            if (line.starts_with("scene")) scene = true;
            if (line.starts_with("play")) playing = true;
            if (line.starts_with("notes ")) rulesPath = line.substr(6);
            if (sscanf_s(line.c_str(), "%lf,%lf,%lf,%lf,%lf,%lf,%lf", &k.video, &k.log, &k.camera[0], &k.camera[1],
                         &k.camera[2], &k.camera[3], &k.camera[4]) != 7) continue;
            if (!keys.empty() && k.video <= keys.back().video) {
                reportError("AWOWLAB_FILM: its lines go forward in video time");
                return;
            }
            keys.push_back(k);
        }
        if (sscanf_s(numbers.c_str(), "%d|%d|%d", &rate, &part, &count) != 3 || rate < 1 || count < 1 || keys.size() < 2) {
            reportError("AWOWLAB_FILM: needs a file with two lines or more, a rate and the part");
            return;
        }
        MapVisualizer* replay = driver.replay();
        if (!rulesPath.empty()) {
            std::ifstream rulesFile(rulesPath);
            const std::string rules((std::istreambuf_iterator<char>(rulesFile)), std::istreambuf_iterator<char>());
            if (!replay->getAutoAnnotationTriggerManager()->loadFromJson(rules)) {
                reportError("AWOWLAB_FILM: can't read the rules in " + rulesPath);
                return;
            }
        }
        const int32_t pull = replay->getPlaybackController()->getMinTime();
        if (scene && !replay->getWindowManager()->sceneOnly()) replay->getWindowManager()->toggleSceneOnly();
        std::vector<std::pair<int32_t, int>> presses;
        if (playing) {
            driver.playAlong(true);
            // Three seconds of countdown, on the clock
            const auto started = std::chrono::steady_clock::now();
            do {
                replay->followPlayAlongForCapture();
                if (!driver.frame()) return;
            } while (!replay->isPlaybackActive() && std::chrono::steady_clock::now() - started < std::chrono::seconds(20));
            presses = replay->playAlongCastsForCapture();
            // A person's timing: up to 80 ms to either side
            for (size_t i = 0; i < presses.size(); ++i) presses[i].first += (static_cast<int>(i * 7 % 5) - 2) * 40;
            std::ranges::sort(presses);
        }
        int32_t before = 0;
        const auto place = [&](double video, double logOffset) {
            FilmKey now = filmAt(keys, video);
            const int32_t time = pull + static_cast<int32_t>((std::max)(now.log + logOffset, 0.0));
            if (playing) {
                replay->holdTimeForCapture(time);
                for (const auto& [at, key] : presses) {
                    if (before != 0 && at > before && at <= time) ImGui::GetIO().AddKeyEvent(static_cast<ImGuiKey>(key), true);
                }
                before = time;
                if (const auto clone = replay->followPlayAlongForCapture()) {
                    now.camera[0] = clone->first;
                    now.camera[1] = clone->second;
                }
            }
            replay->setCurrentTime(time);
            replay->filmCameraForCapture(static_cast<float>(now.camera[0]), static_cast<float>(now.camera[1]),
                                         static_cast<float>(now.camera[2]), static_cast<float>(now.camera[3]),
                                         static_cast<float>(now.camera[4]));
        };
        const int frames = static_cast<int>((keys.back().video - keys.front().video) * rate / 1000);
        const int first = frames * part / count, last = frames * (part + 1) / count;
        const double begin = keys.front().video + first * 1000.0 / rate;
        // A second and a half before the first frame, so what follows the raid has caught up
        // Let go before the picture is taken: that draws frames of its own, and a key held
        // through them would count again
        const auto letGo = [&] {
            for (int key = ImGuiKey_1; playing && key <= ImGuiKey_6; ++key) ImGui::GetIO().AddKeyEvent(static_cast<ImGuiKey>(key), false);
        };
        for (int ms = -1500; ms < 0; ms += 50) {
            place(playing ? keys.front().video : begin, ms);
            if (!driver.frame()) return;
            letGo();
        }
        // Play Along's score and clone come from everything played so far, so each part
        // plays the parts before it too
        for (int i = 0; playing && i < first; ++i) {
            place(keys.front().video + i * 1000.0 / rate, 0);
            if (!driver.frame()) return;
            letGo();
        }
        for (int i = first; i < last; ++i) {
            place(keys.front().video + i * 1000.0 / rate, 0);
            // Only the first has icons to wait for, the rest follow on from it
            if (i == first ? !driver.settle() : !driver.frame()) return;
            letGo();
            char name[24];
            std::snprintf(name, sizeof(name), "film_%04d", i + 1);
            if (!driver.capture(Screen{name, "", Stage::Replay, {}})) return;
        }
        replay->holdTimeForCapture(std::nullopt);
    });
}

// How long the replay's frames take with the notes as effects and as shapes, for
// the stretch openNoteClip gives, 60 frames a second of log time. The processor
// time is this thread's own, so it holds up when other programs are busy.
Step noteSpeed() {
    return call([](Driver& driver) {
        const auto processorMs = [] {
            FILETIME made, ended, kernel, user;
            GetThreadTimes(GetCurrentThread(), &made, &ended, &kernel, &user);
            const auto ms = [](FILETIME t) { return ((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10000.0; };
            return ms(kernel) + ms(user);
        };
        const auto times = openNoteClip(driver);
        if (!times) return;
        MapVisualizer* replay = driver.replay();
        AutoAnnotationTriggerManager* notes = replay->getAutoAnnotationTriggerManager();
        const std::vector<AutoAnnotationTrigger> rules = notes->getTriggers();
        for (const bool effects : {true, false}) {
            for (AutoAnnotationTrigger rule : rules) {
                if (!effects) rule.drawAs = NoteDrawAs::Shape;
                notes->updateTriggerUnsaved(rule);
            }
            replay->setCurrentTime(times->first);
            if (!driver.settle()) return;
            std::vector<double> took;
            const double before = processorMs();
            for (double ms = times->first; ms < times->second; ms += 1000.0 / 60.0) {
                replay->setCurrentTime(static_cast<int32_t>(ms));
                const auto start = std::chrono::steady_clock::now();
                if (!driver.frame()) return;
                took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            }
            if (took.empty()) return;
            const double processor = (processorMs() - before) / static_cast<double>(took.size());
            std::ranges::sort(took);
            char line[200];
            std::snprintf(line, sizeof(line),
                          "%s: %zu frames, middle %.1f ms, slowest twentieth %.1f ms, worst %.1f ms, processor %.1f ms each",
                          effects ? "Effects" : "Shapes", took.size(), took[took.size() / 2], took[took.size() * 19 / 20],
                          took.back(), processor);
            reportInfo(line);
        }
    });
}

// Downloads pulls of a report into this build's cache, for loadReport:
// AWOWLAB_FETCH_PULLS="code:fight,fight,...". Signed in as this build is; when it
// isn't, the browser opens to ask the user. Spends the user's WarcraftLogs points;
// pulls already saved cost nothing.
Step fetchPulls() {
    return call([](Driver&) {
        std::istringstream wanted(environment("AWOWLAB_FETCH_PULLS"));
        std::string code;
        std::getline(wanted, code, ':');
        UnifiedSettings::AllSettings settings;
        const bool haveSettings = UnifiedSettings::load(settings);
        WclSettings wcl = haveSettings ? WclSettings::readFrom(settings) : WclSettings{};
        if (wcl.accessToken.empty() || wcl.tokenExpiresAt <= std::time(nullptr)) {
            constexpr int kSignInSeconds = 540;
            reportInfo("Waiting for the WarcraftLogs sign-in in the browser");
            warcraftlogs::UserOAuthClient client;
            const warcraftlogs::AuthResult signedIn = client.authenticate(nullptr, kSignInSeconds);
            if (!signedIn.success) {
                reportError("WarcraftLogs sign-in: " + signedIn.errorMessage);
                return;
            }
            wcl.accessToken = signedIn.accessToken;
            wcl.tokenExpiresAt = static_cast<int64_t>(std::chrono::system_clock::to_time_t(signedIn.expiresAt));
            // Kept for next time, as the app keeps it. A settings file that is
            // there but couldn't be read is left alone.
            if (haveSettings) {
                wcl.writeTo(settings);
                UnifiedSettings::save(settings);
            }
        }
        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, (std::filesystem::path(awow::getExecutableDirectory()) / "wcl_cache").string());
        session.setUserAccessToken(wcl.accessToken);
        if (!session.initialize(code) || !session.fetchReport()) {
            reportError("The report didn't open: " + session.getLastError());
            return;
        }
        for (std::string fight; std::getline(wanted, fight, ',');) {
            try {
                session.loadFight(std::atoi(fight.c_str()));
                reportInfo("Saved pull " + fight);
            } catch (const std::exception& e) {
                reportError("Pull " + fight + ": " + e.what());
                return;
            }
        }
    });
}

Step prepareWizard() {
    return call([](Driver& driver) {
        if (!driver.benchmark(Driver::Bench::Reference)) return;
        auto& session = benchmark::BenchmarkSession::instance();
        auto wizard = std::make_shared<benchmark_ui::UIPrepareWizard>();
        auto context = std::make_shared<benchmark_ui::PrepareWizardContext>();
        benchmark_ui::fillPrepareContext(*context, session.specId(), session.mentorName(), session.spellNames());
        benchmark_ui::setPrepareIcons(*context, driver.icons());
        wizard->open();
        driver.showPanel([wizard, context]() { wizard->render(*context); });
    });
}

Step classificationReview() {
    return call([](Driver& driver) {
        if (!driver.benchmark(Driver::Bench::Reference)) return;
        auto& session = benchmark::BenchmarkSession::instance();
        auto review = std::make_shared<benchmark_ui::UIClassificationReview>();
        auto context = std::make_shared<benchmark_ui::ClassificationReviewContext>();
        context->specId = session.specId();
        context->spellNames = &session.spellNames();
        context->iconLoader = driver.icons();
        review->setVisible(true);
        driver.showPanel([review, context]() { review->render(*context); });
    });
}

// The card as the app builds it each frame; `live` adds the live status line
Step reportCard(Driver::Bench level, std::string live = {}, std::vector<double> livePulls = {}) {
    return call([level, live, livePulls](Driver& driver) {
        if (!driver.benchmark(level)) return;
        if (!livePulls.empty()) driver.liveSession(livePulls);
        // With spells still to rule on, the comparison stops and says why
        if (level == Driver::Bench::Reference) driver.compareWithRulingsPending();
        auto card = std::make_shared<benchmark_ui::UIBenchmarkReportCard>();
        card->setVisible(true);
        SpellIconLoader* icons = driver.icons();
        driver.showPanel([card, icons, live]() {
            benchmark_ui::ReportContext context =
                benchmark_ui::buildReportContext(benchmark::BenchmarkSession::instance(), icons);
            context.liveStatus = live;
            // A watch shown with pulls is reading the next one
            context.liveReading = !live.empty() && context.livePulls && !context.livePulls->empty();
            card->render(context);
        });
    });
}

// Package for AI for the player compared (AWOWLAB_BENCH_PLAYERS), written into
// the captures' folder as the app writes it
Step writePackage() {
    return call([](Driver& driver) {
        if (!driver.benchmark(Driver::Bench::Reference)) return;
        driver.writePackage();
    });
}

Step mentorPreview() {
    return call([](Driver& driver) {
        if (!driver.benchmark(Driver::Bench::Compared)) return;
        auto preview = std::make_shared<benchmark_ui::UIMentorPreview>();
        auto context = std::make_shared<benchmark_ui::MentorPreviewContext>();
        context->spellNames = benchmark::BenchmarkSession::instance().spellNames();
        context->encounterName = CurrentEncounter::instance().getName();
        context->iconLoader = driver.icons();
        preview->setVisible(true);
        driver.showPanel([preview, context]() {
            context->profile = benchmark::BenchmarkSession::instance().mentorProfile();
            if (context->profile) preview->render(*context);
        });
    });
}

// Season baselines with made-up progress, from the tools column
awow::baseline::Progress baselineProgress(awow::baseline::Step step, awow::baseline::Failure failure) {
    namespace b = awow::baseline;
    using b::SkipReason;
    b::Progress p;
    p.step = step;
    p.seasonFromDisk = true;
    p.seasonName = "Midnight Season 1";
    p.encounters = 8;
    p.rankingsDone = step > b::Step::Rankings ? 8 : 3;
    p.rankingsSaved = step > b::Step::Rankings ? 5 : 2;
    p.pullsTotal = step >= b::Step::Pulls ? 24 : 0;
    p.pullsDone = step > b::Step::Pulls ? 24 : step == b::Step::Pulls ? 9 : 0;
    p.pullsSaved = step >= b::Step::Pulls ? 6 : 0;
    p.currentEncounter = step == b::Step::Rankings ? "Ruby Life Pools" : "Ara-Kara, City of Echoes";
    p.currentPlayer = "Dorkil";
    if (step >= b::Step::Pulls) {
        p.skipped.push_back({SkipReason::NotInReport, "Ruby Life Pools", "Ashkan", {}});
    }
    if (failure == b::Failure::PointsSpent || failure == b::Failure::Paused) {
        p.pullsDone = 13;
        p.finished = true;
        p.failure = failure;
        // Paused: the points refill in 41 minutes
        if (failure == b::Failure::Paused) p.resumeAt = static_cast<int64_t>(std::time(nullptr)) + 41 * 60 - 30;
    } else if (step == b::Step::Done) {
        p.finished = true;
        p.zipPath = R"(D:\Games\AwowLab\baseline_fury_2026-11-02.zip)";
        p.fileCount = 61;
        p.zipBytes = 4300000;
        p.fights = 23;
    }
    return p;
}

Step baseline(std::optional<awow::baseline::Progress> progress, double seconds) {
    return call([progress, seconds](Driver& driver) {
        if (UILandingPage* landing = driver.landing()) {
            landing->showBaselineForCapture(progress ? &*progress : nullptr, seconds);
        }
    });
}

// A user with only a couple of fights so far: the big hero should stay
Step fewFights() {
    return call([](Driver& driver) {
        if (UILandingPage* landing = driver.landing()) {
            std::vector<IndexedSource> few;
            for (IndexedSource source : returningSources()) {
                if (source.kind != IndexedSource::Kind::Report) continue;
                std::erase_if(source.pulls, [](const IndexedPull& pull) {
                    return pull.name != "Ula'tek" && pull.name != "Temple of Sethraliss";
                });
                if (!source.pulls.empty()) few.push_back(std::move(source));
            }
            landing->setRecentFightsForCapture(std::move(few), localMs(2026, 11, 1, 23, 30), 7);
        }
    });
}

// The language button reads as the current language's name
Step clickLanguage() {
    Step step;
    step.kind = Step::Kind::Click;
    step.label = []() {
        return std::string(LocalizationManager::getLocaleDisplayName(
            LocalizationManager::instance().getLocale()));
    };
    step.window = "##LandingPage";
    return step;
}

// The screens, in the order they run. Each starts from its stage's default
// state: a fresh landing page in English, or the replay at its fixed time
// with the default panel layout.
const std::vector<Screen>& screenTable() {
    static const std::vector<Screen> table = {
        // Landing page
        {"landing__default", "First run: the setup check with a log found", Stage::Landing, {setupFound()}},
        {"landing__first-run-nothing", "First run with no Logs folder and no log yet",
         Stage::Landing, {setupNothing()}},
        {"landing__german", "Landing page in German, to check text fit",
         Stage::Landing, {german()}},
        {"landing__language-combo", "Language picker open",
         Stage::Landing, {clickLanguage()}},
        {"landing__wcl-url", "WarcraftLogs report strip: a link pasted while signed out",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::SignedOut, kCaptureReportLink)}},
        {"landing__wcl-paste", "A report link pasted into the bar's field with Ctrl+V, signed out",
         Stage::Landing, std::vector<Step>{returning(), clickKey("home.wcl_hint")} + pasteText(kCaptureReportLink)},
        {"landing__wcl-waiting", "WarcraftLogs report strip: waiting on the browser sign-in",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::Waiting, kCaptureReportLink)}},
        {"landing__wcl-error", "WarcraftLogs report strip: the sign-in was refused",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::SignInRefused, kCaptureReportLink)}},
        {"landing__wcl-report-error", "WarcraftLogs report strip: the report failed to load",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::ReportFailed, kCaptureReportLink,
                                                    "This report is private")}},
        {"wcl__spend-confirm", "Asked before a fight downloads from WarcraftLogs, with its points",
         Stage::Panel, {call([](Driver& d) {
             auto confirm = std::make_shared<awow::UISpendConfirm>("Vexamus", 12, 37);
             d.showPanel([confirm]() { confirm->render(); });
         })}},
        {"landing__wcl-points", "WarcraftLogs report strip: the hour's points are spent",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::PointsSpent, kCaptureReportLink,
                                                    "Your WarcraftLogs points for this hour are used up. They come back "
                                                    "in 23 min; fights you have opened before still load from the cache.")}},
        {"landing__wcl-invalid", "WarcraftLogs report strip: a link cut short",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::Invalid,
                                                    "https://www.warcraftlogs.com/reports/aB3dE6gH9jK")}},
        {"landing__wcl-points-tip", "WarcraftLogs report strip: the points tooltip",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::SignedOut, kCaptureReportLink),
                          hover("Points", "##LandingPage")}},
        {"landing__wcl-narrow", "WarcraftLogs report strip in a narrow window: the field moves into it",
         Stage::Landing, {returning(), reportStrip(ReportStrip::State::Empty, "")}},
        {"tools__package-done", "Package for AI written: the zip in the strip under the bar",
         Stage::Landing, {returning(), call([](Driver& d) {
             ToolResult result;
             result.open = true;
             result.ok = true;
             result.caption = L("common.package_a_fight_for_ai");
             result.file = "review_encounter_retribution_20261102.zip";
             result.path = R"(D:\Games\AwowLab\review_encounter_retribution_20261102.zip)";
             result.status = LF("package.done", "Vashnik the Malignant", "Wafulol", 12, "1.8 MB");
             if (UILandingPage* landing = d.landing()) landing->setToolResult(result);
         })}},
        {"tools__baseline", "Season baselines: the choices and what a run will cost",
         Stage::Landing, {returning(), baseline(std::nullopt, 0.0)}},
        {"tools__baseline-running", "Season baselines: a run part way through its pulls",
         Stage::Landing, {returning(), baseline(baselineProgress(awow::baseline::Step::Pulls,
                                                                 awow::baseline::Failure::None), 72.0)}},
        {"tools__baseline-done", "Season baselines: done, the zip in the strip",
         Stage::Landing, {returning(), baseline(baselineProgress(awow::baseline::Step::Done,
                                                                 awow::baseline::Failure::None), 108.0)}},
        {"tools__baseline-points", "Season baselines: the hour's points ran out part way",
         Stage::Landing, {returning(), baseline(baselineProgress(awow::baseline::Step::Pulls,
                                                                 awow::baseline::Failure::PointsSpent), 64.0)}},
        {"tools__baseline-paused", "Season baselines: paused part way to keep the hour's points",
         Stage::Landing, {returning(), baseline(baselineProgress(awow::baseline::Step::Pulls,
                                                                 awow::baseline::Failure::Paused), 64.0)}},
        {"landing__settings", "Settings: logs folder, text size, language, files, WarcraftLogs",
         Stage::Landing, {returning(), clickKey("common.settings", "##LandingPage")}},
        {"landing__settings-backup", "Home Settings scrolled to Backup: the same rows as the replay's tab",
         Stage::Landing, {returning(), clickKey("common.settings", "##LandingPage"), scroll("", -7.0f, "##Settings")}},
        {"landing__settings-150", "Settings at 150% text size, the fonts drawn sharp at that size",
         Stage::Landing, {returning(), clickKey("common.settings", "##LandingPage"),
                          call([](Driver&) { awlui::RequestUiScale(1.5f); })}},
        {"landing__compare-prepare", "Save a reference: where it comes from",
         Stage::Landing, {clickKey("common.save_a_reference", "##Tools")}},
        {"landing__baselines", "Season baselines menu in the tools column",
         Stage::Landing, {clickKey("home.baselines_title", "##Tools")}},
        {"landing__compare-picker", "Compare a pull: references and the chosen boss's pulls",
         Stage::Landing, {returning(), clickKey("common.compare_a_pull", "##Tools")}},
        {"landing__returning", "Home page for a returning user: recent fights grouped by day",
         Stage::Landing, {returning()}},
        {"landing__returning-hover", "Returning user, the first row hovered with its actions",
         Stage::Landing, {returning(), hover("Sszorak", "##recent")}},
        {"landing__returning-menu", "Returning user, the first row's menu open",
         Stage::Landing, {returning(), hover("Sszorak", "##recent"), click("##more", "##recent")}},
        {"landing__returning-raid", "Returning user, recent fights filtered to raids",
         Stage::Landing, {returning(), clickKey("common.raid", "##LandingPage")}},
        {"landing__filter-difficulty", "Raids, with the difficulty filter open",
         Stage::Landing, {returning(), clickKey("common.raid", "##LandingPage"),
                          clickKey("home.filter_difficulty_any", "##LandingPage")}},
        {"landing__filter-mythic", "Raids, Mythic only",
         Stage::Landing, {returning(), clickKey("common.raid", "##LandingPage"),
                          clickKey("home.filter_difficulty_any", "##LandingPage"), clickKey("difficulty.mythic")}},
        {"landing__order-encounter", "Recent fights grouped by boss",
         Stage::Landing, {returning(), clickKey("home.order_date", "##LandingPage"), clickKey("home.order_encounter")}},
        {"landing__order-encounter-raid", "Raids grouped by boss",
         Stage::Landing, {returning(), clickKey("common.raid", "##LandingPage"),
                          clickKey("home.order_date", "##LandingPage"), clickKey("home.order_encounter")}},
        {"landing__this-build-encounter", "This build's own fights grouped by boss (varies by machine)",
         Stage::Landing, {call([](Driver& d) { d.useBuildReportCache(); }), clickKey("home.order_date", "##LandingPage"),
                          clickKey("home.order_encounter")}},
        {"landing__pick-package", "Package a fight for AI: picking a fight in the list",
         Stage::Landing, {returning(), clickKey("common.package_a_fight_for_ai", "##Tools"), hover("Sszorak", "##recent")}},
        {"landing__pick-reference", "Save a reference from a fight in the list",
         Stage::Landing, {returning(), clickKey("home.add_reference", "##Tools"), clickKey("prepare.source_list")}},
        {"landing__this-season", "This build's own fights, this season only, grouped by boss (varies by machine)",
         Stage::Landing, {call([](Driver& d) { d.useBuildReportCache(); }), clickKey("home.order_date", "##LandingPage"),
                          clickKey("home.order_encounter"), clickKey("home.filter_date_any", "##LandingPage"),
                          clickKey("home.filter_date_season")}},
        // Opens the purge panel only: nothing here clicks a delete
        {"landing__cleanup", "Cleanup: the purge panel open over this build's cache (varies by machine)",
         Stage::Landing, {call([](Driver& d) { d.useBuildReportCache(); }), clickKey("cleanup.purge", "##Tools")}},
        {"landing__filter-date", "The date filter open",
         Stage::Landing, {returning(), clickKey("home.filter_date_any", "##LandingPage")}},
        {"landing__filter-empty", "Filters that keep nothing: keys of +15 and up played today",
         Stage::Landing, {returning(), clickKey("common.mythic_plus", "##LandingPage"),
                          clickKey("home.filter_key_any", "##LandingPage"), click("+15 and up"),
                          clickKey("home.filter_date_any", "##LandingPage"), clickKey("common.today")}},
        {"landing__notice-error", "A combat log failed to open: the notice across the top",
         Stage::Landing, {returning(), call([](Driver& driver) {
             if (UILandingPage* landing = driver.landing()) {
                 landing->setNotice(awlui::Status::Error,
                                    LF("home.load_failed", "WoWCombatLog-110126_194502.txt",
                                       L("home.reason_unreadable")));
             }
         })}},
        {"landing__spell-names-korean", "Korean, spell names not read yet: the same question with a Korean name in it",
         Stage::Landing, {call([](Driver& d) { d.setLocale(Locale::ko_KR); })}},
        {"landing__spell-names", "German, spell names not read yet: asks for the game folder, or says the game lacks German",
         Stage::Landing, {german()}},
        {"landing__this-build", "The home page from this build's own fight index and cache (varies by machine)",
         Stage::Landing, {call([](Driver& d) { d.useBuildReportCache(); })}},
        {"landing__few", "Two fights so far",
         Stage::Landing, {fewFights()}},
        {"landing__returning-missing", "Returning user, a row whose combat log has moved, hovered",
         Stage::Landing, {returning(), hover("Murder Row", "##recent")}},
        {"landing__returning-german", "Returning user in German, to check the columns fit",
         Stage::Landing, {german(), returning()}},

        // Loading screen
        {"loading__report", "Loading screen: a WarcraftLogs fight downloading, part way",
         Stage::Loading, {call([](Driver& d) { d.setLoading(LF("wcl.progress_page", 3), 0.42f); })}},
        {"loading__unknown", "Loading screen with no known progress yet",
         Stage::Loading, {call([](Driver& d) { d.setLoading(L("loading.starting"), -1.0f); })}},

        {"progress__everyone", "Progress report: the raid, with one player's hits opened", Stage::Panel, {progressReport(false, "Ashvane", 0)}},
        {"progress__pick", "Progress report as it opens", Stage::Panel, {progressReport(false)}},
        {"progress__plan", "Progress report: the raid's note against the pulls", Stage::Panel, {progressPlan(true, 4)}},
        {"progress__plan-german", "The same in German", Stage::Panel, {german(), progressPlan(true, 4)}},
        {"progress__habits", "Progress report: no note, so what the raid usually does", Stage::Panel, {progressPlan(false)}},
        {"progress__me-plan", "Progress report: one player's cooldowns below their mistakes", Stage::Panel, {progressReport(true, "Marrow", -1)}},
        {"progress__deaths", "Progress report: early deaths opened", Stage::Panel, {progressReport(false, "Oakenfist", -1)}},
        {"progress__me", "Progress report: one player against the raid", Stage::Panel, {progressReport(true, "Ashvane", 1)}},
        {"progress__me-german", "The same in German", Stage::Panel, {german(), progressReport(true, "Ashvane", 1)}},

        {"preview__first", "Boss preview opened from the home page (needs a pack in PNG/BossPreviews)",
         Stage::Panel, {bossPreview(0, 0)}},
        {"preview__advanced", "Boss preview: a cast to interrupt, with its Advanced ability details", Stage::Panel,
         {advancedDetails(), bossPreview(1325658, 2500)}},
        {"preview__advanced-difficulty", "The same for one that differs by difficulty", Stage::Panel,
         {advancedDetails(), bossPreview(1306935, 4000)}},
        {"preview__advanced-german", "Its longer words", Stage::Panel,
         {advancedDetails(), call([](Driver& d) { d.setLocale(Locale::de_DE); }), bossPreview(1306935, 4000)}},
        {"preview__advanced-russian", "And in Russian", Stage::Panel,
         {advancedDetails(), call([](Driver& d) { d.setLocale(Locale::ru_RU); }), bossPreview(1317550, 2500)}},
        {"preview__advanced-korean", "And in Korean", Stage::Panel,
         {advancedDetails(), call([](Driver& d) { d.setLocale(Locale::ko_KR); }), bossPreview(1317550, 2500)}},
        {"preview__heavenfall", "Boss preview: Heavenfall's beam falling", Stage::Panel, {bossPreview(1315638, 3500)}},
        {"preview__beam", "Boss preview: an ally's beam in the intermission", Stage::Panel, {bossPreview(1315612, 6000)}},
        {"preview__decal", "Boss preview: a marked circle on the floor, under a creature's heading", Stage::Panel, {bossPreview(1334477, 1500)}},
        {"preview__crash", "Boss preview: a burst where its tell was", Stage::Panel, {bossPreview(1332589, 8300)}},
        {"preview__deadline", "Boss preview: a twelve second mark going off", Stage::Panel, {bossPreview(1323290, 12200)}},
        {"preview__impact", "Boss preview, Vixilath: a star landing as its mark ends", Stage::Panel, {bossPreview(1308158, 9800)}},
        {"preview__adds", "Boss preview, Gemellus Prime: the creatures an ability brings in", Stage::Panel, {bossPreview(1318509, 9500)}},
        {"preview__crystals", "Boss preview, Azhemoth: crystals listed under an ability", Stage::Panel, {bossPreview(1308551, 3000)}},
        {"preview__constructs", "Boss preview, Echo of Archaedas: two kinds of construct", Stage::Panel, {bossPreview(1321060, 3000)}},
        {"preview__kethrezar", "Boss preview, Keth'rezar", Stage::Panel, {bossPreview(1309589, 4000)}},
        {"preview__eccutus", "Boss preview, Forgewatcher Eccutus", Stage::Panel, {bossPreview(1319247, 3000)}},
        {"preview__oracle", "Boss preview, The Oracle: a shared hit landing", Stage::Panel, {bossPreview(1319371, 6800)}},
        {"preview__setup", "Boss preview: getting the art from the game", Stage::Panel, {previewSetup({})}},
        {"preview__setup-done", "Boss preview: the art is there", Stage::Panel,
         {previewSetup(game_files::ArtSetup::Report{.made = 8, .files = {4833}})}},
        {"preview__setup-partly", "Boss preview: some of the art couldn't be had", Stage::Panel,
         {previewSetup(game_files::ArtSetup::Report{.made = 6, .notInGame = 2, .files = {3100, 14, 0, 3, 5}})}},
        {"preview__setup-failed", "Boss preview: the game folder couldn't be read", Stage::Panel,
         {previewSetup(game_files::ArtSetup::Report{.problem = game_files::ArtSetup::Problem::Unreadable})}},
        {"preview__setup-working", "Boss preview: really getting the art (needs the game installed)", Stage::Panel,
         previewSetupRun(SetupEnd::Working)},
        {"preview__setup-stopped", "Boss preview: getting the art, stopped part way", Stage::Panel,
         previewSetupRun(SetupEnd::Stopped)},
        {"preview__setup-opened", "Boss preview: got the art and opened it", Stage::Panel, previewSetupRun(SetupEnd::Opened)},
        {"preview__setup-again", "Boss preview: the setup page from its button under the abilities (needs packs)", Stage::Panel,
         {bossPreview(0, 0), clickKey("preview.setup_change")}},
        {"preview__clip", "Boss preview: the frames of a video, see bossPreviewClip", Stage::Panel, {bossPreviewClip()}},
        {"preview__sky", "Boss preview: meteors about to land", Stage::Panel, {bossPreview(1336681, 3350)}},
        {"preview__wide", "Boss preview: an effect too big for the usual view", Stage::Panel, {bossPreview(1336681, 4500)}},

        // Pickers and the benchmark screens, over the test log's first encounter.
        // The ones with spells still to rule on come first: ruling is one way.
        {"picker__players", "Player picker: who in this log, for a reference or a comparison",
         Stage::Panel, {playerPicker(false)}},
        {"picker__players-raid", "Player picker for a twenty-player raid, the user's own character under the cursor",
         Stage::Panel, {playerPicker(true)}},
        {"picker__fights", "WarcraftLogs fight list for this build's biggest cached report (varies by machine)",
         Stage::Panel, {fightList()}},
        {"benchmark__wizard", "Save a reference, step 1: spells to rule on",
         Stage::Panel, {prepareWizard()}},
        {"benchmark__wizard-phases", "Save a reference, step 2: phase rules",
         Stage::Panel, {prepareWizard(), clickKey("prepare.next_phases")}},
        {"benchmark__wizard-splits", "Save a reference, step 2 with three splits, one that never fires",
         Stage::Panel, {prepareWizard(), call([](Driver&) {
             // Rules live in memory only: a capture never writes settings
             const uint32_t encounter = CurrentEncounter::instance().getId();
             auto& phases = PhaseSettings::instance();
             PhaseSettings::PhaseRule cast;
             cast.kind = PhaseSettings::RuleKind::SpellCast;
             cast.spellId = 388537;
             cast.offsetMs = -2000;
             phases.addRule(encounter, cast);
             PhaseSettings::PhaseRule time;
             time.kind = PhaseSettings::RuleKind::Elapsed;
             time.elapsedMs = 80000;
             time.label = "Burn";
             phases.addRule(encounter, time);
             PhaseSettings::PhaseRule emote;
             emote.kind = PhaseSettings::RuleKind::Emote;
             emote.emoteText = "The academy's wards will not hold you!";
             phases.addRule(encounter, emote);
         }), clickKey("prepare.next_phases")}},
        {"benchmark__wizard-weights", "Save a reference, step 3: mob weights",
         Stage::Panel, {prepareWizard(), clickKey("prepare.next_phases"), clickKey("prepare.next_weights")}},
        {"benchmark__review", "Spell classification review with rulings pending",
         Stage::Panel, {classificationReview()}},
        {"benchmark__card-blocked", "Compare result blocked: spells still to rule on",
         Stage::Panel, {reportCard(Driver::Bench::Reference)}},
        {"benchmark__preview", "Saving a reference, step 4 Check: the reference on its time axis",
         Stage::Panel, {mentorPreview()}},
        {"benchmark__card", "Compare result: findings (the player compared against themself)",
         Stage::Panel, {reportCard(Driver::Bench::Compared)}},
        {"benchmark__card-cooldowns", "Compare result: cooldowns tab",
         Stage::Panel, {reportCard(Driver::Bench::Compared), clickKey("common.cooldowns")}},
        // Run on its own: it rules two cooldowns, which every later
        // comparison in the same run would then carry
        {"benchmark__card-cooldowns-ruled", "Compare result: cooldowns tab with Avenging Wrath and Divine Toll ruled",
         Stage::Panel, {call([](Driver& d) {
                            if (!d.benchmark(Driver::Bench::Reference)) return;
                            auto& store = benchmark::ClassificationStore::instance();
                            const uint16_t spec = benchmark::BenchmarkSession::instance().specId();
                            store.confirmSpell(spec, 31884, benchmark::CastRole::MajorCooldown);
                            store.confirmSpell(spec, 375576, benchmark::CastRole::MajorCooldown);
                        }),
                        reportCard(Driver::Bench::Compared), clickKey("common.cooldowns")}},
        {"benchmark__card-damage", "Compare result: damage tab",
         Stage::Panel, {reportCard(Driver::Bench::Compared), clickKey("common.damage")}},
        {"benchmark__card-movement", "Compare result: movement tab",
         Stage::Panel, {reportCard(Driver::Bench::Compared), clickKey("benchmark.tab.movement")}},
        {"benchmark__card-over-time", "Compare result: over time tab",
         Stage::Panel, {reportCard(Driver::Bench::Compared), clickKey("benchmark.tab.over_time")}},
        {"benchmark__package", "Writes the package for AI of the player compared, see writePackage", Stage::Panel, {writePackage()}},
        {"benchmark__card-live", "Watching live: seven pulls, one skipped, reading the eighth",
         Stage::Panel, {reportCard(Driver::Bench::Compared, "Reading pull 8\xE2\x80\xA6",
                                   {0.86, 0.9, 0.0, 0.93, 1.03, 0.97, 0.99})}},

        // Encounter selector
        {"encounters__list", "Encounter selector after opening the test combat log",
         Stage::Encounters, {}},
        {"encounters__selected", "Encounter selector with the pull's row hovered",
         Stage::Encounters, {hover("Vexamus")}},

        // Replay view
        {"replay__main", "Replay view with the default panels, paused 30% into the fight",
         Stage::Replay, {}},
        {"notes__icon", "A map note's icon pointed at; the pull and moment are AWOWLAB_CAPTURE_REPORT and _VIEW",
         Stage::Replay, whenStill() + std::vector<Step>{pointAtNoteIcon()} + waitFrames(3)},
        {"notes__clip", "Replay: the frames of a video, see noteClip", Stage::Replay, {noteClip()}},
        {"replay__clip", "The replay playing: the frames of a video, see replayClip", Stage::Replay, {replayClip()}},
        {"replay__film", "The replay filmed along a path: the frames of a video, see filmClip", Stage::Replay, {filmClip()}},
        {"replay__film-deaths", "The same with the meter on deaths", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Deaths) + std::vector<Step>{filmClip()}},
        {"replay__clip-cooldowns", "The same with Raid cooldowns open", Stage::Replay,
         viewMenu("common.raid_cooldowns") + std::vector<Step>{replayClip()}},
        {"notes__speed", "Times the replay with notes as effects and as shapes, see noteSpeed", Stage::Replay, {noteSpeed()}},
        {"notes__fetch", "Saves pulls for the notes captures, see fetchPulls", Stage::Panel, {fetchPulls()}},
        {"notes__draw-as", "Map notes: a rule that can play its real effect, open; see noteClip for the pull",
         Stage::Replay, std::vector<Step>{noteClip()} +
                            mapNotesWith({onMapNotes([](MapNotesPanel& n) { n.selectFirstRuleForCapture(); })}) +
                            waitFrames(4)},
        {"replay__player-selected", "A player selected by clicking it on the map",
         Stage::Replay, {selectPlayer()}},
        {"playalong__layer", "Play Along over the replay as the busiest player, paused",
         Stage::Replay, {call([](Driver& d) { d.playAlong(false); })}},
        {"playalong__countdown", "Play Along counting down after the play button",
         Stage::Replay, {call([](Driver& d) { d.playAlong(true); })}},
        {"playalong__return-confirm", "Play Along: Esc asks before going back to the replay",
         Stage::Replay, {call([](Driver& d) { d.playAlong(false); }), press(ImGuiKey_Escape)}},
        {"playalong__setup", "Play Along set up inside the replay: picking the player",
         Stage::Replay, {call([](Driver& d) { d.playAlongSetup(false); })}},
        {"playalong__setup-key-waiting", "Play Along keys: a key cell clicked, waiting for the press",
         Stage::Replay, {call([](Driver& d) { d.playAlongSetup(true); }), clickKey("playalong.set_a_key")}},
        {"playalong__setup-key-set", "Play Along keys: Shift+3 pressed for the first spell",
         Stage::Replay, {call([](Driver& d) { d.playAlongSetup(true); }), clickKey("playalong.set_a_key"),
                         call([](Driver&) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true); }),
                         press(ImGuiKey_3),
                         call([](Driver&) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false); })}},
        {"playalong__setup-key-refused", "Play Along keys: W refused, Play Along walks with it",
         Stage::Replay, {call([](Driver& d) { d.playAlongSetup(true); }), clickKey("playalong.set_a_key"),
                         press(ImGuiKey_W)}},
        {"playalong__setup-keys", "Play Along set up inside the replay, on the busiest player's keys",
         Stage::Replay, {call([](Driver& d) { d.playAlongSetup(true); })}},
        {"replay__menu-panels", "The bar's Panels menu open", Stage::Replay, {click("Panels*", "##SceneBar")}},
        {"replay__layout-free", "The Free layout: the same places, and the panels move and resize",
         Stage::Replay, {click("Free", "##SceneBar")}},
        {"replay__menu-tools", "The bar's Tools menu open", Stage::Replay, {clickKey("common.tools", "##SceneBar")}},
        {"replay__reset-layout-confirm", "View > Reset Layout asks first",
         Stage::Replay, viewMenu("menu.reset_layout")},
        {"replay__help", "Keyboard help (F1)", Stage::Replay, {press(ImGuiKey_F1)}},
        {"replay__map-context-menu", "Right-click on an empty spot of the map: markers, shapes, Map notes",
         Stage::Replay, {rightClickPoint(emptyMapSpot)}},
        {"replay__map-context-hover", "The map menu with the skull hovered: its name under the menu",
         Stage::Replay, std::vector<Step>{rightClickPoint(emptyMapSpot), hover("Skull marker")} + waitFrames(4)},
        {"replay__map-context-keyboard", "The map menu driven by keys: the focus ring on a cell",
         Stage::Replay, {rightClickPoint(emptyMapSpot), press(ImGuiKey_UpArrow), press(ImGuiKey_UpArrow),
                         press(ImGuiKey_RightArrow), press(ImGuiKey_RightArrow)}},
        {"replay__player-context-menu", "Right-click on a player on the map",
         Stage::Replay, {rightClickPoint(playerOnMap)}},
        {"replay__player-add-to-map", "Player menu, Add to map open: shapes that follow, markers at their spot",
         Stage::Replay, std::vector<Step>{rightClickPoint(playerOnMap), hover("Add to map")} + waitFrames(8)},
        {"replay__player-context-death-tip", "Player menu, the disabled Watch their death with its reason",
         Stage::Replay, std::vector<Step>{rightClickPoint(playerOnMap), hover("Watch their death")} + waitFrames(16)},
        {"replay__player-context-keys", "Shift+F10 on the selected player: their menu at the unit",
         Stage::Replay, {selectPlayer(), call([](Driver&) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true); }),
                         press(ImGuiKey_F10), call([](Driver&) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false); })}},
        {"replay__boss-spell-menu", "Right-click on a boss cast on the band: the menu opens upward",
         Stage::Replay, {rightClickPoint(bossCastOnBand)}},
        {"replay__map-context-selected", "Right-click on a placed circle: the note's menu",
         Stage::Replay, {noteMenuAt(emptyMapSpot, false)}},
        {"replay__marker-note-menu", "Right-click on a placed star: swap the marker in one click",
         Stage::Replay, {noteMenuAt(emptyMapSpot, true)}},
        {"replay__map-delete-confirm", "The note's menu, Delete asks in the menu, Keep has the keys",
         Stage::Replay, {noteMenuAt(emptyMapSpot, false), clickKey("common.delete")}},
        {"replay__note-delete-key", "Del on a selected note: the question at the note",
         Stage::Replay, {addNoteAt(emptyMapSpot, false), press(ImGuiKey_Delete)}},
        {"replay__error-popup", "Parse warnings: the strip under the bar",
         Stage::Replay, {logExampleError(), onWindows([](UIWindowManager& w) { w.showWarningsNow(); })}},
        {"replay__error-popup-clear-confirm", "Parse warnings: Details open under the strip",
         Stage::Replay, {logExampleError(), onWindows([](UIWindowManager& w) { w.showWarningsNow(); }),
                         clickKey("warnings.details", "##WarningsStrip")}},
        {"replay__warnings-chip", "Parse warnings after the strip was closed: the count in the bar",
         Stage::Replay, {logExampleError(), onWindows([](UIWindowManager& w) { w.foldWarnings(); })}},
        {"replay__snapshot-saved", "A snapshot saved: the strip with the file, its folder and size",
         Stage::Replay, {onWindows([](UIWindowManager& w) {
             SnapshotSaveResult result;
             result.outcome = SnapshotSaveResult::Outcome::Saved;
             result.path = R"(D:\Games\AwowLab\Snapshots\Vexamus Kill 0-21 to 0-36.awsnap)";
             result.bytes = 421888;
             w.snapshotFinished(result);
         })}},
        {"replay__snapshot-failed", "A snapshot not saved: the reason, and Try again",
         Stage::Replay, {onWindows([](UIWindowManager& w) {
             SnapshotSaveResult result;
             result.outcome = SnapshotSaveResult::Outcome::Failed;
             result.path = R"(D:\Games\AwowLab\Snapshots\Vexamus.awsnap)";
             result.error = "The folder can't be written to.";
             w.snapshotFinished(result);
         })}},
        {"debug__glyph-sheet", "The eight markers, four shapes and the warning sign at 18 and 32",
         Stage::Panel, {call([](Driver& d) { d.showPanel(drawGlyphSheet); })}},
        {"debug__showcase-forms", "awlui form rows: every control, and the states a row can be in",
         Stage::Panel, {call([](Driver& d) { d.showPanel(showcase::drawForms); }), hover("Scale slider", "##showcase")}},
        {"debug__showcase-lists", "awlui lists: a split pane, checks and tags on ledger lines, a check matrix, chips",
         Stage::Panel, {call([](Driver& d) {
             SpellIconLoader* icons = d.icons();
             showcase::loadIcons(icons);
             d.showPanel([icons]() { showcase::drawLists(icons); });
         })}},
        {"debug__showcase-time", "awlui spell icons, unit cells, a moving window of time, a health chart, a sentence",
         Stage::Panel, {call([](Driver& d) {
             SpellIconLoader* icons = d.icons();
             showcase::loadIcons(icons);
             d.showPanel([icons]() { showcase::drawTime(icons); });
         })}},
        {"debug__showcase-open-combo", "awlui form rows with the pattern combo open on a disabled item",
         Stage::Panel, {call([](Driver& d) { d.showPanel(showcase::drawForms); }), click("Pattern", "##showcase"),
                        hover("Striped")}},
        {"debug__showcase-open-colour", "awlui form rows with the colour panel open",
         Stage::Panel, {call([](Driver& d) { d.showPanel(showcase::drawForms); }), click("Body colour", "##showcase")}},
        {"debug__showcase-german", "awlui form rows in German",
         Stage::Panel, {german(), call([](Driver& d) { d.showPanel(showcase::drawForms); }),
                        hover("Scale slider", "##showcase")}},
        {"debug__showcase-german-lists", "awlui lists in German",
         Stage::Panel, {german(), call([](Driver& d) {
             SpellIconLoader* icons = d.icons();
             showcase::loadIcons(icons);
             d.showPanel([icons]() { showcase::drawLists(icons); });
         })}},
        {"debug__frame-profiler", "Frame profiler (Ctrl+Shift+P) over a replay, after a second of frames",
         Stage::Replay, std::vector<Step>{profilerOn()} + waitFrames(400)},
        {"debug__frame-profiler-home", "Frame profiler on the home page",
         Stage::Landing, std::vector<Step>{returning(), profilerOn()} + waitFrames(400)},
        {"debug__showcase-150", "awlui form rows at 150% text",
         Stage::Panel, {call([](Driver& d) { d.showPanel(showcase::drawForms); }),
                        call([](Driver&) { awlui::RequestUiScale(1.5f); })}},

        // Panels open by default
        {"playback__panel", "Playback controls, brought to the front",
         Stage::Replay, {focus("Playback")}},
        {"raid-frames__panel", "Raid frames, brought to the front",
         Stage::Replay, {focus("Raid Frames")}},
        {"raid-frames__context-menu", "Right-click on a raid frame: the player's menu",
         Stage::Replay, {focus("Raid Frames"), rightClickPoint(itemWith("awl.raidframes", "##cell"))}},
        {"enemy-grid__context-menu", "Right-click on an enemy grid cell: the enemy's menu",
         Stage::Replay, viewMenu("common.enemy_grid") + rightClickPoint(itemWith("awl.enemygrid", "##cell"))},
        {"deaths__panel", "Deaths list, brought to the front (the test log has no deaths)",
         Stage::Replay, {focus("Deaths")}},
        {"deaths__analysis", "Deaths list with the first death's analysis window open (none in the test log)",
         Stage::Replay, {onWindows([](UIWindowManager& w) { w.openDeathAnalysisForCapture(); })}},
        {"death-recap__player", "Death recap of the first player who died; with no deaths, the recap saying so",
         Stage::Replay, {onWindows([](UIWindowManager& w) { w.openDeathRecapForCapture(); })}},
        {"death-recap__events", "Death recap scrolled down to the health chart and the hits before the death",
         Stage::Replay, {onWindows([](UIWindowManager& w) { w.openDeathRecapForCapture(); }),
                         scroll("", -12.0f, "##split_right")}},
        {"avoidance__breakdown", "Avoidance breakdown (the overlay's) for the player who avoided the most",
         Stage::Replay, {onWindows([](UIWindowManager& w) { w.openAvoidanceForCapture(); })}},

        // View menu panels
        {"view__enemy-grid", "Enemy grid", Stage::Replay, viewMenu("common.enemy_grid")},
        {"view__enemy-grid-others", "Enemy grid on its Others tab: friendly, unnamed and pet units by name",
         Stage::Replay, viewMenu("common.enemy_grid") + clickKey("enemygrid.tab_others", "awl.enemygrid")},
        {"view__minimap", "2D minimap in its place under the right column", Stage::Replay, viewMenu("menu.minimap_2d")},
        {"view__minimap-free", "Free layout: the 2D minimap as a window of its own",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar")} + viewMenu("menu.minimap_2d")},
        {"view__player", "Selected player: cooldowns and recent casts for the selected player",
         Stage::Replay, selected(viewMenu("panels.player_cds"))},
        {"view__player-buffs", "Buffs on the selected player",
         Stage::Replay, selected(viewMenu("common.player_buffs"))},
        {"view__player-debuffs", "Debuffs on the selected player",
         Stage::Replay, selected(viewMenu("common.player_debuffs"))},
        {"view__player-no-player", "Selected player with nobody selected: the group as names to pick",
         Stage::Replay, viewMenu("panels.player_cds")},
        {"view__player-buffs-no-player", "Player buffs with nobody selected",
         Stage::Replay, viewMenu("common.player_buffs")},
        {"view__raid-cooldowns", "Raid cooldowns on the Major tab", Stage::Replay, viewMenu("common.raid_cooldowns")},
        {"view__raid-cooldowns-2", "Raid cooldowns on the Minor tab",
         Stage::Replay, viewMenu("common.raid_cooldowns") + clickKey("raidcd.tab_minor", "awl.raidcds")},
        {"view__raid-cooldowns-3", "Raid cooldowns on the Utility tab",
         Stage::Replay, viewMenu("common.raid_cooldowns") + clickKey("common.utility", "awl.raidcds")},
        {"view__raid-cooldowns-menu", "Raid cooldowns' menu",
         Stage::Replay, viewMenu("common.raid_cooldowns") + click("##raidcd_more", "awl.raidcds")},
        {"view__raid-cooldowns-split", "Free layout: Raid cooldowns opened as three panels side by side",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar")} + viewMenu("common.raid_cooldowns") +
                            click("##raidcd_more", "awl.raidcds") + clickKey("raidcd.split")},
        {"view__selected-and-raid-cooldowns", "Selected player and Raid cooldowns open together, a player selected",
         Stage::Replay, selected(viewMenu("panels.player_cds") + viewMenu("common.raid_cooldowns"))},
#ifndef NDEBUG
        {"view__aura-debug", "Aura debug, from the View menu's Debug sub-menu (debug builds)",
         Stage::Replay, toolsMenu("common.aura_debug")},
#endif
        {"view__mob-weighting", "Mob weights in the side sheet", Stage::Replay, viewMenu("common.mob_weights_more")},
        {"view__mob-weighting-changed", "Mob weights with one weight changed, on the Changed tab",
         Stage::Replay, std::vector<Step>{call([](Driver&) { MobWeightSettings::instance().weights[196694] = 0.25f; })} +
                            viewMenu("common.mob_weights_more") + clickKey("mobweight.tab_changed", "awl.mobweights")},
        {"view__mob-weighting-reset-confirm", "Mob weighting, Reset all weights asks first",
         Stage::Replay, std::vector<Step>{call([](Driver&) { MobWeightSettings::instance().weights[196694] = 0.25f; })} +
                            viewMenu("common.mob_weights_more") + clickKey("mobweight.use_defaults_all", "awl.mobweights")},

        // Spells: where each spec's spells show
        {"spells__default", "Spells opened with nobody selected: the pull's first spec",
         Stage::Replay, viewMenu("menu.spells")},
        {"spells__selected", "Spells opened with a player selected: their spec",
         Stage::Replay, selected(viewMenu("menu.spells"))},
        {"spells__spec-menu", "Spells, the spec menu open",
         Stage::Replay, viewMenu("menu.spells") + onWindows([](UIWindowManager& w) { w.openSpellsMenuForCapture(1); })},
        {"spells__role-menu", "Spells, a spell's role menu open",
         Stage::Replay, viewMenu("menu.spells") + onWindows([](UIWindowManager& w) { w.openSpellsMenuForCapture(2); })},
        {"spells__buffs", "Spells on the Buffs tab",
         Stage::Replay, viewMenu("menu.spells") + clickKey("common.buffs", "awl.spells")},
        {"spells__debuffs", "Spells on the Debuffs tab",
         Stage::Replay, viewMenu("menu.spells") + clickKey("common.debuffs", "awl.spells")},

        // The band's menu and Boss casts shown
        {"band__menu", "The band's menu", Stage::Replay, {click("##band_more", "PlaybackBand")}},
        {"band__boss-casts-shown", "Boss casts shown, from the band's menu",
         Stage::Replay, {click("##band_more", "PlaybackBand"), clickKey("band.boss_casts_shown")}},

        // Meters
        {"meter__default", "Meter 1 as a first visit opens it", Stage::Replay, {showMeter1()}},
        {"meter__meter-2", "Meter 2", Stage::Replay, viewMenu("common.meter_2")},
        {"meter__meter-3", "Meter 3", Stage::Replay, viewMenu("common.meter_3")},
        {"meter__view-combo", "Meter 1, view menu open",
         Stage::Replay, std::vector<Step>{showMeter1()} + clickKey("meter.view.damage_done", "awl.meter1")},
        {"meter__time-combo", "Meter 1, time menu open",
         Stage::Replay, std::vector<Step>{showMeter1()} + clickKey("meter.time.up_to_now", "awl.meter1")},
        {"meter__more-menu", "Meter 1, its more menu open",
         Stage::Replay, std::vector<Step>{showMeter1()} + click("##meter_more", "awl.meter1")},
        {"meter__phase-editor", "Phase editor opened from meter 1's time menu",
         Stage::Replay, std::vector<Step>{showMeter1()} + clickKey("meter.time.up_to_now", "awl.meter1") +
                        clickKey("meter.time.edit_phases")},
        {"meter__row-context-menu", "Right-click on the top row in meter 1",
         Stage::Replay, std::vector<Step>{showMeter1()} + rightClick("##line", "awl.meter1")},
        {"meter__row-tooltip", "The top row of meter 1 hovered",
         Stage::Replay, std::vector<Step>{showMeter1()} + hover("##line", "awl.meter1")},
        {"meter__empty", "Meter 1 in Up to now at the pull's first moment",
         Stage::Replay, std::vector<Step>{showMeter1()} + replayAtStart()},
        {"meter__view-damage-taken", "Meter 1 showing damage taken", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::DamageTaken)},
        {"meter__view-damage-taken-by-spell", "Meter 1 showing damage taken by spell", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::DamageTakenByAbility)},
        {"meter__view-damage-to-a-target", "Meter 1 showing damage to a target", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::DamageTakenBy)},
        {"meter__view-friendly-fire", "Meter 1 showing friendly fire", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::FriendlyFire)},
        {"meter__view-enemy-damage", "Meter 1 showing enemy damage", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::EnemyDamage)},
        {"meter__view-healing-done", "Meter 1 showing healing done", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::HealingDone)},
        {"meter__view-overhealing", "Meter 1 showing overhealing", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Overhealing)},
        {"meter__view-healing-taken", "Meter 1 showing healing taken", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::HealingTaken)},
        {"meter__view-absorbs", "Meter 1 showing absorbs", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Absorbs)},
        {"meter__view-enemy-healing", "Meter 1 showing enemy healing", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::EnemyHealing)},
        {"meter__view-dispels", "Meter 1 showing dispels", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Dispels)},
        {"meter__view-interrupts", "Meter 1 showing interrupts", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Interrupts)},
        {"meter__view-cc-breaks", "Meter 1 showing cc breaks", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::CCBreaks)},
        {"meter__view-deaths", "Meter 1 showing deaths", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Deaths)},
        {"meter__view-avoidance", "Meter 1 showing avoidance", Stage::Replay,
         std::vector<Step>{showMeter1()} + meterView(MeterViewType::Avoidance)},
        {"meter__view-damage-to-a-target-chosen", "Meter 1, Damage to a target with the top enemy picked",
         Stage::Replay, std::vector<Step>{showMeter1()} + meterView(MeterViewType::DamageTakenBy) +
                        click("##line", "awl.meter1")},

        // The breakdown beside meter 1, opened from its top row
        {"breakdown__default", "Breakdown of the top row in meter 1, Up to now",
         Stage::Replay, topBreakdown()},
        {"breakdown__whole-pull", "Breakdown with meter 1 on the whole pull",
         Stage::Replay, topBreakdown() + onBreakdown([](UIActorBreakdownPanel&, UIMeterPanel& meter) {
                            meter.showWholePull();
                        })},
        {"breakdown__spell-selected", "Breakdown with its top spell picked: the hit table under it",
         Stage::Replay, topBreakdown() + click("##line", "awl.breakdown")},
        {"breakdown__spell-context-menu", "Right-click on a spell in the breakdown",
         Stage::Replay, topBreakdown() + rightClick("##line", "awl.breakdown")},
        {"breakdown__by-role", "Breakdown grouped by role",
         Stage::Replay, topBreakdown() + onBreakdown([](UIActorBreakdownPanel& b, UIMeterPanel&) {
                            b.showByRole(true);
                        })},
        {"breakdown__role-menu", "Breakdown by role, a spell's Role menu open",
         Stage::Replay, topBreakdown() + onBreakdown([](UIActorBreakdownPanel& b, UIMeterPanel&) {
                            b.showByRole(true);
                        }) + rightClick("##line", "awl.breakdown") + hover("Role") + waitFrames(8)},
        {"breakdown__range", "Breakdown with 0:08 to 0:22 picked on its graph",
         Stage::Replay, topBreakdown() + onBreakdown([](UIActorBreakdownPanel& b, UIMeterPanel& meter) {
                            b.pickRange(meter.pullStartMs() + 8000, meter.pullStartMs() + 22000);
                        })},
        {"breakdown__targets", "Breakdown on its Targets tab",
         Stage::Replay, topBreakdown() + onBreakdown([](UIActorBreakdownPanel& b, UIMeterPanel&) { b.showTab(1); })},
        {"breakdown__pets", "Breakdown on its Pets tab (Spells when the player has no pets)",
         Stage::Replay, topBreakdown() + onBreakdown([](UIActorBreakdownPanel& b, UIMeterPanel&) { b.showTab(2); })},
        {"breakdown__empty", "Breakdown open, then the replay back at the pull's first moment",
         Stage::Replay, topBreakdown() + replayAtStart()},
        {"breakdown__healing", "Breakdown of meter 1's top row on Healing done",
         Stage::Replay, std::vector<Step>{showMeter1(), meterView(MeterViewType::HealingDone)} +
                            click("##line", "awl.meter1")},

        {"meter__report", "Meter 1 after Copy (the top five for chat on the clipboard)",
         Stage::Replay, std::vector<Step>{showMeter1()} + click("##meter_copy", "awl.meter1")},

        // Tools and File menu windows
        {"tools__map-notes-automatic", "Map notes, Automatic: the log's suggestions, then the rules",
         Stage::Replay, toolsMenu("common.map_notes")},
        {"tools__map-notes-rules", "Map notes, Automatic: a rule made from a boss cast, read as a sentence",
         Stage::Replay, mapNotesWith({bossCastLook(map_notes::Look::Soak), onMapNotes([](MapNotesPanel& n) {
                                         n.openTab(MapNotesPanel::Tab::Automatic);
                                     })}) + waitFrames(4)},
        {"tools__map-notes-rule-open", "Map notes: the rule open, its words as controls",
         Stage::Replay, mapNotesWith({bossCastLook(map_notes::Look::Soak),
                                      onMapNotes([](MapNotesPanel& n) { n.selectFirstRuleForCapture(); })}) +
                            waitFrames(4)},
        {"tools__map-notes-rule-open-free", "Free: the open rule with every setting under its sentence",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar")} +
                            mapNotesWith({bossCastLook(map_notes::Look::Frontal),
                                          onMapNotes([](MapNotesPanel& n) { n.selectFirstRuleForCapture(); })}) +
                            waitFrames(4)},
        {"tools__map-notes-add", "Map notes: Add a rule, the ability picker open beside the window",
         Stage::Replay, mapNotesWith({onMapNotes([](MapNotesPanel& n) { n.startNewRuleForCapture(); })}) +
                            waitFrames(2) + click("Pick an ability", "awl.mapnotes") + waitFrames(4)},
        {"tools__map-notes-placed", "Map notes, Placed: a circle on the ground, open with its properties",
         Stage::Replay, std::vector<Step>{addNoteAt(emptyMapSpot, false)} + toolsMenu("common.map_notes") +
                            onMapNotes([](MapNotesPanel& n) { n.openTab(MapNotesPanel::Tab::Placed); }) +
                            waitFrames(4)},
        {"tools__map-notes-placed-empty", "Map notes, Placed with nothing placed",
         Stage::Replay, mapNotesWith({onMapNotes([](MapNotesPanel& n) { n.openTab(MapNotesPanel::Tab::Placed); })})},
        {"tools__map-notes-shipped", "A boss with shipped rules: every one listed and on",
         Stage::Replay, std::vector<Step>{call([](Driver& d) {
                            if (d.replay()) d.replay()->loadShippedRulesForCapture("Ula'tek");
                        })} + toolsMenu("common.map_notes") + waitFrames(4)},
        {"tools__map-notes-spells", "Map notes: every spell of a boss that no rule draws, from the guide and the pull",
         Stage::Replay, mapNotesWith({onMapNotes([](MapNotesPanel& n) { n.showSpellListForCapture(2112, "Zancha"); })}) +
                            waitFrames(8)},
        {"tools__map-notes-spells-ticked", "Map notes: a listed spell ticked, now a rule above the list",
         Stage::Replay, mapNotesWith({onMapNotes([](MapNotesPanel& n) { n.showSpellListForCapture(0, "Vexamus"); })}) +
                            waitFrames(4) + click("##on", "awl.mapnotes") + waitFrames(6)},
        {"tools__map-notes-menu", "Map notes' menu: what shows on the map, dismissed suggestions, clearing",
         Stage::Replay, mapNotesWith({click("##mapnotes_more_button", "awl.mapnotes")})},
        {"tools__map-notes-german", "Map notes in German: a rule open, the sentence in German word order",
         Stage::Replay, std::vector<Step>{german()} +
                            mapNotesWith({bossCastLook(map_notes::Look::Soak),
                                          onMapNotes([](MapNotesPanel& n) { n.selectFirstRuleForCapture(); })}) +
                            waitFrames(4)},
        {"replay__band-draw-menu", "A boss cast's menu, Draw on the map when cast open: the looks",
         Stage::Replay, std::vector<Step>{rightClickPoint(bossCastOnBand), hover("Draw on the map when cast")} +
                            waitFrames(10)},
        {"replay__note-added-strip", "One look picked from a boss cast's menu: the strip reads the rule back",
         Stage::Replay, {bossCastLook(map_notes::Look::Soak)}},
        {"replay__band-preview", "Map notes open on a rule: its casts ringed on the band, the others faded",
         Stage::Replay, mapNotesWith({bossCastLook(map_notes::Look::Soak),
                                      onMapNotes([](MapNotesPanel& n) { n.selectFirstRuleForCapture(); })}) +
                            waitFrames(4)},
        {"tools__export-snapshot", "Tools > Save a snapshot: the range picked on the band",
         Stage::Replay, toolsMenu("snapshot.menu")},

        // Settings: Display, Nameplates and Backup, in Beginner and in Free
        {"settings__tab-display", "Settings, Display: text size, how players show, unit size, camera",
         Stage::Replay, settingsTab("settings.tab_display")},
        {"settings__tab-display-free", "Free layout, Display scrolled to what Free adds: enemies, class colours, models",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar")} + settingsTab("settings.tab_display") +
                            scroll("", -20.0f, "awl.settings")},
        {"settings__tab-display-changed", "Display with Healers on Star: the row says Yours, hovered for its link",
         Stage::Replay, std::vector<Step>{someLookChanges(false)} + settingsTab("settings.tab_display") +
                            hoverNth("Diamond", 1) + waitFrames(4)},
        {"settings__tab-display-changes", "Free, Display at the bottom: older changes, and units changed one by one",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar"), someLookChanges(true),
                                          onWindows([](UIWindowManager& w) { w.openUnitLookForCapture(false); }),
                                          hoverNth("Star", 0), click("Star", "awl.look"), press(ImGuiKey_Escape)} +
                            waitFrames(2) + settingsTab("settings.tab_display") + scroll("", -40.0f, "awl.settings")},
        {"settings__class-colour", "Free, Display: a class colour's panel, opened above its swatch",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar")} + settingsTab("settings.tab_display") +
                            scroll("", -20.0f, "awl.settings") + click("Death Knight", "awl.settings")},
        {"settings__tab-nameplates", "Settings, Nameplates: what shows over each unit, the facing cone",
         Stage::Replay, settingsTab("common.nameplates")},
        {"settings__tab-nameplates-free", "Free layout, Nameplates: icon sizes, name sizes and the name length",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar"), onWindows([](UIWindowManager& w) {
                                              w.getNameplateSettings().showLastCast = true;
                                              w.getFacingIndicatorSettings().enabled = true;
                                          })} +
                            settingsTab("common.nameplates")},
        {"settings__reset-confirm", "Nameplates with two changes: Use the defaults asks first, Keep has the keys",
         Stage::Replay, std::vector<Step>{onWindows([](UIWindowManager& w) {
                                              w.getNameplateSettings().showHealthBars = false;
                                              w.getNameplateSettings().showLastCast = true;
                                          })} +
                            settingsTab("common.nameplates") + clickKey("common.use_the_defaults", "awl.settings")},
        {"settings__tab-backup", "Settings, Backup: every category ticked, Save to a file and Choose a file",
         Stage::Replay, settingsTab("common.backup")},
        {"settings__tab-backup-free", "Free layout, Backup: the same rows, the layout's figure says Free",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar")} + settingsTab("common.backup")},
        {"settings__tab-backup-loaded", "Backup with a file chosen: what is in it, and Load asking first",
         Stage::Replay, std::vector<Step>{someLookChanges(false), chooseBackupFile()} +
                            settingsTab("common.backup") + scroll("", -20.0f, "awl.settings") +
                            click("Load 5 settings", "awl.settings")},
        {"settings__display-150", "Display at 150% text: the shape rows wrap rather than fold",
         Stage::Replay, std::vector<Step>{call([](Driver&) { awlui::RequestUiScale(1.5f); })} + waitFrames(4) +
                            settingsTab("settings.tab_display")},
        {"settings__display-german", "Display in German: labels cut with their whole text on hover",
         Stage::Replay, std::vector<Step>{german()} + settingsTab("settings.tab_display")},

        // How one unit looks
        {"look__player", "Shape and colour for a player, beside the right column; the replay keeps going",
         Stage::Replay, {onWindows([](UIWindowManager& w) { w.openUnitLookForCapture(false); })}},
        {"look__player-changed", "Shape and colour for a player on Star: the shape row says Yours",
         Stage::Replay, std::vector<Step>{onWindows([](UIWindowManager& w) { w.openUnitLookForCapture(false); }),
                                          hoverNth("Star", 0), click("Star", "awl.look")} +
                            waitFrames(4)},
        {"look__enemy", "Shape and colour for an enemy in Beginner: every unit of its name",
         Stage::Replay, {onWindows([](UIWindowManager& w) { w.openUnitLookForCapture(true); })}},
        {"look__enemy-free", "Free: Applies to, Model, and the shape greyed while a model shows",
         Stage::Replay, {click("Free", "##SceneBar"),
                         onWindows([](UIWindowManager& w) { w.openUnitLookForCapture(true); })}},
        {"look__player-german", "Shape and colour in German",
         Stage::Replay, {german(), onWindows([](UIWindowManager& w) { w.openUnitLookForCapture(false); })}},
        {"ctx__unit-menu", "Right-click on a player: Shape and colour, the last item, hovered",
         Stage::Replay, std::vector<Step>{rightClickPoint(playerOnMap), hover("Shape and colour\xE2\x80\xA6")} +
                            waitFrames(4)},

        // These leave a panel pointed at the clicked player (spec, actor),
        // which the reset between screens does not undo, so they run last

        // Raid Frames and Deaths dragged away, then View > Reset Layout
        // confirmed: both should be back where they started. Late in the
        // table because it makes ImGui forget the windows' places.
        {"replay__reset-layout-done", "Free layout, two panels moved, then Reset layout confirmed",
         Stage::Replay, std::vector<Step>{click("Free", "##SceneBar"), call([](Driver&) {
                             ImGui::SetWindowPos("###awl.raidframes", ImVec2(700.0f, 300.0f));
                             ImGui::SetWindowPos("###awl.meter1", ImVec2(900.0f, 120.0f));
                         })} +
                        viewMenu("menu.reset_layout") +
                        clickKey("layout.reset", "##ResetLayoutQuestion")},

    };
    return table;
}

bool Driver::frame() {
    if (glfwWindowShouldClose(static_cast<GLFWwindow*>(ui_.getGlfwWindow()))) {
        return false;
    }
    glfwPollEvents();
    imgui_item_log::clear();

    switch (stage_) {
        case Stage::Landing:
            renderer_.drawFrameWithLandingPage(landing_.get());
            break;
        case Stage::Encounters:
            renderer_.drawFrameWithEncounterSelector(selector_.get());
            break;
        case Stage::Replay:
            renderer_.drawFrame();
            break;
        case Stage::Loading:
            renderer_.drawFrameWithProgress(L("common.loading"), loadingMessage_, loadingProgress_);
            break;
        case Stage::Panel:
            renderer_.drawFrameWithImGuiCallback([this]() {
                if (panel_) panel_();
            }, beforePanel_);
            break;
    }
    return true;
}

bool Driver::settle() {
    for (int i = 0; i < kSettleFrames; ++i) {
        if (!frame()) return false;
    }
    SpellIconLoader* icons = renderer_.getSpellIconLoader();
    for (int i = 0; icons && icons->hasIconsInFlight() && i < kMaxIconWaitFrames; ++i) {
        if (!frame()) return false;
    }
    // Once more, so icons uploaded on the last frame are drawn
    return frame() && frame();
}

// Move, press, release, then take the mouse away so nothing shows hovered
bool Driver::clickAt(ImVec2 at, int button) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(at.x, at.y);
    if (!frame()) return false;
    io.AddMouseButtonEvent(button, true);
    if (!frame()) return false;
    io.AddMouseButtonEvent(button, false);
    if (!frame()) return false;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    return frame();
}

const imgui_item_log::Item* Driver::findItem(const std::string& label,
                                             const std::string& window) const {
    for (const auto& item : imgui_item_log::items()) {
        if (!item.visible) continue;
        if (!window.empty() && item.window.find(window) == std::string::npos) continue;
        if (item.label == label || displayText(item.label) == label) {
            return &item;
        }
        // "Name*" matches any label starting with Name
        if (!label.empty() && label.back() == '*' &&
            item.label.starts_with(std::string_view(label).substr(0, label.size() - 1))) {
            return &item;
        }
        // Widgets that never report their label (combos, for one) still
        // have the ID it hashes to
        if (item.label.empty() && item.id == ImHashStr(label.c_str(), 0, item.idSeed)) {
            return &item;
        }
    }
    return nullptr;
}

bool Driver::runStep(const Screen& screen, const Step& step) {
    switch (step.kind) {
        case Step::Kind::Call:
            step.call(*this);
            return frame() && frame();

        case Step::Kind::Key: {
            ImGuiIO& io = ImGui::GetIO();
            io.AddKeyEvent(step.key, true);
            if (!frame()) return false;
            io.AddKeyEvent(step.key, false);
            return frame() && frame();
        }

        case Step::Kind::Click:
        case Step::Kind::RightClick:
        case Step::Kind::Hover:
        case Step::Kind::Scroll: {
            const std::string label = step.label();
            for (int i = 0; i < kMaxFindFrames; ++i) {
                if (const auto* item = findItem(label, step.window)) {
                    const ImVec2 centre((item->min.x + item->max.x) * 0.5f,
                                        (item->min.y + item->max.y) * 0.5f);
                    ImGuiIO& io = ImGui::GetIO();
                    switch (step.kind) {
                        case Step::Kind::Hover:
                            io.AddMousePosEvent(centre.x, centre.y);
                            return frame() && frame() && frame();
                        case Step::Kind::Scroll:
                            io.AddMousePosEvent(centre.x, centre.y);
                            if (!frame()) return false;
                            io.AddMouseWheelEvent(0.0f, step.wheel);
                            if (!frame()) return false;
                            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                            return frame() && frame();
                        default:
                            return clickAt(centre, step.kind == Step::Kind::Click ? 0 : 1) && frame();
                    }
                }
                if (!frame()) return false;
            }
            if (options_.dumpItems) {
                dumpItems(screen);
            }
            reportError(std::string(screen.name) + ": nothing labelled '" + label + "'" +
                        (step.window.empty() ? "" : " in a window named '" + step.window + "'"));
            return false;
        }

        case Step::Kind::ClickPoint: {
            if (!frame()) return false;
            const std::optional<ImVec2> at = step.where(*this);
            if (!at) {
                reportError(std::string(screen.name) + ": no point to click");
                return false;
            }
            return clickAt(*at, step.button) && frame();
        }
    }
    return false;
}

bool Driver::capture(const Screen& screen) {
    std::vector<uint8_t> pixels;
    uint32_t width = 0;
    uint32_t height = 0;

    for (int attempt = 0; attempt < 5 && pixels.empty(); ++attempt) {
        renderer_.captureNextFrame([&](const uint8_t* rgba, uint32_t w, uint32_t h) {
            pixels.assign(rgba, rgba + static_cast<size_t>(w) * h * 4);
            width = w;
            height = h;
        });
        if (options_.dumpItems && attempt == 0) {
            // Items of the captured frame, recorded while it is drawn
            if (!frame()) break;
            dumpItems(screen);
        } else if (!frame()) {
            break;
        }
    }
    renderer_.captureNextFrame(nullptr);

    if (pixels.empty()) {
        reportError(std::string(screen.name) + ": no frame could be read back");
        return false;
    }
    if (width != static_cast<uint32_t>(options_.width) || height != static_cast<uint32_t>(options_.height)) {
        reportError(std::string(screen.name) + ": frame is " + std::to_string(width) + "x" +
                    std::to_string(height) + ", not the requested size (is the screen smaller?)");
        return false;
    }

    // A frame of one colour means nothing was drawn. A download draws nothing.
    const uint32_t first = *reinterpret_cast<const uint32_t*>(pixels.data());
    bool uniform = true;
    for (size_t i = 4; i < pixels.size() && uniform; i += 4) {
        uniform = *reinterpret_cast<const uint32_t*>(pixels.data() + i) == first;
    }
    if (uniform && std::string_view(screen.name) != "notes__fetch") {
        reportError(std::string(screen.name) + ": frame is a single colour");
        return false;
    }

    const std::string file = std::string(screen.name) + ".png";
    if (!awow::writePng(options_.outDir / file, pixels.data(), width, height)) {
        reportError(std::string(screen.name) + ": could not write " +
                    (options_.outDir / file).string());
        return false;
    }

    index_ << screen.name << '\t' << file << '\t' << screen.description << '\n';
    index_.flush();
    reportInfo(std::string("Saved ") + file);
    return true;
}

void Driver::dumpItems(const Screen& screen) const {
    std::ofstream out(options_.outDir / (std::string(screen.name) + ".items.txt"));
    for (const auto& item : imgui_item_log::items()) {
        if (!item.visible) continue;
        out << item.window << '\t' << item.label << '\t'
            << static_cast<int>(item.min.x) << ',' << static_cast<int>(item.min.y) << ' '
            << static_cast<int>(item.max.x - item.min.x) << 'x'
            << static_cast<int>(item.max.y - item.min.y) << '\n';
    }
}

// A pull from a report this build has already fetched, "code:fight". Never
// asks WarcraftLogs for one.
bool Driver::loadReport(const std::string& pull, EncounterSegment& encounter, ExtractedData& data) {
    const size_t colon = pull.find(':');
    const std::string code = pull.substr(0, colon);
    const int32_t id = colon == std::string::npos ? 0 : std::atoi(pull.c_str() + colon + 1);
    const std::filesystem::path folder = std::filesystem::path(awow::getExecutableDirectory()) / "wcl_cache";
    warcraftlogs::WarcraftLogsSession session;
    session.setCacheEnabled(true, folder.string());
    if (!warcraftlogs::ResponseCache(folder).hasCachedReport(code) || !session.initialize(code) ||
        !session.fetchReport() || !session.isFightCached(id)) {
        reportError("AWOWLAB_CAPTURE_REPORT: this build has no cached pull " + pull);
        return false;
    }
    for (const warcraftlogs::WclFight& fight : session.getFights()) {
        if (fight.id != id) continue;
        encounter.encounterId = static_cast<uint32_t>(fight.encounterID);
        encounter.encounterName = fight.name;
        encounter.endTimestamp_ms = static_cast<int32_t>(fight.endTime - fight.startTime);
        encounter.isSuccess = fight.kill;
    }
    data = session.loadFight(id);
    return true;
}

bool Driver::loadPlan(const std::filesystem::path& file, EncounterSegment& encounter) {
    const auto plan = fight_plan::readPlanFile(file).and_then([](const std::string& text) { return fight_plan::readPlan(text); });
    if (!plan) {
        reportError("AWOWLAB_CAPTURE_REPORT: " + plan.error());
        return false;
    }
    encounter.encounterId = plan->encounter;
    encounter.encounterName = plan->encounterName;
    encounter.endTimestamp_ms = static_cast<int32_t>(plan->seconds * 1000);
    planned_ = fight_plan::playPlan(*plan);
    replayData_ = std::move(*planned_->data);
    return true;
}

bool Driver::loadReplay() {
    const size_t index = encounterIndex(log_->getEncounters().size());
    std::vector<std::vector<std::string_view>> lines;
    EncounterSegment encounter = log_->getEncounters()[index];
    const std::string report = environment("AWOWLAB_CAPTURE_REPORT");
    if (!report.empty()) {
        encounter = EncounterSegment{};
        if (report.ends_with(".awplan") ? !loadPlan(report, encounter) : !loadReport(report, encounter, replayData_)) return false;
    } else {
        lines = log_->getEncounterLines(index);
    }
    reportInfo("Replay: encounter " + std::to_string(index) + " of " + std::to_string(log_->getEncounters().size()) +
               ", " + encounter.encounterName + ", " +
               std::to_string((encounter.endTimestamp_ms - encounter.startTimestamp_ms) / 1000) + " s");

    publishEncounter(encounter);

    if (report.empty()) replayData_ = OutputWriter::extractAllEvents(lines);
    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(false);
    replayBundle_ = loader.loadFromExtractedData(replayData_);
    lines.clear();
    log_->releaseFileMapping();

    if (!replayBundle_.isValid()) {
        reportError("The test log did not load into a replay");
        return false;
    }

    loader.loadIntoUI(&ui_, replayBundle_, replayData_, encounter.encounterId);
    ui_.resetNavigationFlags();
    ui_.setWindowTitle("AwowLab - " + encounter.encounterName);

    replay_ = renderer_.getImGuiManager()->getMapVisualizer();
    stage_ = Stage::Replay;
    if (planned_ && !replay_->getAutoAnnotationTriggerManager()->loadFromJson(planned_->notes)) {
        reportError("The plan's notes did not load");
        return false;
    }

    // A few frames first: some panels build their caches on first draw
    for (int i = 0; i < kSettleFrames; ++i) {
        if (!frame()) return false;
    }

    PlaybackController* playback = replay_->getPlaybackController();
    const double span = static_cast<double>(playback->getMaxTime()) - playback->getMinTime();
    replayTime_ = playback->getMinTime() + static_cast<int32_t>(span * kReplayPosition);
    if (const auto view = captureView()) replayTime_ = playback->getMinTime() + view->ms;
    resetReplay();

    // The default panels' stacking, restored before every later screen
    for (int i = 0; i < kSettleFrames; ++i) {
        if (!frame()) return false;
    }
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        windowOrder_.push_back(window->ID);
    }
    return true;
}

const ExtractedData* Driver::panelEvents() {
    if (panelDataLoaded_) return &panelData_;
    const std::string report = environment("AWOWLAB_CAPTURE_REPORT");
    EncounterSegment encounter{};
    std::vector<std::vector<std::string_view>> lines;
    if (report.empty() || !loadReport(report, encounter, panelData_)) {
        const size_t index = encounterIndex(log_->getEncounters().size());
        encounter = log_->getEncounters()[index];
        lines = log_->getEncounterLines(index);
        panelData_ = OutputWriter::extractAllEvents(lines);
    }
    publishEncounter(encounter);
    // Publishing again cleared the loaded pull's bosses
    CurrentEncounter::instance().setBossNpcIds(panelData_.bossNpcIds);
    lines.clear();
    log_->releaseFileMapping();
    panelDataLoaded_ = true;
    return &panelData_;
}

// As the local-log reference flow builds it: one entry per player
std::vector<PlayAlong::PlayerInfo> Driver::roster() {
    std::vector<PlayAlong::PlayerInfo> players;
    const ExtractedData* data = panelEvents();
    for (const auto& info : data->combatantInfoEvents) {
        if (info.player_guid.empty()) continue;
        if (std::any_of(players.begin(), players.end(),
                        [&info](const PlayAlong::PlayerInfo& p) { return p.guid == info.player_guid; })) {
            continue;
        }
        PlayAlong::PlayerInfo player;
        player.guid = info.player_guid;
        player.specId = info.spec_id;
        if (info.spec_id != 0) player.className = parser::getClassName(info.spec_id);
        if (auto it = data->guidToNameMap.find(info.player_guid); it != data->guidToNameMap.end()) {
            player.name = it->second;
        }
        if (player.name.empty()) player.name = info.player_guid;
        players.push_back(std::move(player));
    }
    return players;
}

bool Driver::benchmark(Bench level) {
    if (bench_ >= level) return true;
    auto& session = benchmark::BenchmarkSession::instance();
    if (bench_ == Bench::None) {
        const ExtractedData* data = panelEvents();
        // The player with the most casts, so the reference has something in it
        std::unordered_map<std::string, int> casts;
        for (const auto& cast : data->spellCastEvents) ++casts[cast.actor_guid];
        int most = -1;
        // AWOWLAB_BENCH_PLAYERS is "reference|player", two of the pull's players
        // of one spec by name. Without it a player is compared with themself.
        const std::string wanted = environment("AWOWLAB_BENCH_PLAYERS");
        const std::string wantedReference = wanted.substr(0, wanted.find('|'));
        const std::string wantedPlayer = wanted.substr(wanted.find('|') + 1);
        PlayAlong::PlayerInfo reference;
        for (const auto& player : roster()) {
            if (player.specId == 0) continue;
            if (!wanted.empty()) {
                const std::string name = player.name.substr(0, player.name.find('-'));
                if (name == wantedReference) reference = player;
                if (name == wantedPlayer) benchPlayer_ = player;
            } else if (casts[player.guid] > most) {
                most = casts[player.guid];
                reference = benchPlayer_ = player;
            }
        }
        if (benchPlayer_.guid.empty() || reference.specId != benchPlayer_.specId) {
            reportError("No player with a spec to compare in the test log");
            return false;
        }
        const auto& encounter = CurrentEncounter::instance();
        session.clear();
        session.setLiveExtractedData(data);
        session.setMentor(*data, reference.guid, reference.name, reference.specId, std::string(),
                          encounter.getName(), encounter.getId(), encounter.getDifficulty());
        bench_ = Bench::Reference;
    }
    if (level == Bench::Compared) {
        benchmark::ClassificationStore::instance().confirmAllSuggested(benchPlayer_.specId);
        session.refreshMentorAfterReview(*panelEvents());
        session.compareAgainst(*panelEvents(), benchPlayer_.guid, benchPlayer_.name);
        bench_ = Bench::Compared;
    }
    return true;
}

void Driver::writePackage() {
    namespace pkg = awow::analysis;
    const ExtractedData* data = panelEvents();
    const auto& encounter = CurrentEncounter::instance();
    pkg::FightData fight;
    fight.data = data;
    fight.info = pkg::fightInfoFromSegment(log_->getEncounters()[encounterIndex(log_->getEncounters().size())], *data,
                                           benchPlayer_.guid, 1, "WoWCombatLog.txt");
    pkg::PackageRequest request;
    request.type = pkg::PackageType::ReviewEncounter;
    request.source = pkg::PackageSource::LocalLog;
    const auto result = pkg::buildPackage(options_.outDir.string(), request, {fight});
    if (!result.ok) {
        reportError("The package wasn't written: " + result.error);
        return;
    }
    reportInfo("Package of " + encounter.getName() + " for " + benchPlayer_.name + ": " +
               std::to_string(result.fileCount) + " files, " + std::to_string(result.zipBytes) + " bytes, " + result.zipPath);
}

// What ImGui remembers between frames would otherwise carry one screen's
// clicks into the next: open popups, window stacking, expanded sections,
// scroll positions
void Driver::resetImGuiState() {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (g.OpenPopupStack.Size > 0) {
        ImGui::ClosePopupToLevel(0, false);
    }

    if (!windowOrder_.empty()) {
        const auto rank = [this](const ImGuiWindow* window) {
            const auto it = std::find(windowOrder_.begin(), windowOrder_.end(), window->ID);
            return static_cast<size_t>(it - windowOrder_.begin());
        };
        std::stable_sort(g.Windows.begin(), g.Windows.end(),
                         [&rank](const ImGuiWindow* a, const ImGuiWindow* b) {
                             return rank(a) < rank(b);
                         });
    }

    // Tab bars remember the selected tab outside any window
    g.TabBars.Clear();
    for (ImGuiWindow* window : g.Windows) {
        window->StateStorage.Clear();
        window->Scroll = ImVec2(0.0f, 0.0f);
        window->ScrollTarget = ImVec2(FLT_MAX, FLT_MAX);
    }
    ImGui::FocusWindow(nullptr);
}

void Driver::resetReplay() {
    ErrorLogger::instance().clearWarnings();
    replay_->resetForCapture();
    replay_->pause();
    replay_->setCurrentTime(replayTime_);
}

bool Driver::enterStage(Stage stage) {
    // Every screen starts at 100%, with no mob weights and in the Beginner
    // layout, whatever the one before set; the frame profiler starts off
    ImGui::GetIO().FontGlobalScale = 1.0f;
    perf::setEnabled(false);
    MobWeightSettings::instance().weights.clear();
    SettingsCache::instance().get().replayLayoutFree = false;
    SettingsCache::instance().get().advancedSpellDetails = false;
    if (stage == Stage::Loading) {
        stage_ = Stage::Loading;
        setLocale(Locale::en_US);
        loadingMessage_.clear();
        loadingProgress_ = -1.0f;
        return true;
    }
    if (stage == Stage::Landing) {
        stage_ = Stage::Landing;
        setLocale(Locale::en_US);
        UILandingPage::resetSessionForCapture();
        landing_ = std::make_unique<UILandingPage>();
        landing_->setResponseCache(&reportCache_);
        landing_->setReferencesForCapture({});
        // An empty fight index, not this machine's, unless a screen gives one
        landing_->setRecentFightsForCapture({}, localMs(2026, 11, 1, 23, 30), 0);
        return true;
    }

    if (!log_) {
        log_ = std::make_unique<LogSession>();
        if (!log_->open(options_.logPath.string()) || log_->getEncounters().empty()) {
            reportError("No encounter in the test log " + options_.logPath.string());
            log_.reset();
            return false;
        }
    }

    if (stage == Stage::Panel) {
        setLocale(Locale::en_US);
        panel_ = nullptr;
        beforePanel_ = nullptr;
        stage_ = Stage::Panel;
        return true;
    }

    if (stage == Stage::Encounters) {
        setLocale(Locale::en_US);
        selector_ = std::make_unique<UIEncounterSelector>();
        selector_->setEncounters(log_->getEncounters(), options_.logPath.string());
        selector_->setFileInfo(log_->getTotalLines(), log_->getScannedBytes(), log_->getTotalBytes());
        stage_ = Stage::Encounters;
        return true;
    }

    setLocale(Locale::en_US);
    if (!replay_ && !loadReplay()) {
        return false;
    }
    // Also straight after loading, so the first replay screen starts from
    // the same point as every other
    stage_ = Stage::Replay;
    resetReplay();
    return true;
}

bool Driver::runScreen(const Screen& screen) {
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    resetImGuiState();
    if (!enterStage(screen.stage)) {
        return false;
    }

    // Anything that pulses with ImGui's clock (the selection ring, card
    // glows) lands on the same phase whether this screen runs alone or after
    // others. Set from the screen's stage and place in the table, the order
    // screens run in, so the clock still only moves forward; a screen takes
    // well under the 100 seconds each one is given.
    const auto index = static_cast<double>(&screen - screenTable().data());
    const auto stage = static_cast<double>(screen.stage);
    ImGui::GetCurrentContext()->Time = 100000.0 * stage + 100.0 * (index + 1.0);

    if (!frame() || !frame()) {
        return false;
    }
    for (const Step& step : screen.steps) {
        if (!runStep(screen, step)) {
            return false;
        }
    }
    if (const auto view = captureView(); view && replay_ && screen.stage == Stage::Replay) {
        if (view->spot) replay_->standOverForCapture(view->spot->first, view->spot->second, view->distance);
        replay_->moveCameraForCapture(view->distance, view->turn, view->tilt);
    }
    return settle() && capture(screen);
}

int Driver::run(const std::vector<const Screen*>& screens) {
    // References, spell rulings and Play Along keys go to scratch folders,
    // never the user's, whichever screen writes them first. The keys folder
    // starts empty so every run sees the same keys.
    const std::filesystem::path scratch = std::filesystem::temp_directory_path() / "awowlab-ui-capture-benchmark";
    const std::filesystem::path keys = std::filesystem::temp_directory_path() / "awowlab-ui-capture-keys";
    std::error_code error;
    std::filesystem::create_directories(scratch, error);
    std::filesystem::remove_all(keys, error);
    std::filesystem::create_directories(keys, error);
    benchmark::store::setRootDirectoryForTesting(scratch.string());
    PlayAlong::PlayAlongKeybindSettings::setDirectoryForTesting(keys.string());

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // Default window positions; the user's layout file untouched
    io.FontGlobalScale = 1.0f;
    renderer_.getImGuiManager()->useScriptedInput(
        static_cast<GLFWwindow*>(ui_.getGlfwWindow()), kSecondsPerFrame);
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    // An empty clipboard of our own: some dialogs prefill from it
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* { return ""; };
    platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char*) {};
    imgui_item_log::setRecording(true);
    awow::debugOverlaysHidden() = true;

    // The app always opens on the landing page, so it is drawn even when no
    // landing screen was asked for
    enterStage(Stage::Landing);
    for (int i = 0; i < 2; ++i) {
        frame();
    }

    if (options_.cycles > 0) {
        return runCycles();
    }

    std::filesystem::create_directories(options_.outDir, error);
    index_.open(options_.outDir / "index.txt", std::ios::trunc);
    if (!index_) {
        reportError("Cannot write to " + options_.outDir.string());
        return 1;
    }
    index_ << "# screen\tfile\tdescription\n";

    int failed = 0;
    for (const Screen* screen : screens) {
        reportInfo(std::string("Screen ") + screen->name);
        if (!runScreen(*screen)) {
            reportError(std::string("Failed: ") + screen->name);
            ++failed;
            if (glfwWindowShouldClose(static_cast<GLFWwindow*>(ui_.getGlfwWindow()))) {
                break;
            }
        }
    }

    imgui_item_log::setRecording(false);
    renderer_.waitForDeviceIdle();
    if (replay_) {
        ui_.unloadDatabases();
    }

    reportInfo(std::to_string(screens.size() - failed) + " of " +
               std::to_string(screens.size()) + " screens saved to " + options_.outDir.string());
    return failed == 0 ? 0 : 1;
}

// Like UIManager::showLandingPage: a new page and class icons every time
bool Driver::showLandingForCycle() {
    stage_ = Stage::Landing;
    landing_ = std::make_unique<UILandingPage>();
    landing_->setResponseCache(&reportCache_);

    bool ok = true;
    for (int i = 0; ok && i < kCycleLandingFrames; ++i) {
        ok = frame();
    }
    landing_.reset();
    return ok;
}

// One trip into the replay and back, built the way
// Application::runEncounterLoop builds it: everything the replay is made from
// is local here and gone once this returns
bool Driver::cycleOnce(bool firstCycle) {
    LogSession log;
    if (!log.open(options_.logPath.string()) || log.getEncounters().empty()) {
        reportError("No encounter in the test log " + options_.logPath.string());
        return false;
    }
    const size_t index = encounterIndex(log.getEncounters().size());
    const EncounterSegment& encounter = log.getEncounters()[index];
    publishEncounter(encounter);

    std::vector<std::vector<std::string_view>> lines = log.getEncounterLines(index);
    ExtractedData data = OutputWriter::extractAllEvents(lines);
    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(false);
    DatabaseBundle bundle = loader.loadFromExtractedData(data);
    lines.clear();
    log.releaseFileMapping();
    if (!bundle.isValid()) {
        reportError("The test log did not load into a replay");
        return false;
    }

    loader.loadIntoUI(&ui_, bundle, data, encounter.encounterId);
    ui_.resetNavigationFlags();
    replay_ = renderer_.getImGuiManager()->getMapVisualizer();
    stage_ = Stage::Replay;
    bool ok = true;
    if (firstCycle) {
        // Panels a user would have open, opened once like a user would, so
        // every later cycle builds their caches too
        const Screen screen{"cycles", "", Stage::Replay, {}};
        const std::vector<Step> steps = viewMenu("common.meter_1") + viewMenu("common.meter_2") +
                                        viewMenu("common.enemy_grid") + viewMenu("menu.minimap_2d") +
                                        selectPlayer();
        for (size_t i = 0; ok && i < steps.size(); ++i) {
            ok = runStep(screen, steps[i]);
        }
    }

    PlaybackController* playback = replay_->getPlaybackController();
    const double span = static_cast<double>(playback->getMaxTime()) - playback->getMinTime();
    for (int stop = 0; ok && stop <= kCycleStops; ++stop) {
        replay_->setCurrentTime(playback->getMinTime() +
                                static_cast<int32_t>(span * stop / kCycleStops));
        ok = frame() && frame();
    }
    replay_->setCurrentTime(playback->getMinTime());
    replay_->play();
    for (int i = 0; ok && i < kCyclePlayFrames; ++i) {
        ok = frame();
    }

    // Back home, as the app does when the replay's render loop ends
    renderer_.waitForDeviceIdle();
    ui_.unloadDatabases();
    replay_ = nullptr;
    return ok;
}

int Driver::runCycles() {
    std::ofstream table;
    if (!options_.outDir.empty()) {
        std::error_code error;
        std::filesystem::create_directories(options_.outDir, error);
        table.open(options_.outDir / "cycles.tsv", std::ios::trunc);
        table << "cycle\tworking_set_mb\tprivate_mb\theap_kb\n";
    }

    const auto record = [&](int cycle) {
        const MemoryUse use = memoryUse();
        reportInfo("after " + std::to_string(cycle) + " cycles: working set " +
                   megabytes(use.workingSet) + " MB, private " + megabytes(use.privateBytes) +
                   " MB, heap " + std::to_string(use.heap / 1024) + " KB");
        if (table) {
            table << cycle << '\t' << megabytes(use.workingSet) << '\t'
                  << megabytes(use.privateBytes) << '\t' << use.heap / 1024 << '\n';
            table.flush();
        }
    };

    if (!showLandingForCycle()) return 1;
    record(0);
    for (int cycle = 1; cycle <= options_.cycles; ++cycle) {
        if (!cycleOnce(cycle == 1) || !showLandingForCycle()) {
            reportError("Cycle " + std::to_string(cycle) + " did not finish");
            return 1;
        }
        record(cycle);
    }
    return 0;
}

// tests/fixtures/combat/vexamus.txt, looked for above the executable
std::filesystem::path findTestLog() {
    std::filesystem::path dir = awow::getExecutableDirectoryPath();
    for (int depth = 0; depth < 8 && !dir.empty(); ++depth) {
        std::filesystem::path candidate = dir / "tests" / "fixtures" / "combat" / "vexamus.txt";
        if (std::filesystem::exists(candidate)) {
            return candidate;
        }
        if (dir == dir.parent_path()) break;
        dir = dir.parent_path();
    }
    return {};
}

bool parseSize(std::string_view text, int& width, int& height) {
    const size_t x = text.find('x');
    if (x == std::string_view::npos) return false;
    auto first = std::from_chars(text.data(), text.data() + x, width);
    auto second = std::from_chars(text.data() + x + 1, text.data() + text.size(), height);
    return first.ec == std::errc{} && second.ec == std::errc{} &&
           first.ptr == text.data() + x && second.ptr == text.data() + text.size() &&
           width >= 320 && height >= 240 && width <= 7680 && height <= 4320;
}

std::vector<std::string> splitList(std::string_view text) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(',', start);
        if (comma == std::string_view::npos) comma = text.size();
        if (comma > start) parts.emplace_back(text.substr(start, comma - start));
        start = comma + 1;
    }
    return parts;
}

}  // namespace

Request parseArguments(int argc, char* argv[]) {
    Request request;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--ui-capture" || arg == "--ui-capture-cycles") {
            request.present = true;
        }
    }
    if (!request.present) {
        return request;
    }

    const char* usage =
        "usage: AwowLab --ui-capture <screens|all> --out <folder> [--size 1600x900] "
        "[--log <combat log>] [--encounter <n>] [--dump-items]\n"
        "       AwowLab --ui-capture --list\n"
        "       AwowLab --ui-capture-cycles <count> [--out <folder>] [--log <combat log>]\n";

    Options& options = request.options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc && std::string_view(argv[i + 1]).substr(0, 2) != "--";
        if (arg == "--ui-capture") {
            if (hasValue) {
                const std::string_view value = argv[++i];
                if (value != "all") options.screens = splitList(value);
            }
        } else if (arg == "--ui-capture-cycles" && hasValue) {
            const std::string_view value = argv[++i];
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), options.cycles);
            if (parsed.ec != std::errc{} || options.cycles < 1) {
                std::cerr << "UI capture: --ui-capture-cycles wants a count of 1 or more\n";
                return request;
            }
        } else if (arg == "--out" && hasValue) {
            options.outDir = std::filesystem::absolute(argv[++i]);
        } else if (arg == "--log" && hasValue) {
            options.logPath = std::filesystem::absolute(argv[++i]);
        } else if (arg == "--encounter" && hasValue) {
            const std::string_view value = argv[++i];
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), options.encounter);
            if (parsed.ec != std::errc{} || options.encounter < 0) {
                std::cerr << "UI capture: --encounter wants an encounter number, 0 for the first\n";
                return request;
            }
        } else if (arg == "--size" && hasValue) {
            if (!parseSize(argv[++i], options.width, options.height)) {
                std::cerr << "UI capture: --size wants WIDTHxHEIGHT, e.g. 1600x900\n";
                return request;
            }
        } else if (arg == "--list") {
            options.listOnly = true;
        } else if (arg == "--dump-items") {
            options.dumpItems = true;
        } else {
            std::cerr << "UI capture: unexpected argument '" << arg << "'\n" << usage;
            return request;
        }
    }

    if (options.listOnly) {
        request.valid = true;
        return request;
    }
    if (options.outDir.empty() && options.cycles == 0) {
        std::cerr << "UI capture: --out is required\n" << usage;
        return request;
    }

    for (const std::string& wanted : options.screens) {
        const auto& table = screenTable();
        const bool known = std::any_of(table.begin(), table.end(), [&](const Screen& screen) {
            return wanted == screen.name || wanted == areaOf(screen.name);
        });
        if (!known) {
            std::cerr << "UI capture: no screen or area called '" << wanted
                      << "' (--ui-capture --list shows them)\n";
            return request;
        }
    }

    if (options.logPath.empty()) {
        options.logPath = findTestLog();
    }
    request.valid = true;
    return request;
}

void useDefaultSettings() {
    SettingsCache::instance().initializeWithoutFile();
}

void listScreens() {
    for (const Screen& screen : screenTable()) {
        std::cout << screen.name << "\t" << screen.description << "\n";
    }
}

int run(UIManager& ui, const Options& options) {
    if (options.cycles > 0) {
        if (options.logPath.empty()) {
            reportError("No combat log to cycle: pass --log, or run from a build inside the source tree");
            return 1;
        }
        Driver driver(ui, options);
        return driver.run({});
    }

    std::vector<const Screen*> screens;
    for (const Screen& screen : screenTable()) {
        const bool wanted = options.screens.empty() ||
            std::any_of(options.screens.begin(), options.screens.end(), [&](const std::string& name) {
                return name == screen.name || name == areaOf(screen.name);
            });
        if (wanted) screens.push_back(&screen);
    }

    // Landing first, then the selector, then everything inside the replay,
    // so the log is opened and parsed once
    std::stable_sort(screens.begin(), screens.end(), [](const Screen* a, const Screen* b) {
        return static_cast<int>(a->stage) < static_cast<int>(b->stage);
    });

    const bool needsLog = std::any_of(screens.begin(), screens.end(), [](const Screen* screen) {
        return screen->stage != Stage::Landing;
    });
    if (needsLog && options.logPath.empty()) {
        reportError("No combat log for the replay screens: pass --log, or run from a "
                    "build inside the source tree so tests/fixtures/combat/vexamus.txt is found");
        return 1;
    }

    Driver driver(ui, options);
    return driver.run(screens);
}

}  // namespace ui_capture

int Application::runUiCapture(const ui_capture::Options& options) {
    // The saved window size was never read; this is the size asked for
    width_ = options.width;
    height_ = options.height;

    uiManager_ = std::make_unique<UIManager>(width_, height_, title_);
    if (!uiManager_->initialize()) {
        ui_capture::reportError("Failed to initialize the UI");
        return 1;
    }
    return ui_capture::run(*uiManager_, options);
}

#endif

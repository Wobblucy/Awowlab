#if AWOWLAB_UI_CAPTURE

#include "Core/SessionFilm.h"
#include "Core/ErrorLogger.h"
#include "Core/UnifiedSettings.h"
#include "UIManager/include/Camera/Camera3D.h"
#include "UIManager/include/Core/ImGuiItemLog.h"
#include "UIManager/include/Core/ImGuiManager.h"
#include "UIManager/include/Core/MapVisualizer.h"
#include "UIManager/include/Core/UIManager.h"
#include "UIManager/include/Playback/PlaybackController.h"
#include "UIManager/include/Vulkan/Rendering/VulkanRenderer.h"
#include "UIManager/include/UI/SpellIconLoader.h"
#include "Core/DebugConfig.h"
#include "AwlUI/Layout.h"
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace session_film {

namespace {

constexpr double kFrame = 1.0 / 60.0;
constexpr float kCursorScale = 1.75f;

struct Asked {
    std::string script, video, logs;
    int width = 0, height = 0;
};

Asked asked() {
    Asked a;
    const char* text = std::getenv("AWOWLAB_SESSION");
    std::istringstream in(text ? text : "");
    std::string size;
    std::getline(in, a.script, '|');
    std::getline(in, a.video, '|');
    std::getline(in, size, '|');
    std::getline(in, a.logs, '|');
    (void)sscanf_s(size.c_str(), "%dx%d", &a.width, &a.height);
    return a;
}

std::string shown(const std::string& label) { return label.substr(0, label.find("##")); }

struct Command {
    std::string name;
    std::vector<std::string> words;
    int line = 0;
    double number(size_t i, double otherwise) const {
        return i < words.size() ? std::atof(words[i].c_str()) : otherwise;
    }
    // "key=value" words, anywhere in the line
    std::string option(const std::string& key, const std::string& otherwise = "") const {
        for (const std::string& w : words) {
            if (w.starts_with(key + "=")) return w.substr(key.size() + 1);
        }
        return otherwise;
    }
    double optionNumber(const std::string& key, double otherwise) const {
        const std::string v = option(key);
        return v.empty() ? otherwise : std::atof(v.c_str());
    }
};

const std::map<std::string, ImGuiKey>& namedKeys() {
    static const std::map<std::string, ImGuiKey> keys = {
        {"Escape", ImGuiKey_Escape}, {"Enter", ImGuiKey_Enter}, {"Space", ImGuiKey_Space},
        {"RightShift", ImGuiKey_RightShift}, {"Tab", ImGuiKey_Tab}, {"Backspace", ImGuiKey_Backspace},
        {"Left", ImGuiKey_LeftArrow}, {"Right", ImGuiKey_RightArrow}, {"Up", ImGuiKey_UpArrow},
        {"Down", ImGuiKey_DownArrow}, {"Ctrl", ImGuiMod_Ctrl}, {"Shift", ImGuiMod_Shift}, {"Alt", ImGuiMod_Alt}};
    return keys;
}

std::optional<ImGuiKey> keyNamed(const std::string& name) {
    if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') return static_cast<ImGuiKey>(ImGuiKey_A + (name[0] - 'A'));
    if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') return static_cast<ImGuiKey>(ImGuiKey_0 + (name[0] - '0'));
    const auto it = namedKeys().find(name);
    return it == namedKeys().end() ? std::nullopt : std::optional(it->second);
}

// What the session copies and pastes
std::string& ownClipboard() {
    static std::string text;
    return text;
}

}  // namespace

namespace {
std::pair<double, double> floorMiddle;
}

void setFloor(double middleX, double middleY) { floorMiddle = {middleX, middleY}; }

bool wanted() { return !asked().script.empty(); }

void size(int& width, int& height) {
    const Asked a = asked();
    if (a.width > 0 && a.height > 0) {
        width = a.width;
        height = a.height;
    }
}

class Session {
public:
    Session(UIManager& ui, Asked a) : ui_(ui), renderer_(*ui.getRendererForCapture()), asked_(std::move(a)) {}
    ~Session() { finish(); }

    bool read() {
        std::ifstream file(asked_.script);
        int number = 0;
        for (std::string line; std::getline(file, line);) {
            ++number;
            Command c;
            c.line = number;
            std::istringstream in(line);
            if (!(in >> c.name) || c.name[0] == '#') continue;
            // Words are split at spaces, a quoted one keeps its own
            while (in >> std::ws && in.peek() != EOF) {
                std::string word;
                if (in.peek() == '"') {
                    in.get();
                    std::getline(in, word, '"');
                } else {
                    in >> word;
                    if (const size_t quote = word.find("=\""); quote != std::string::npos) {
                        std::string rest;
                        if (word.back() != '"' || word.size() == quote + 2) std::getline(in, rest, '"');
                        word.erase(quote + 1, 1);
                        word += rest;
                        if (!word.empty() && word.back() == '"') word.pop_back();
                    }
                }
                c.words.push_back(word);
            }
            commands_.push_back(std::move(c));
        }
        if (commands_.empty()) {
            say("nothing to do in " + asked_.script);
            return false;
        }
        marks_.open(asked_.video + ".marks.txt", std::ios::trunc);
        presses_.open(asked_.video + ".presses.txt", std::ios::trunc);
        const std::string call = "ffmpeg -v error -y -f rawvideo -pix_fmt rgba -s " + std::to_string(asked_.width) + "x" +
                                 std::to_string(asked_.height) + " -r 60 -i - -an -c:v h264_nvenc -preset p4 -rc constqp -qp 14 "
                                 "-pix_fmt yuv420p \"" + asked_.video + "\"";
        pipe_ = _popen(call.c_str(), "wb");
        if (!pipe_) say("ffmpeg did not start");
        return pipe_ != nullptr;
    }

    // Before each frame is built: the script goes on by one frame
    void input() {
        if (done_) return;
        ++frame_;
        advance();
        ImGui::GetIO().AddMousePosEvent(mouse_.x, mouse_.y);
        imgui_item_log::clear();
        if (done_) {
            glfwSetWindowShouldClose(static_cast<GLFWwindow*>(ui_.getGlfwWindow()), GLFW_TRUE);
            return;
        }
        if (!recording_) return;
        renderer_.captureNextFrame([this](const uint8_t* rgba, uint32_t w, uint32_t h) {
            if (!pipe_) return;
            if (static_cast<int>(w) != asked_.width || static_cast<int>(h) != asked_.height) {
                if (!std::exchange(sizeSaid_, true)) say("a frame is " + std::to_string(w) + "x" + std::to_string(h));
                return;
            }
            fwrite(rgba, 4, static_cast<size_t>(w) * h, pipe_);
            ++saved_;
        });
    }

    // After everything is drawn: the mouse pointer on top
    void overlay() const {
        if (!cursorShown_) return;
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        const float s = kCursorScale * (ImGui::GetIO().DisplaySize.y / 1440.0f) * (down_ ? 0.92f : 1.0f);
        const auto at = [&](float x, float y, ImVec2 off = {}) { return ImVec2(mouse_.x + x * s + off.x, mouse_.y + y * s + off.y); };
        const ImU32 white = IM_COL32(255, 255, 255, 255), black = IM_COL32(0, 0, 0, 255);
        if (ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput) {
            draw->AddLine(at(0, -9), at(0, 9), black, 3.6f * s);
            draw->AddLine(at(0, -8.4f), at(0, 8.4f), white, 1.6f * s);
            return;
        }
        // The plain Windows arrow, clockwise as ImGui fills it
        const ImVec2 shape[] = {{0, 0}, {12, 12.3f}, {6.5f, 12.3f}, {9.1f, 18.3f}, {6.5f, 19.4f}, {3.9f, 13.3f}, {0, 17}};
        ImVec2 points[7], shade[7];
        for (int i = 0; i < 7; ++i) {
            points[i] = at(shape[i].x, shape[i].y);
            shade[i] = at(shape[i].x, shape[i].y, ImVec2(1.6f * s, 2.0f * s));
        }
        draw->AddConcavePolyFilled(shade, 7, IM_COL32(0, 0, 0, 90));
        draw->AddConcavePolyFilled(points, 7, white);
        draw->AddPolyline(points, 7, black, ImDrawFlags_Closed, 1.3f * s);
    }

    void finish() {
        if (!pipe_) return;
        const int code = _pclose(pipe_);
        pipe_ = nullptr;
        say("saved " + std::to_string(saved_) + " frames, ffmpeg " + std::to_string(code));
    }

private:
    void say(const std::string& text) const {
        AWOW_LOG_INFO("FILM", text);
        std::ofstream(asked_.video + ".log", std::ios::app) << text << '\n';
    }

    double seconds() const { return saved_ * kFrame; }

    void mark(const std::string& name) {
        MapVisualizer* replay = renderer_.getMapVisualizer();
        const int32_t pull = replay && replay->getPlaybackController()
                                 ? replay->getPlaybackController()->getCurrentTime() - replay->getPlaybackController()->getMinTime()
                                 : 0;
        char text[200];
        const auto real = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
        std::snprintf(text, sizeof(text), "%.2f\t%s\tpull %d\tfilmed in %.0f s", seconds(), name.c_str(), pull, real);
        marks_ << text << std::endl;
        say(text);
    }

    double chance(double from, double to) { return std::uniform_real_distribution<double>(from, to)(random_); }

    // The nth thing with this label that can be seen
    // The nth from 0; from -2 on they are counted from the last one
    const imgui_item_log::Item* find(const std::string& label, const std::string& window, int nth) const {
        if (nth < 0) {
            int count = 0;
            while (find(label, window, count)) ++count;
            return count + nth + 1 < 0 ? nullptr : find(label, window, count + nth + 1);
        }
        for (const auto& item : imgui_item_log::items()) {
            if (!item.visible || (!window.empty() && item.window.find(window) == std::string::npos)) continue;
            const bool prefix = !label.empty() && label.back() == '*' &&
                                item.label.starts_with(std::string_view(label).substr(0, label.size() - 1));
            if (item.label != label && shown(item.label) != label && !prefix) continue;
            if (nth-- == 0) return &item;
        }
        return nullptr;
    }

    void advance() {
        play();
        followPath();
        // Several commands that take no time can go in one frame
        for (int guard = 0; guard < 50; ++guard) {
            if (at_ >= commands_.size()) {
                done_ = true;
                return;
            }
            if (first_) began_ = std::chrono::steady_clock::now();
            const bool through = step(commands_[at_]);
            if (done_) return;
            if (!through) {
                first_ = false;
                time_ += kFrame;
                return;
            }
            ++at_;
            time_ = 0.0;
            first_ = true;
            stage_ = 0;
            // A press and its release, or two clicks, need a frame each
            if (std::exchange(tookFrame_, false)) return;
        }
    }

    bool waited(double ms) const { return time_ * 1000.0 >= ms; }

    bool stop(const Command& c, const std::string& why) {
        say("line " + std::to_string(c.line) + " (" + c.name + "): " + why);
        dump("stopped");
        done_ = true;
        return false;
    }

    void dump(const std::string& name) {
        std::ofstream out(asked_.video + "." + name + ".items.txt");
        // Two with one ID answer to the same click
        std::map<std::pair<std::string, ImGuiID>, int> times;
        for (const auto& item : imgui_item_log::items()) {
            if (item.id != 0 && item.visible && ++times[{item.window, item.id}] == 2) say("same ID twice in " + name + ": " + item.window + " " + item.label);
        }
        for (const auto& item : imgui_item_log::items()) {
            if (item.visible) out << item.window << '\t' << item.label << '\t' << static_cast<int>(item.min.x) << ','
                << static_cast<int>(item.min.y) << ' ' << static_cast<int>(item.max.x - item.min.x) << 'x'
                << static_cast<int>(item.max.y - item.min.y) << '\n';
        }
    }

    // How a hand gets there: quick in the middle, a slight bow, sometimes a
    // little too span and back
    void aim(ImVec2 to, double ms) {
        from_ = mouse_;
        to_ = to;
        const double span = std::hypot(to.x - from_.x, to.y - from_.y);
        moveMs_ = ms > 0 ? ms : (std::clamp)(230.0 + 118.0 * std::log2(span / 40.0 + 1.0), 240.0, 1050.0) * chance(0.92, 1.1);
        bow_ = span * chance(0.02, 0.07) * (chance(0, 1) < 0.5 ? -1 : 1);
        past_ = span > 350 && chance(0, 1) < 0.45 ? chance(0.012, 0.025) : 0.0;
    }

    bool glide() {
        const double t = (std::clamp)(time_ * 1000.0 / moveMs_, 0.0, 1.0);
        const auto ease = [](double x) { return x * x * x * (10 - 15 * x + 6 * x * x); };
        // The last fifth brings an overshoot back
        const double reach = past_ > 0 ? (t < 0.8 ? ease(t / 0.8) * (1 + past_) : 1 + past_ * (1 - ease((t - 0.8) / 0.2))) : ease(t);
        const double dx = to_.x - from_.x, dy = to_.y - from_.y, span = (std::max)(std::hypot(dx, dy), 1.0);
        const double side = std::sin((std::min)(reach, 1.0) * 3.14159265) * bow_;
        mouse_ = ImVec2(static_cast<float>(from_.x + dx * reach - dy / span * side),
                        static_cast<float>(from_.y + dy * reach + dx / span * side));
        return t >= 1.0;
    }

    void button(int which, bool pressed) {
        ImGui::GetIO().AddMousePosEvent(mouse_.x, mouse_.y);
        ImGui::GetIO().AddMouseButtonEvent(which, pressed);
        heard(pressed ? "mouse down" : "mouse up");
        down_ = pressed;
    }

    void press(ImGuiKey key, bool pressed) {
        ImGui::GetIO().AddKeyEvent(key, pressed);
        heard(std::string(ImGui::GetKeyName(key)) + (pressed ? " down" : " up"));
    }

    // When each click and key press was, to put their sound under the film
    void heard(const std::string& what) {
        if (recording_) presses_ << std::format("{:.3f}\t{}\n", seconds(), what);
    }

    // True once the command is through
    bool step(const Command& c) {
        ImGuiIO& io = ImGui::GetIO();
        if (c.name == "wait") return waited(c.number(0, 500));
        if (c.name == "mark") return mark(c.words.empty() ? "" : c.words[0]), true;
        if (c.name == "dump") return dump(c.words.empty() ? "items" : c.words[0]), true;
        if (c.name == "scale") return awlui::RequestUiScale(static_cast<float>(c.number(0, 1.0))), true;
        if (c.name == "record") return recording_ = c.words.empty() || c.words[0] != "off", true;
        if (c.name == "pointer") return cursorShown_ = c.words.empty() || c.words[0] != "off", true;
        // clipboard FILE : what is there to paste. copied FILE : writes down what was copied.
        if (c.name == "clipboard" && !c.words.empty()) {
            std::ifstream file(c.words[0], std::ios::binary);
            ownClipboard().assign(std::istreambuf_iterator<char>(file), {});
            return true;
        }
        if (c.name == "copied" && !c.words.empty()) {
            std::ofstream(c.words[0], std::ios::binary) << ownClipboard();
            return true;
        }
        // drop FILE : on the window, as from a folder
        if (c.name == "drop") {
            auto* window = static_cast<GLFWwindow*>(ui_.getGlfwWindow());
            const GLFWdropfun take = glfwSetDropCallback(window, nullptr);
            glfwSetDropCallback(window, take);
            const char* path = c.words.empty() ? "" : c.words[0].c_str();
            if (take) take(window, 1, &path);
            return true;
        }
        // move "Label" [in=window] [n=1] [x=0.5] [y=0.5] [ms=] : to a spot of something on screen
        // to X Y [ms=] : to a spot of the window, 0 to 1
        // floor EAST NORTH [ms=] : to a spot of an open plan's floor, in yards
        if (c.name == "move" || c.name == "to" || c.name == "floor") {
            if (first_) {
                ImVec2 spot;
                if (c.name == "to") {
                    spot = ImVec2(static_cast<float>(c.number(0, 0.5)) * io.DisplaySize.x, static_cast<float>(c.number(1, 0.5)) * io.DisplaySize.y);
                } else if (c.name == "floor") {
                    MapVisualizer* map = renderer_.getMapVisualizer();
                    Camera3D* camera = map ? map->cameraForCapture() : nullptr;
                    if (!camera) return stop(c, "there is no floor");
                    const auto at = camera->worldToScreen(static_cast<float>(floorMiddle.first + c.number(1, 0)), static_cast<float>(floorMiddle.second - c.number(0, 0)), 0.0f,
                                                          io.DisplaySize.x, io.DisplaySize.y);
                    if (!at.visible) return stop(c, "that isn't in the picture");
                    spot = ImVec2(at.x, at.y);
                } else {
                    const auto* item = find(c.words[0], c.option("in"), static_cast<int>(c.optionNumber("n", 1)) - 1);
                    if (!item) return stop(c, "nothing labelled '" + c.words[0] + "'");
                    const float w = item->max.x - item->min.x, h = item->max.y - item->min.y;
                    // Never dead centre, and never at the far end of a wide row
                    const double x = c.optionNumber("x", 0.5), y = c.optionNumber("y", 0.5);
                    spot = ImVec2(item->min.x + w * static_cast<float>(x) + (std::min)(w * 0.12f, 14.0f) * static_cast<float>(chance(-1, 1)),
                                  item->min.y + h * static_cast<float>(y) + (std::min)(h * 0.12f, 6.0f) * static_cast<float>(chance(-1, 1)));
                }
                aim(spot, c.optionNumber("ms", 0));
            }
            return glide();
        }
        // if "Label" [in=] ... fi : what is between them only when that is on screen
        if (c.name == "fi") return true;
        if (c.name == "if") {
            if (!find(c.words[0], c.option("in"), 0)) {
                while (at_ + 1 < commands_.size() && commands_[at_].name != "fi") ++at_;
            }
            return true;
        }
        // show "Label" [in=] [n=1] : scrolls the list the mouse is over until it can be seen
        if (c.name == "show") {
            const auto wanted = [&](const imgui_item_log::Item& item) {
                const std::string in = c.option("in");
                return (in.empty() || item.window.find(in) != std::string::npos) && (item.label == c.words[0] || shown(item.label) == c.words[0]);
            };
            std::vector<const imgui_item_log::Item*> all;
            for (const auto& item : imgui_item_log::items()) {
                if (wanted(item)) all.push_back(&item);
            }
            const auto nth = static_cast<size_t>(c.optionNumber("n", 1)) - 1;
            if (nth >= all.size()) return waited(2000) && stop(c, "nothing labelled '" + c.words[0] + "'");
            if (all[nth]->visible) return waited(60);
            if (waited(20000)) return stop(c, "it can't be scrolled to");
            const float middle = (all[nth]->min.y + all[nth]->max.y) * 0.5f;
            if (++stage_ % 4 == 1) io.AddMouseWheelEvent(0.0f, middle > mouse_.y ? -1.0f : 1.0f);
            return false;
        }
        // click [right] [n=2 for a double click]
        if (c.name == "click") {
            const int which = !c.words.empty() && c.words[0] == "right" ? 1 : 0;
            if (first_) {
                button(which, true);
                holdMs_ = chance(65, 105);
                return false;
            }
            if (!waited(holdMs_)) return false;
            button(which, false);
            return tookFrame_ = true;
        }
        // drag DX DY MS [left] : with the right button, in parts of the window's height
        if (c.name == "drag") {
            const int which = c.words.size() > 3 && c.words[3] == "left" ? 0 : 1;
            if (first_) {
                button(which, true);
                aim(ImVec2(mouse_.x + static_cast<float>(c.number(0, 0)) * io.DisplaySize.y,
                           mouse_.y + static_cast<float>(c.number(1, 0)) * io.DisplaySize.y), c.number(2, 800));
                bow_ *= 0.3;
                past_ = 0;
                return false;
            }
            if (!glide()) return false;
            button(which, false);
            return tookFrame_ = true;
        }
        // grab, put : the left button goes down, and up again, with moves between them
        if (c.name == "grab" || c.name == "put") {
            button(0, c.name == "grab");
            return tookFrame_ = true;
        }
        // wheel STEPS MS
        if (c.name == "wheel") {
            const double steps = c.number(0, -1), ms = c.number(1, 500);
            const int count = (std::max)(1, static_cast<int>(std::ceil(std::abs(steps))));
            const int due = (std::min)(count, static_cast<int>(time_ * 1000.0 / (ms / count)) + 1);
            if (stage_ < due) {
                io.AddMouseWheelEvent(0.0f, static_cast<float>(steps / count));
                ++stage_;
            }
            return stage_ >= count && waited(ms);
        }
        // key NAME [ms=] : down and up; hold NAME / release NAME
        if (c.name == "key" || c.name == "hold" || c.name == "release") {
            const auto key = keyNamed(c.words.empty() ? "" : c.words[0]);
            if (!key) return stop(c, "no such key");
            if (c.name != "key") {
                press(*key, c.name == "hold");
                return tookFrame_ = true;
            }
            if (first_) {
                press(*key, true);
                holdMs_ = c.optionNumber("ms", chance(60, 95));
                return false;
            }
            if (!waited(holdMs_)) return false;
            press(*key, false);
            return tookFrame_ = true;
        }
        // type "text" [ms=] : a letter at a time, not at an even pace
        if (c.name == "type") {
            const std::string text = c.words.empty() ? "" : c.words[0];
            if (first_) nextLetter_ = 0;
            while (stage_ < static_cast<int>(text.size()) && time_ * 1000.0 >= nextLetter_) {
                io.AddInputCharacter(static_cast<unsigned char>(text[static_cast<size_t>(stage_)]));
                ++stage_;
                nextLetter_ += c.optionNumber("ms", 95) * chance(0.55, 1.6) + (text[static_cast<size_t>(stage_) - 1] == ' ' ? 40 : 0);
            }
            return stage_ >= static_cast<int>(text.size());
        }
        // until "Label" [in=] / gone "Label" : loading takes as long as it takes
        if (c.name == "until" || c.name == "gone") {
            if ((find(c.words[0], c.option("in"), 0) != nullptr) == (c.name == "until")) return true;
            if (std::chrono::steady_clock::now() - began_ > std::chrono::seconds(25)) return stop(c, "waited 25 seconds for '" + c.words[0] + "'");
            return false;
        }
        // icons : until everything on screen has its icon
        if (c.name == "icons") return waited(200) && !(renderer_.getSpellIconLoader() && renderer_.getSpellIconLoader()->hasIconsInFlight());
        // pull MS : until the replay is this span into the pull
        if (c.name == "pull") {
            MapVisualizer* replay = renderer_.getMapVisualizer();
            if (!replay || !replay->getPlaybackController()) return stop(c, "no replay");
            return replay->getPlaybackController()->getCurrentTime() - replay->getPlaybackController()->getMinTime() >= c.number(0, 0);
        }
        // camera FILE / camera off : moves the camera along a path instead of by hand. A row is
        // "pullMs targetX targetY yaw pitch distance"; turn Follow off first
        if (c.name == "camera") {
            path_.clear();
            if (c.words.empty() || c.words[0] == "off") return true;
            std::ifstream file(c.words[0]);
            for (std::array<double, 6> row; file >> row[0] >> row[1] >> row[2] >> row[3] >> row[4] >> row[5];) path_.push_back(row);
            return path_.empty() ? stop(c, "no camera path in it") : true;
        }
        // walk on/off, press on/off : Play Along played by hand
        if (c.name == "walk") {
            walking_ = c.words.empty() || c.words[0] != "off";
            if (!walking_) letGo();
            return true;
        }
        if (c.name == "press") return pressing_ = c.words.empty() || c.words[0] != "off", true;
        // late MS : the next cast is pressed this late; skip : it isn't pressed at all
        if (c.name == "late") return lateBy_ = c.number(0, 400), true;
        if (c.name == "skip") return skipNext_ = true, true;
        return stop(c, "not a command");
    }

    void letGo() {
        for (const ImGuiKey key : {ImGuiKey_W, ImGuiKey_A, ImGuiKey_S, ImGuiKey_D}) {
            if (std::exchange(held_[key], false)) press(key, false);
        }
    }

    void followPath() {
        MapVisualizer* replay = path_.empty() ? nullptr : renderer_.getMapVisualizer();
        Camera3D* camera = replay ? replay->cameraForCapture() : nullptr;
        if (!camera || !replay->getPlaybackController()) return;
        const double at = replay->getPlaybackController()->getCurrentTime() - replay->getPlaybackController()->getMinTime();
        const auto next = std::ranges::find_if(path_, [&](const auto& row) { return row[0] > at; });
        std::array<double, 6> row = next == path_.end() ? path_.back() : *next;
        if (next != path_.begin() && next != path_.end()) {
            const auto& before = *std::prev(next);
            const double part = (at - before[0]) / (row[0] - before[0]);
            for (size_t i = 0; i < row.size(); ++i) row[i] = before[i] + (row[i] - before[i]) * part;
        }
        camera->setTarget(static_cast<float>(row[1]), static_cast<float>(row[2]), 0.0f);
        camera->orbit(static_cast<float>(row[3]) - camera->getYaw(), static_cast<float>(row[4]) - camera->getPitch());
        camera->zoom(static_cast<float>(row[5]) - camera->getDistance());
    }

    // Play Along: walks after the player with W, A, S and D, a moment behind them,
    // and presses the keys near the casts
    void play() {
        MapVisualizer* replay = renderer_.getMapVisualizer();
        if (!replay || (!walking_ && !pressing_)) return;
        const auto spot = replay->playAlongSpotForCapture();
        const int32_t now = replay->getPlaybackController()->getCurrentTime();
        const bool running = replay->isPlaybackActive();
        if (walking_ && spot) {
            const auto [cloneX, cloneY, facing, ghostX, ghostY] = *spot;
            seen_.push_back({ghostX, ghostY});
            if (seen_.size() > 14) seen_.pop_front();
            const double x = seen_.front().first - cloneX, y = seen_.front().second - cloneY;
            const double ahead = x * std::cos(facing) + y * std::sin(facing);
            const double right = x * std::sin(facing) - y * std::cos(facing);
            const auto lean = [&](ImGuiKey key, double by) {
                const bool want = running && by > (held_[key] ? 0.25 : 1.1);
                if (want != held_[key]) press(key, held_[key] = want);
            };
            lean(ImGuiKey_W, ahead);
            lean(ImGuiKey_S, -ahead);
            lean(ImGuiKey_D, right);
            lean(ImGuiKey_A, -right);
        }
        for (auto it = keysDown_.begin(); it != keysDown_.end();) {
            if ((it->second -= kFrame * 1000.0) > 0) { ++it; continue; }
            press(it->first, false);
            it = keysDown_.erase(it);
        }
        if (!pressing_ || !running) { lastPull_ = now; return; }
        const auto casts = replay->playAlongCastsForCapture();
        // A cast is planned a second ahead, once
        for (const auto& [when, key] : casts) {
            if (when < planned_ || when > now + 1000 || when < now) continue;
            // A potion and a trinket can go off together: both keys, one cast each
            if (when > planned_) plannedKeys_.clear();
            planned_ = when;
            if (!plannedKeys_.insert(key).second) continue;
            if (std::exchange(skipNext_, false)) continue;
            const double off = std::exchange(lateBy_, 0.0);
            std::normal_distribution<double> hand(8.0, 28.0);
            plans_.push_back({when + (off != 0.0 ? off : (std::clamp)(hand(random_), -65.0, 65.0)), static_cast<ImGuiKey>(key)});
        }
        for (auto it = plans_.begin(); it != plans_.end();) {
            if (it->first > now) { ++it; continue; }
            if (now - it->first < 300) {
                press(it->second, true);
                keysDown_[it->second] = chance(55, 90);
            }
            it = plans_.erase(it);
        }
        lastPull_ = now;
    }

    UIManager& ui_;
    VulkanRenderer& renderer_;
    Asked asked_;
    std::vector<Command> commands_;
    std::ofstream marks_, presses_;
    FILE* pipe_ = nullptr;
    std::mt19937 random_{20261225};

    size_t at_ = 0;
    double time_ = 0.0;
    bool first_ = true, done_ = false, tookFrame_ = false, recording_ = true, cursorShown_ = true, sizeSaid_ = false;
    int stage_ = 0;
    int64_t frame_ = 0, saved_ = 0;
    std::chrono::steady_clock::time_point began_, started_ = std::chrono::steady_clock::now();

    ImVec2 mouse_{900.0f, 760.0f}, from_, to_;
    double moveMs_ = 1, bow_ = 0, past_ = 0, holdMs_ = 0, nextLetter_ = 0;
    bool down_ = false;

    bool walking_ = false, pressing_ = false, skipNext_ = false;
    double lateBy_ = 0;
    std::vector<std::array<double, 6>> path_;  // Of the camera: pull ms, target x and y, yaw, pitch, distance
    int32_t planned_ = 0, lastPull_ = 0;
    std::set<int> plannedKeys_;
    std::map<ImGuiKey, bool> held_;
    std::map<ImGuiKey, double> keysDown_;
    std::deque<std::pair<float, float>> seen_;
    std::vector<std::pair<double, ImGuiKey>> plans_;
};

std::shared_ptr<Session> begin(UIManager& ui) {
    Asked a = asked();
    // Never the user's own logs: their names don't belong in a video
    SettingsCache::instance().get().overlayLogsFolder = a.logs;
    auto session = std::make_shared<Session>(ui, std::move(a));
    if (!session->read()) return nullptr;
    awow::debugOverlaysHidden() = true;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    imgui_item_log::setRecording(true);
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    // Its own clipboard, never the user's
    platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* { return ownClipboard().c_str(); };
    platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) { ownClipboard() = text ? text : ""; };
    ImGuiManager* imgui = ui.getRendererForCapture()->getImGuiManager();
    imgui->useScriptedInput(static_cast<GLFWwindow*>(ui.getGlfwWindow()), static_cast<float>(kFrame));
    imgui->filmWith([session] { session->input(); }, [session] { session->overlay(); });
    return session;
}

}  // namespace session_film

#endif

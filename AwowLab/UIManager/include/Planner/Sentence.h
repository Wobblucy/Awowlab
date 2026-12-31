#pragma once
#include "AwlUI/Theme.h"
#include "AwlUI/Text.h"
#include "imgui.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace awlui { struct NumberSpec; }

namespace planner {

// A line of text with controls in it, broken where the room ends. It is put together first and drawn after, when it is
// known how much room it takes.
class Sentence {
public:
    using Draw = std::function<void(ImVec2 at)>;     // `at`: the top left of something as high as a button

    void add(float width, Draw draw);
    void words(std::string text, ImVec4 colour = awlui::theme::TextSecondary, awlui::TextRole role = awlui::TextRole::Body);
    // A word with a menu behind it; `rows` draws what is in it
    void menu(std::string id, std::string label, std::function<void()> rows);
    void button(std::string label, std::function<void()> clicked);
    void icon(std::string id, void (*icon)(ImDrawList*, ImVec2, float, ImU32), std::string tip, bool active, std::function<void()> clicked);
    void number(std::string id, int32_t value, const awlui::NumberSpec& spec, float width, std::function<void(int32_t)> set);
    void rest(float width);                          // some room before what follows
    void lead();                                     // the words before belong to what comes now

    bool empty() const { return parts_.empty(); }
    ImVec2 layOut(float room);                       // how much it takes
    void draw(ImVec2 at) const;

private:
    struct Part {
        float width = 0;
        float before = 0;
        bool words = false;
        bool leads = false;                          // stays with what follows it, like "from" with who
        Draw draw;
        ImVec2 at;
    };
    std::vector<Part> parts_;
    float rest_ = 0;
};

}  // namespace planner

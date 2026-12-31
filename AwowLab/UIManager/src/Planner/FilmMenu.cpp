#include "Planner/FilmMenu.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/FileDialog.h"
#include "Core/Plan/PlanFile.h"
#include "Core/LocalizationManager.h"
#include "Core/Utils/FileNameUtils.h"
#include "Core/Video/VideoWriter.h"
#include "Planner/PlanMarks.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

using awlui::TextRole;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kFilmMenuWidth = 420.0f;
constexpr uint32_t kFullBits = 10'000'000, kSmallBits = 4'000'000, kLeastBits = 700'000;
constexpr uint64_t kSmallBytes = 10'000'000;   // what Discord takes from anybody
constexpr double kShortestFilm = 0.5;

}  // namespace

bool FilmMenu::isOpen() const { return asked_ || awlui::MenuOpen("##film"); }

std::optional<FilmMenu::Wish> FilmMenu::draw(const About& about, const std::string& title, const std::string& clean, ImVec2 buttonMin, ImVec2 buttonMax) {
    if (std::exchange(asked_, false)) {
        names_ = 0;                      // real names are asked for each time
        size_ = 0;                       // and what can be sent anywhere is offered first
        part_ = about.clips.size() > 1 ? Clips : All;
        awlui::OpenMenu("##film");
    }
    const float s = awlui::Scale(), width = kFilmMenuWidth * s, padding = 14.0f * s;
    if (!awlui::BeginPanelPopup("##film", buttonMin, buttonMax, width, padding, awlui::DisplaySize().y * 0.85f)) return std::nullopt;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = awlui::Available().x, line = awlui::LineHeight(TextRole::Body) + 4.0f * s, little = awlui::LineHeight(TextRole::Secondary) + 4.0f * s;
    const auto choose = [&](const char* id, std::initializer_list<const char*> choices, int* chosen) {
        if (awlui::SegmentedChoiceWidth(choices.begin(), static_cast<int>(choices.size())) <= room) {
            awlui::SegmentedChoice(id, choices.begin(), static_cast<int>(choices.size()), chosen);
            return;
        }
        int i = 0;
        for (const char* label : choices) {
            if (awlui::MenuItem({.label = label, .checked = *chosen == i, .keepOpen = true})) *chosen = i;
            ++i;
        }
    };
    const auto caption = [&](const char* text) {
        awlui::Gap(14.0f * s);
        awlui::SectionCaption(text, nullptr, T::TextMuted, room);
        awlui::Gap(6.0f * s);
    };
    awlui::Paragraph(TextRole::Subheading, L("planner.film_button"), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Gap(4.0f * s);
    awlui::Paragraph(TextRole::Body, L("planner.film_hint"), room, line, T::TextSecondary);

    caption(L("planner.film_part"));
    // The stage goes last, for not every plan has any
    const bool stages = about.stageTo > about.stageFrom;
    if (!stages && part_ == Stage) part_ = All;
    if (stages) choose("##part", {L("planner.film_all"), L("planner.film_clips"), L("planner.film_half_minute"), L("planner.film_stage")}, &part_);
    else choose("##part", {L("planner.film_all"), L("planner.film_clips"), L("planner.film_half_minute")}, &part_);
    Wish wish;
    wish.to = about.seconds;
    if (part_ == Clips) {
        wish.clips = about.clips;
    } else if (part_ == HalfMinute) {
        wish.from = (std::min)(about.now, (std::max)(about.seconds - 1.0, 0.0));
        wish.to = (std::min)(wish.from + 30, about.seconds);
    } else if (part_ == Stage) {
        wish.from = about.stageFrom;
        wish.to = about.stageTo;
    }
    awlui::Gap(6.0f * s);
    double longest = wish.to - wish.from;
    if (!wish.clips.empty()) {
        longest = 0;
        for (const auto& [from, to] : wish.clips) longest = (std::max)(longest, to - from);
    }
    const std::string stretch = wish.clips.empty() ? LF("planner.film_stretch_fmt", clockOf(wish.from).c_str(), clockOf(wish.to).c_str())
                                                   : LF("planner.film_clips_fmt", static_cast<int>(wish.clips.size()), clockOf(std::ceil(longest - 0.05)).c_str());
    awlui::Paragraph(TextRole::Secondary, stretch.c_str(), room, little, T::TextSecondary);
    awlui::Gap(6.0f * s);
    const std::string view = about.follows.empty() ? std::string(L("planner.film_view")) : LF("planner.film_view_one_fmt", about.follows.c_str());
    awlui::Paragraph(TextRole::Secondary, view.c_str(), room, little, T::TextSecondary);

    caption(L("common.names"));
    choose("##names", {L("planner.film_names_role"), L("planner.film_names_real"), L("planner.film_names_none")}, &names_);
    wish.names = names_ == 0 ? NamesShown::StandIns : names_ == 1 ? NamesShown::Real : NamesShown::None;

    caption(L("planner.film_size"));
    choose("##size", {L("planner.film_small"), L("planner.film_full")}, &size_);
    const double seconds = wish.to - wish.from;
    bool fits = longest >= kShortestFilm;
    wish.bitsPerSecond = kFullBits;
    std::string says = LF("planner.film_about_fmt", static_cast<int>(std::ceil(seconds * kFullBits / 8e6)));
    if (size_ == 0) {
        wish.width = 1280;
        wish.height = 720;
        wish.rate = 30;
        wish.bitsPerSecond = VideoWriter::bitsFor(kSmallBytes, longest, kSmallBits);
        fits = fits && wish.bitsPerSecond >= kLeastBits;
        says = L(fits ? "planner.film_fits" : "planner.film_too_long");
    }
    awlui::Gap(6.0f * s);
    awlui::Paragraph(TextRole::Secondary, says.c_str(), room, little, fits ? T::TextSecondary : T::Warn);
    awlui::Gap(12.0f * s);
    awlui::Checkbox(L("planner.film_explain"), &explain_);
    wish.explain = explain_;

    awlui::Gap(16.0f * s);
    awlui::BeginDisabled(!fits);
    const bool save = awlui::Button(L("planner.film_save"), awlui::ButtonVariant::Primary);
    awlui::EndDisabled();
    if (save) awlui::CloseMenu();
    awlui::PopSpacing();
    awlui::EndPanelPopup();
    if (!save) return std::nullopt;
    const std::string& called = wish.names == NamesShown::Real ? title : clean;
#if AWOWLAB_UI_CAPTURE
    // Nobody is there to answer the dialog
    if (const char* file = std::getenv("AWOWLAB_SAVE_VIDEO")) {
        wish.file = awow::files::pathFromUtf8(file);
        // Twice as large, to cut close-ups from
        if (std::getenv("AWOWLAB_SAVE_LARGE")) {
            wish.width = 3840;
            wish.height = 2160;
            wish.bitsPerSecond *= 3;
        }
        return wish;
    }
#endif
    const std::string chosen = FileDialog::saveVideoFile(L("planner.film_button"), awow::files::utf8FromPath(fight_plan::planFileFor({}, called).stem()) + ".mp4");
    if (chosen.empty()) return std::nullopt;
    wish.file = awow::files::pathFromUtf8(chosen);
    return wish;
}

}  // namespace planner

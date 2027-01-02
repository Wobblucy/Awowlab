// An open plan saved as a video: its pictures one by one, each at its own moment of the plan, with the abilities as they
// come and who does what about them
#include "Planner/PlanView.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Camera/Camera3D.h"
#include "Core/BrowserHelper.h"
#include "Core/LocalizationManager.h"
#include "Core/Utils/FileNameUtils.h"
#include "Core/Video/VideoWriter.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"
#include "UI/SpellIconLoader.h"

#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <utility>

using awlui::TextRole;
using fight_plan::SheetCast;
using fight_plan::SheetJob;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr int kReadyPictures = 8;        // of the window: for a change of the plan to reach the replay, and the fonts
constexpr double kMostWaitForIcons = 5;  // seconds
constexpr double kRunUp = 1.5, kRunUpStep = 0.05;   // seconds of the plan before the first picture, for smoke to rise and people to be on their way
constexpr double kCardBefore = 2.5;          // a card comes this long before the cast lands, or when it begins
constexpr double kCardStays = 3.5, kCardToRead = 7;    // and stays at least so long
constexpr double kCardAfter = 1;
constexpr double kCardFade = 0.2;
constexpr size_t kMostCards = 3, kMostLetters = 240;
constexpr float kCardWidth = 300, kFilmEdge = 18;

ImVec4 fadedTo(ImVec4 colour, float alpha) {
    colour.w *= alpha;
    return colour;
}

// Whole sentences, as many as can be read while the card is there
std::string firstSentences(const std::string& text) {
    std::string one = text;
    std::ranges::replace(one, '\n', ' ');
    if (one.size() <= kMostLetters) return one;
    size_t end = 0;
    for (size_t at = one.find(". "); at != std::string::npos && at < kMostLetters; at = one.find(". ", at + 1)) end = at + 1;
    if (end > 0) return one.substr(0, end);
    end = one.rfind(' ', kMostLetters);
    return one.substr(0, end == std::string::npos ? one.size() : end) + "\xE2\x80\xA6";
}

}  // namespace

struct PlanView::Film {
    enum class Phase : uint8_t { GettingReady, RunningUp, Filming, Finishing, Over };
    FilmMenu::Wish wish;
    Phase phase = Phase::GettingReady;
    std::unique_ptr<VideoWriter> writer;
    Camera3D camera;
    uint16_t room = 0;                   // that it shows
    ImTextureID picture{};
    double backTo = 0;                   // where the white line was
    double began = 0;                    // on the clock
    int windows = 0;                     // pictures of the window since then
    int next = 0, total = 0;
    size_t clip = 0;                     // of the wish's
    std::filesystem::path firstFile;
    std::string problem;
    std::map<uint32_t, double> first;    // when each spell comes for the first time

    std::filesystem::path fileOf(size_t piece) const {
        std::filesystem::path one = firstFile;
        one.replace_filename(firstFile.stem().wstring() + L" " + std::to_wstring(piece + 1) + firstFile.extension().wstring());
        return one;
    }
    // The same again for its next piece
    void beginClip(size_t number) {
        clip = number;
        if (!wish.clips.empty()) {
            std::tie(wish.from, wish.to) = wish.clips[clip];
            wish.file = fileOf(clip);
        }
        next = 0;
        total = (std::max)(1, static_cast<int>(std::lround((wish.to - wish.from) * wish.rate)));
    }
    void beginWriting() {
        writer = std::make_unique<VideoWriter>(VideoWriter::Settings{wish.file, wish.width, wish.height, wish.rate, wish.bitsPerSecond});
        phase = Phase::RunningUp;
    }
    // How much of all its pieces there is, in seconds of the plan
    double part() const {
        double done = 0, all = 0;
        for (size_t i = 0; i < wish.clips.size(); ++i) {
            const double length = wish.clips[i].second - wish.clips[i].first;
            all += length;
            if (i < clip) done += length;
        }
        const double here = phase == Phase::Filming ? next / static_cast<double>(total) : phase == Phase::Finishing || phase == Phase::Over ? 1.0 : 0.0;
        return wish.clips.empty() ? here : (done + here * (wish.to - wish.from)) / all;
    }
    double at(int number) const { return wish.from + number / static_cast<double>(wish.rate); }
    void fail(const char* why) {
        problem = why;
        writer.reset();
        phase = Phase::Over;
    }
};

PlanView::PlanView() = default;
PlanView::~PlanView() = default;

NamesShown PlanView::shows() const { return film_ ? film_->wish.names : namesShown(); }

std::optional<std::pair<uint32_t, uint32_t>> PlanView::filmSize() const {
    if (!film_) return std::nullopt;
    return std::pair(film_->wish.width, film_->wish.height);
}

void PlanView::startFilm(const Inputs& in, FilmMenu::Wish wish) {
    in.playback.pause();
    auto film = std::make_unique<Film>();
    film->wish = std::move(wish);
    film->backTo = t_;
    film->began = awlui::Now();
    film->firstFile = film->wish.file;
    // Windows asked about that name, not about those with a number
    const auto older = [&] {
        std::error_code error;
        for (size_t i = 0; i < film->wish.clips.size(); ++i) {
            if (std::filesystem::exists(film->fileOf(i), error)) return true;
        }
        return false;
    };
    for (int again = 2; older(); ++again) {
        film->firstFile = film->wish.file;
        film->firstFile.replace_filename(film->wish.file.stem().wstring() + L" (" + std::to_wstring(again) + L")" + film->wish.file.extension().wstring());
    }
    film->beginClip(0);
    film->first = firstTimes(film->wish.from);

    // What can be seen of the map between the bar and the timeline fills the film
    const ImVec2 display = awlui::DisplaySize(), size(static_cast<float>(film->wish.width), static_cast<float>(film->wish.height));
    const float bottom = display.y - timeline_.height(), high = (std::max)(bottom - seenTop_, 1.0f);
    const std::optional<Spot> middle = floorUnder(in.camera, ImVec2(display.x * 0.5f, (seenTop_ + bottom) * 0.5f));
    film->camera = in.camera;
    if (middle) {
        const float want = see(in.camera, *middle).perYard * (std::min)(size.x / display.x, size.y / high);
        film->camera.setTarget(static_cast<float>(plan_->middleX + middle->north), static_cast<float>(plan_->middleY - middle->east), 0);
        canvasSize_ = size;
        for (int i = 0; i < 4 && want > 0; ++i) {
            canvas_ = awlui::SceneDrawList();   // only for its size to count
            const float now = see(film->camera, *middle).perYard;
            canvas_ = nullptr;
            if (now > 0) film->camera.zoom(film->camera.getDistance() * (now / want - 1.0f));
        }
    }
    film->room = sheet_->roomAt(film->wish.from);
    film_ = std::move(film);
    readBook(in);
}

void PlanView::endFilm(PlaybackController& playback) {
    if (!film_) return;
    const double back = film_->backTo;
    film_.reset();
    goTo(playback, back);
}

PlanView::FilmNext PlanView::nextFilmPicture(PlaybackController& playback) {
    using Phase = Film::Phase;
    if (!film_) return FilmNext::None;
    Film& film = *film_;
    if (film.phase == Phase::GettingReady || film.phase == Phase::Over) return FilmNext::None;
    if (film.phase == Phase::RunningUp) {
        t_ = (std::max)(0.0, film.wish.from - kRunUp + film.next++ * kRunUpStep);
        if (film.next * kRunUpStep >= kRunUp) {
            film.phase = Phase::Filming;
            film.next = 0;
            if (film.clip == 0) film.began = awlui::Now();
        }
        goTo(playback, t_);
        return FilmNext::Unkept;
    }
    if (film.writer->done()) {
        const VideoWriter::Problem problem = film.writer->problem();
        if (problem != VideoWriter::Problem::None) {
            film.fail(L(problem == VideoWriter::Problem::NoEncoder ? "planner.film_no_encoder" : "planner.film_cant_write"));
        } else {
            film.writer.reset();
            film.phase = Phase::Over;
            if (film.clip + 1 < film.wish.clips.size()) {
                film.beginClip(film.clip + 1);
                film.beginWriting();
            }
        }
        return FilmNext::None;
    }
    if (film.phase == Phase::Finishing) return FilmNext::None;
    if (!film.writer->ready()) return FilmNext::Soon;
    t_ = film.at(film.next);
    goTo(playback, t_);
    return FilmNext::Keep;
}

void PlanView::takeFilmPicture(const uint8_t* pixels, bool bgra) {
    if (!film_ || !film_->writer) return;
    film_->writer->add(pixels, bgra ? VideoWriter::Order::Bgra : VideoWriter::Order::Rgba);
    if (++film_->next < film_->total) return;
    film_->writer->finish();
    film_->phase = Film::Phase::Finishing;
}

void PlanView::showFilmPicture(ImTextureID picture) {
    if (film_) film_->picture = picture;
}

void PlanView::filmFailed() {
    if (film_) film_->fail(L("planner.film_failed"));
}

void PlanView::placeFilmCamera(Camera3D& camera) {
    if (!film_) return;
    if (const uint16_t room = sheet_->roomAt(t_); !only() && room != film_->room && film_->phase == Film::Phase::Filming) {
        canvasSize_ = ImVec2(static_cast<float>(film_->wish.width), static_cast<float>(film_->wish.height));
        canvas_ = awlui::SceneDrawList();       // only for its size to count
        fitRoom(film_->camera, 0, 0);
        canvas_ = nullptr;
        film_->room = room;
    }
    camera = film_->camera;
    if (!only()) return;
    const Spot spot = sheet_->whereIs(only_, t_);
    camera.setTarget(static_cast<float>(plan_->middleX + spot.north), static_cast<float>(plan_->middleY - spot.east), 0);
}

// ---- What is written over it ----------------------------------------------------------------------------------------

void PlanView::drawOverFilm(const Inputs& in, ImDrawList* draw, ImVec2 size) {
    if (!film_) return;
    const awlui::ScaleFor scale(filmScale(size.y));
    drawTold(in, draw, size, {film_->first, film_->wish.explain});
}

std::map<uint32_t, double> PlanView::firstTimes(double from) const {
    std::map<uint32_t, double> first;
    for (const SheetCast& cast : sheet_->casts()) {
        if (cast.lands >= from) first.try_emplace(cast.cast->spell, cast.begins);
    }
    return first;
}

void PlanView::drawTold(const Inputs& in, ImDrawList* draw, ImVec2 size, const Told& told) {
    const float s = awlui::Scale();
    canvas_ = draw;
    canvasSize_ = size;
    picked_ = {};                        // that is for whoever works on it
    placeMarks(in);
    drawPeople(in);
#if AWOWLAB_UI_CAPTURE
    if (std::getenv("AWOWLAB_SAVE_BARE")) return;      // the film gets its own cards
#endif

    // Dark behind the writing, whatever the floor is like
    const auto shade = [&](float top, float bottom, int above, int below) {
        draw->AddRectFilledMultiColor(ImVec2(0, top), ImVec2(size.x, bottom), IM_COL32(0, 0, 0, above), IM_COL32(0, 0, 0, above), IM_COL32(0, 0, 0, below), IM_COL32(0, 0, 0, below));
    };
    shade(0, 70.0f * s, 170, 0);
    const float edge = kFilmEdge * s;
    const std::string clock = awlui::format::formatClock(static_cast<int32_t>(t_ * 1000 + 0.5));
    const float clockWidth = awlui::TextWidth(TextRole::Heading, clock.c_str());
    awlui::TextOn(draw, ImVec2(size.x - edge - clockWidth, edge), TextRole::Heading, clock.c_str(), 0, T::TextPrimary);
    const std::string& name = plan_->name.empty() ? plan_->encounterName : plan_->name;
    awlui::TextOn(draw, ImVec2(edge, edge), TextRole::Heading, name.c_str(), size.x * 0.6f, T::TextPrimary);
    std::string stage;
    if (!plan_->stages.empty()) stage = plan_->stages[sheet_->stageAt(t_)].name;
    if (const auto one = only()) stage += (stage.empty() ? "" : " \xC2\xB7 ") + plan_->players[*one].name;
    if (!stage.empty() && stage != name) {
        awlui::TextOn(draw, ImVec2(edge, edge + awlui::LineHeight(TextRole::Heading) + 2.0f * s), TextRole::Secondary, stage.c_str(), size.x * 0.6f, T::TextSecondary);
    }
    drawFilmCards(in, draw, size, told);
    canvas_ = nullptr;
}

void PlanView::drawFilmCards(const Inputs& in, ImDrawList* draw, ImVec2 size, const Told& told) {
    struct Card {
        const SheetCast* cast;           // none: only something the plan says
        std::vector<size_t> jobs;
        double from, until;
        bool explain;
        std::string note;
    };
    // Those of one spell that begin together are one
    std::vector<Card> cards;
    for (const SheetCast& cast : sheet_->casts()) {
        const auto first = told.first.find(cast.cast->spell);
        const bool explain = told.explain && first != told.first.end() && std::abs(first->second - cast.begins) < 0.01;
        const double from = (std::min)(cast.begins, cast.lands - kCardBefore);
        const double until = (std::max)(cast.lands + kCardAfter, from + (explain ? kCardToRead : kCardStays));
        if (t_ < from || t_ >= until) continue;
        const auto same = std::ranges::find_if(cards, [&](const Card& c) { return c.cast->cast->spell == cast.cast->spell && std::abs(c.cast->begins - cast.begins) < 0.01; });
        Card& card = same != cards.end() ? *same : cards.emplace_back(Card{&cast, {}, from, until, explain, {}});
        if (card.note.empty()) card.note = cast.cast->note;
        for (size_t j = 0; j < sheet_->jobs().size(); ++j) {
            if (sheet_->jobs()[j].job->cast == cast.cast->id) card.jobs.push_back(j);
        }
    }
    for (const fight_plan::Step& step : sheet_->steps()) {
        const std::string& note = step.casts.empty() ? fight_plan::noteOf(*plan_, *sheet_, step) : std::string();
        const double from = (std::max)(step.at - kCardBefore, 0.0), until = from + kCardToRead;
        if (!note.empty() && t_ >= from && t_ < until) cards.push_back(Card{nullptr, {}, from, until, false, note});
    }
    // Too many: the oldest that need nobody go first
    while (cards.size() > kMostCards) {
        const auto idle = std::ranges::find_if(cards, [](const Card& c) { return c.jobs.empty() && c.note.empty(); });
        cards.erase(idle != cards.end() ? idle : cards.begin());
    }

    const float s = awlui::Scale(), edge = kFilmEdge * s, width = kCardWidth * s, padding = 10.0f * s, icon = 34.0f * s;
    const float inside = width - 2 * padding;
    float y = edge + awlui::LineHeight(TextRole::Heading) + awlui::LineHeight(TextRole::Secondary) + 14.0f * s;
    for (const Card& card : cards) {
        // Each kind of job on lines of its own: "Soak: 1 Group A, 2 Group B"
        std::vector<std::pair<std::string, std::string>> lines;
        std::set<std::string> given;     // kinds the game picks people for
        for (const size_t j : card.jobs) {
            const SheetJob& job = sheet_->jobs()[j];
            const auto assigned = plan_->assigned.find(job.job->id);
            std::string who = !job.job->whoever.empty() ? sheet_->titleOf(job.job->whoever) : !job.enemy.empty() ? job.enemy : assigned != plan_->assigned.end() ? sheet_->titleOf(assigned->second) : std::string();
            if (who.empty()) continue;
            const std::string kind = sheet_->kindTitle(j);
            if (!job.job->whoever.empty()) {
                if (given.insert(kind).second) lines.emplace_back(kind, L("planner.film_whoever"));
                continue;
            }
            if (job.number > 0) who = std::to_string(job.number) + " " + who;
            const auto same = std::ranges::find(lines, kind, &std::pair<std::string, std::string>::first);
            if (same == lines.end()) lines.emplace_back(kind, who);
            else same->second += ", " + who;
        }
        std::string does;
        if (card.explain && card.cast) {
            if (const BossBook::Words* words = book_ ? book_->wordsFor(card.cast->cast->spell, card.cast->name) : nullptr) does = firstSentences(words->does);
        }

        const float gap = 6.0f * s;
        float height = 2 * padding + (card.cast ? icon : -gap);
        if (!card.note.empty()) height += gap + awlui::LinesOn(nullptr, {}, TextRole::Body, card.note.c_str(), inside, {});
        if (!does.empty()) height += gap + awlui::LinesOn(nullptr, {}, TextRole::Body, does.c_str(), inside, {});
        for (const auto& [kind, who] : lines) height += gap + awlui::LinesOn(nullptr, {}, TextRole::Body, (kind + ": " + who).c_str(), inside, {});
        if (y + height > size.y - edge) break;

        const float alpha = told.still ? 1.0f : static_cast<float>(std::clamp((std::min)(t_ - card.from, card.until - t_) / kCardFade, 0.0, 1.0));
        const ImVec2 min(edge, y), max(edge + width, y + height);
        draw->AddRectFilled(min, max, awlui::ToU32(fadedTo(T::Surface0, 0.86f * alpha)), T::RadiusCard * s);
        draw->AddRect(min, max, awlui::ToU32(fadedTo(T::BorderStrong, alpha)), T::RadiusCard * s, 0, 1.0f * s);
        ImVec2 at(min.x + padding, min.y + padding);
        if (card.cast && in.icons) {
            draw->AddImageRounded(in.icons->getSpellIcon(card.cast->cast->spell), at, ImVec2(at.x + icon, at.y + icon), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, static_cast<int>(255 * alpha)), 4.0f * s);
        }
        const double left = card.cast ? card.cast->lands - t_ : 0;
        char seconds[16]{};
        if (left > 0.05) std::snprintf(seconds, sizeof(seconds), "%.1f", left);
        const float secondsWidth = left > 0.05 ? awlui::TextWidth(TextRole::Number, "00.0") : 0.0f;
        const float middle = at.y + icon * 0.5f;
        if (card.cast) awlui::TextOn(draw, ImVec2(at.x + icon + 9.0f * s, middle - awlui::LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, card.cast->title.c_str(),
                      inside - icon - 9.0f * s - (secondsWidth > 0 ? secondsWidth + 6.0f * s : 0.0f), fadedTo(T::TextPrimary, alpha));
        if (secondsWidth > 0) {
            const float own = awlui::TextWidth(TextRole::Number, seconds);
            awlui::TextOn(draw, ImVec2(max.x - padding - own, middle - awlui::LineHeight(TextRole::Number) * 0.5f), TextRole::Number, seconds, 0, fadedTo(T::Accent, alpha));
        }
        if (card.cast) at.y += icon + gap;
        if (!card.note.empty()) at.y += awlui::LinesOn(draw, at, TextRole::Body, card.note.c_str(), inside, fadedTo(T::TextPrimary, alpha)) + gap;
        if (!does.empty()) at.y += awlui::LinesOn(draw, at, TextRole::Body, does.c_str(), inside, fadedTo(T::TextSecondary, alpha)) + gap;
        for (const auto& [kind, who] : lines) at.y += awlui::LinesOn(draw, at, TextRole::Body, (kind + ": " + who).c_str(), inside, fadedTo(T::TextPrimary, alpha)) + gap;
        y += height + 8.0f * s;
    }
}

// ---- The window meanwhile -------------------------------------------------------------------------------------------

void PlanView::renderFilm(const Inputs& in) {
    using Phase = Film::Phase;
    Film& film = *film_;
    ++film.windows;
    if (film.phase == Phase::GettingReady) {
        bool waits = film.windows < kReadyPictures;
        if (in.icons) {
            for (const auto& [spell, first] : film.first) in.icons->getSpellIcon(spell);
            waits = waits || in.icons->hasIconsInFlight();
        }
        if (!waits || (film.windows >= kReadyPictures && awlui::Now() - film.began > kMostWaitForIcons)) {
            film.beginWriting();
        }
    }
    const ImVec2 display = awlui::DisplaySize();
    if (display.x < 1 || display.y < 1) return;   // minimised

    const float s = awlui::Scale();
    if (film.picture) {
        const float fits = (std::min)(display.x / film.wish.width, display.y / film.wish.height);
        const ImVec2 half(film.wish.width * fits * 0.5f, film.wish.height * fits * 0.5f);
        awlui::SceneDrawList()->AddImage(film.picture, ImVec2(display.x * 0.5f - half.x, display.y * 0.5f - half.y), ImVec2(display.x * 0.5f + half.x, display.y * 0.5f + half.y));
    }

    const bool over = film.phase == Phase::Over, saved = over && film.problem.empty();
    const double part = over && !saved ? 0.0 : film.part();
    const int clips = static_cast<int>(film.wish.clips.size());
    const bool going = film.phase == Phase::Filming || (film.clip > 0 && !over);
    std::string says, more;
    if (saved && clips > 1) says = LF("planner.film_clips_saved_fmt", clips);
    else if (saved) says = LF("planner.share_saved_fmt", awow::files::utf8FromPath(film.wish.file.filename()).c_str());
    else if (over) says = film.problem;
    else if (going && clips > 1) says = LF("planner.film_saving_clip_fmt", static_cast<int>(film.clip) + 1, clips, static_cast<int>(part * 100));
    else if (film.phase == Phase::Filming) says = LF("planner.film_saving_fmt", static_cast<int>(part * 100));
    else says = L(film.phase == Phase::Finishing ? "planner.film_finishing" : "planner.film_getting_ready");
    if (const double took = awlui::Now() - film.began; going && took > 3 && part > 0.01) {
        more = LF("planner.film_left_fmt", awlui::format::formatClock(static_cast<int32_t>(took * (1 - part) / part * 1000)).c_str());
    }
    const float width = (std::min)(460.0f * s, display.x - 32.0f * s), padding = 16.0f * s, line = awlui::LineHeight(TextRole::Body);
    const float text = awlui::WrappedHeight(TextRole::Body, says.c_str(), width - 2 * padding, line + 4.0f * s);
    const float height = 2 * padding + text + 26.0f * s + T::ControlHeight * s;
    const ImVec2 min((display.x - width) * 0.5f, display.y - height - 28.0f * s), max(min.x + width, min.y + height);
    awlui::BeginSceneBox("##PlanFilm", min, max);
    awlui::MoveTo(ImVec2(min.x + padding, min.y + padding));
    awlui::Paragraph(TextRole::Body, says.c_str(), width - 2 * padding, line + 4.0f * s, over && !saved ? T::Danger : T::TextPrimary);
    const float bar = min.y + padding + text + 8.0f * s;
    awlui::FillRect(ImVec2(min.x + padding, bar), ImVec2(max.x - padding, bar + 4.0f * s), T::Surface3, 2.0f * s);
    awlui::FillRect(ImVec2(min.x + padding, bar), ImVec2(min.x + padding + (width - 2 * padding) * static_cast<float>(part), bar + 4.0f * s), T::Accent, 2.0f * s);
    const float buttons = max.y - padding - T::ControlHeight * s;
    if (!more.empty()) awlui::TextAt(ImVec2(min.x + padding, buttons + (T::ControlHeight * s - awlui::LineHeight(TextRole::Secondary)) * 0.5f), TextRole::Secondary, more.c_str());
    const char* close = L(over ? "btn.close" : "common.cancel");
    float x = max.x - padding - awlui::ButtonWidth(close, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
    awlui::MoveTo(ImVec2(x, buttons));
    bool ends = awlui::Button(close, awlui::ButtonVariant::Ghost) || awlui::KeyPressed(ImGuiKey_Escape);
    if (saved) {
        const char* folder = L("common.show_in_folder");
        x -= 8.0f * s + awlui::ButtonWidth(folder, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary);
        awlui::MoveTo(ImVec2(x, buttons));
        if (awlui::Button(folder, awlui::ButtonVariant::Primary)) BrowserHelper::showInFolder(awow::files::utf8FromPath(film.wish.file));
    }
    awlui::EndSceneBox();
    if (ends) endFilm(in.playback);
}

}  // namespace planner

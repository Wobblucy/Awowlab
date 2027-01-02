#pragma once
#include "Core/Plan/PlanCheck.h"
#include "Core/Plan/PlanDesk.h"
#include "Core/Plan/PlanDuties.h"
#include "Core/Plan/PlanLinks.h"
#include "Planner/BossBook.h"
#include "Camera/Camera3D.h"
#include "Planner/FilmMenu.h"
#include "Planner/FloorPen.h"
#include "Planner/PlanTimeline.h"
#include "Planner/RaidMenu.h"
#include "Planner/ShareMenu.h"
#include "Planner/TakeMenu.h"
#include "AwlUI/Layout.h"
#include "UI/ActorVisibilitySettings.h"
#include "UI/CameraSettings.h"
#include "UI/NameplateSettings.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PlaybackController;
class SpellIconLoader;

namespace planner {

class Sentence;

// An open plan, in place of the replay's bar, panels and playback: the map from above with everybody on it, who does
// what, and the fight on a timeline. The replay draws the floor, the enemies and what their casts look like.
//
// What somebody does on the map counts at the white line on the timeline: it changes the key frame that is there or
// makes one. Whatever is picked has a line of text over the timeline that says what it does, and each word of it that
// can be changed is a control. All changes go to the PlanDesk; the replay follows when PlanSession loads the result.
class PlanView {
public:
    // The plan to work on, which has to live until another one is shown or this is gone. `elsewhere`: in another room
    // than the last one, so the camera has to look for it.
    struct BodyChoice {
        std::string name;
        uint32_t body = 0;
        float height = 0;            // yards
    };
    void setBodies(std::vector<BodyChoice> bodies) { bodies_ = std::move(bodies); }   // that its enemies can have
    void setRooms(std::vector<uint16_t> rooms) { rooms_ = std::move(rooms); }   // of its fight, that there are pictures of
    void show(fight_plan::PlanDesk& desk, const fight_plan::NameBook& names, bool elsewhere);
    void setRaids(std::vector<RaidMenu::Raid> raids) { raid_.setRaids(std::move(raids)); }   // of other plans
    // Why the plan's file can't be shown as it is now; empty when it can
    void setProblem(std::string problem) { problem_ = std::move(problem); }
    // Something to know, until it is closed or something else is said
    void say(std::string text) { note_ = std::move(text); }
    enum class Saving : uint8_t { Done, Soon, Failed };
    void setSaving(Saving saving) { saving_ = saving; }
    double now() const { return t_; }
    bool wantsPull() const { return wantsPull_; }       // it was left to pick a pull to hold against the plan
    // Whoever wasn't where the plan wants them in this pull is shown, one after the other
    // `miss`: the one to begin at
    void holdAgainst(fight_plan::PullSketch pull, std::optional<size_t> miss);
    // It was left to see that pull itself, from this moment of it; and the miss that was told
    std::optional<double> wantsPullReplay() const { return pullFrom_; }
    std::optional<size_t> miss() const { return miss_; }
    // The other pulls of that night: how many there are, and once they are read, those
    using Night = std::shared_ptr<const std::vector<fight_plan::PullSketch>>;
    void offerNight(size_t pulls) { nightPulls_ = pulls; }
    bool wantsNight() const { return wantsNight_; }
    void holdNight(Night night) {
        night_ = std::move(night);
        miss_.reset();
    }
    bool holdsNight() const { return night_ != nullptr; }
    bool holdsPull() const { return pull_.has_value(); }
    bool wantsReplay() const { return wantsReplay_; }   // it was left to watch the plan as any other pull
    // It was left for something after which this plan opens again
    bool comesBack() const { return wantsReplay_ || wantsPull_ || wantsNight_ || pullFrom_; }

    // How the replay is to draw the scene
    const CameraSettings& camera() const { return camera_; }
    const ActorVisibilitySettings& units() const { return units_; }
    const NameplateSettings& nameplates() const { return nameplates_; }

    // The camera is the replay's: it gets it back the way it was
    void takeCamera(Camera3D& camera);
    void giveCameraBack(Camera3D& camera);

    struct Inputs {
        PlaybackController& playback;
        Camera3D& camera;
        SpellIconLoader* icons = nullptr;
    };
    enum class Goes : uint8_t { Nowhere, Home, Planner };
    Goes render(const Inputs& in);
    void spellTip(const Inputs& in, uint32_t spell);   // for a spell's icon on the floor, under the mouse

    // ---- PlanFilm.cpp: the plan saved as a video. Its pictures are drawn between two of the window's, which shows the
    // last one, and how far it is, in the meantime.
    std::optional<std::pair<uint32_t, uint32_t>> filmSize() const;   // width and height, while there is one
    static float filmScale(float height) { return height / 720.0f; }   // of text and signs in it
    enum class FilmNext : uint8_t { None, Soon, Unkept, Keep };
    FilmNext nextFilmPicture(PlaybackController& playback);
    void placeFilmCamera(Camera3D& camera);
    void drawOverFilm(const Inputs& in, ImDrawList* draw, ImVec2 size);
    void takeFilmPicture(const uint8_t* pixels, bool bgra);
    void showFilmPicture(ImTextureID picture);
    void filmFailed();
    PlanView();
    ~PlanView();

private:
    using Did = fight_plan::Did;
    using Names = fight_plan::Names;
    using Picked = fight_plan::Picked;
    using Spot = fight_plan::Spot;
    using Edit = fight_plan::PlanDesk::Edit;

    struct Eye {
        float x = 0, y = 0, distance = 0;
    };
    struct Seen {
        ImVec2 at;
        float perYard = 0;               // pixels
        bool visible = false;
    };
    // Somebody or something on the map that can be clicked
    struct Mark {
        enum class Is : uint8_t { Player, Dead, Enemy, OpenJob, Spot, Marker };
        Is is = Is::Player;
        size_t index = 0;                // of the plan's players, enemies, jobs or markers; a spot is a job's
        std::string id;
        ImVec2 at;
        float radius = 0;
        bool named = false, example = false;
    };
    // What a click on the map is for, when it isn't to pick somebody
    enum class Aim : uint8_t { None, Target, OneMore, Copy, Job, Drift, Marker, NewMarker, Place };
    // Since the mouse went down on the map
    struct Press {
        enum class On : uint8_t { Nothing, Turn, Pan, Floor, Box, Aim, People, Size, Spin, Target, Marker };
        On on = On::Nothing;
        ImVec2 from;
        Spot spot;
        std::string id;                  // who was under it
        bool wasPicked = false;
        bool moved = false;
        double t = 0;
        double turn = 0;                 // degrees, so far
    };

    // ---- PlanView.cpp
    void take();                         // draws what is on the desk now
    void hideNames();                    // from who looks at the screen, when that is wanted
    void rest(PlaybackController& playback);
    Seen see(Camera3D& camera, Spot spot, float height = 0) const;
    // In the middle of what is left between `top` and `below` of the picture's edges
    // In the middle of what is left free at the top, below and at the right
    void lookAt(Camera3D& camera, Spot spot, float top, float below, float right = 0) const;
    void fitRoom(Camera3D& camera, float top, float below, float right = 0) const;
    float besideWho() const;             // how much of the right the panel covers
    void showOnly(Camera3D& camera, std::optional<size_t> player);
    std::optional<size_t> only() const;
    Goes drawBar(const Inputs& in);
    void drawKeys(ImVec2 buttonMin, ImVec2 buttonMax);
    void drawPlanName(ImVec2 buttonMin, ImVec2 buttonMax);
    float drawProblem(float top);
    void drawPart(const Inputs& in, float top);
    void hopPart(PlaybackController& playback, int way) const;
    void moveCamera(const Inputs& in);
    float yardOnScreen(Camera3D& camera) const;   // pixels, in the middle of the picture
    void dragMap(Camera3D& camera) const;
    void takeKeys(const Inputs& in);
    void playKeys(PlaybackController& playback);     // that only have to do with watching
    static void playOrPause(PlaybackController& playback);
    void goToSoon(double seconds) { go_ = seconds; goTries_ = 0; }
    // `field`: a number or the like that is changed again and again, which is one change to take back
    bool change(Did what, const Edit& edit, const char* field = nullptr);
    void takeBack(bool again);

    // ---- PlanFilm.cpp
    void startFilm(const Inputs& in, FilmMenu::Wish wish);
    void renderFilm(const Inputs& in);   // in place of everything else in the window
    // What is written over the plan for whoever watches it
    struct Told {
        std::map<uint32_t, double> first;    // when each spell comes for the first time
        bool explain = false;                // what it does, that first time
        bool still = false;                  // nothing fades: it may stand anywhere for as long as somebody talks
    };
    std::map<uint32_t, double> firstTimes(double from) const;
    void drawTold(const Inputs& in, ImDrawList* draw, ImVec2 size, const Told& told);
    void drawFilmCards(const Inputs& in, ImDrawList* draw, ImVec2 size, const Told& told);
    void endFilm(PlaybackController& playback);
    // What is drawn on now, and how players are shown there: the film's while one of its pictures is made
    ImVec2 canvas() const { return canvas_ ? canvasSize_ : awlui::DisplaySize(); }
    NamesShown shows() const;

    // ---- PlanShow.cpp: the plan shown to others, one step after the other
    struct Show {
        enum class Tool : uint8_t { Hand, Pen, Arrow };
        FloorPen pen;
        Tool tool = Tool::Hand;          // what the left button does on the map
        int colour = 0;
        Camera3D before;                 // the camera the plan has again after it
        bool above = true;
        std::optional<uint16_t> room;
    };
    void startShow(const Inputs& in);
    void renderShow(const Inputs& in);   // in place of everything else in the window
    std::vector<size_t> toShow() const;  // of the plan's steps
    void hopShow(PlaybackController& playback, int way);
    void showKeys(const Inputs& in);
    void usePen(const Inputs& in);
    bool drawShowBar(const Inputs& in);  // true: that's it

    // ---- PlanPick.cpp: the mouse on the map
    void placeMarks(const Inputs& in);
    void drawPeople(const Inputs& in);
    void drawLinks(const Inputs& in, ImDrawList* draw, std::optional<size_t> me);
    void drawPicked(const Inputs& in);
    void drawUnderMouse(const Inputs& in);
    void usePointer(const Inputs& in);
    void tryDrag(const Inputs& in, bool last);
    void clickFor(const Inputs& in);     // Aim
    void stopAiming() { aim_ = Aim::None; }
    void drawAim(float top);
    void drawSceneMenu(const Inputs& in);
    void markerRow();                    // of the menu on the floor
    void drawMapTools(const Inputs& in, float top, float beside);     // beside the map: where north is, and the signs to put on it
    std::optional<Spot> floorUnder(Camera3D& camera, ImVec2 mouse) const;
    const Mark* markAt(ImVec2 mouse) const;
    void pick(Picked picked);
    std::optional<size_t> pickedFrame() const;   // the key frame of who is picked that this moment lies on
    Names pickedIds() const;
    std::optional<Seen> spinHandle(Camera3D& camera) const;   // turns people around their middle
    Spot pickedMiddle() const;
    std::optional<Seen> sizeHandle(Camera3D& camera) const;
    std::string pickedTitle() const;
    bool standsStill(const std::string& enemy) const;   // it has no key frame yet, so it is where it stands that moves
    void removePicked();

    // ---- PlanLine.cpp: the line over the timeline
    void drawLine(const Inputs& in);
    void linePeople(const Inputs& in, Sentence& line);
    void lineShape(Sentence& line, const fight_plan::Cast& cast);
    void lineRest(Sentence& line, size_t job);
    // How many stand together, of a cast or, with a job, of whoever has its debuff
    void lineCrowd(Sentence& line, const std::string& cast, std::optional<size_t> job);
    void lineKnock(Sentence& line, size_t frame);
    void lineCast(const Inputs& in, Sentence& line);
    void lineDeath(Sentence& line);
    void lineMarker(Sentence& line);
    void lineAssignment(Sentence& line, const Names& jobs, bool alone);
    void lineRepeat(const Inputs& in, Sentence& line);
    // When something is: at a time, or before or after a cast
    struct When {
        const char* id;
        std::string word;                // "all there by"
        fight_plan::Moment moment;
        std::string cast;                // it can't be tied to, being that cast itself
        Did did;
        std::vector<std::string> choices;   // other words to choose from, with `chosen` the one it has
        size_t chosen = 0;
        std::function<void(size_t)> choose;
        std::function<void(fight_plan::FightPlan&, fight_plan::Moment)> set;
        bool follow = true;              // the white line goes there too
    };
    void lineWhen(Sentence& line, When when);
    void lineLasts(Sentence& line, size_t job);

    // ---- PlanCharacters.cpp
    void characterRows(const Inputs& in, const std::function<void(const fight_plan::Character&)>& chosen);
    void bringRows(const Inputs& in, Spot spot);     // the same, to have them come in there at the white line
    void lookRows(const std::string& enemy);
    const char* lookOf(uint32_t body) const;         // its name; null when it isn't known
    void lineCharacter(const Inputs& in, Sentence& line, const std::string& enemy);
    void lineEffects(Sentence& line, const Names& who);
    void askEffect(Names who);                       // a spell's, from the list of the boss's
    void putEffect(const BossBook::Entry& entry);
    void lineSpeed(Sentence& line, size_t frame);

    // ---- PlanWho.cpp
    void drawWho(const Inputs& in, float top);
    void drawFill(const fight_plan::SheetAbility& ability, const std::string& cast, size_t turn);
    std::string fillLabel() const;
    // One job and who has it, which opens the menu for that; with `measure` only how wide it is
    float drawJob(const Inputs& in, size_t job, bool named, ImVec2 at, bool measure);
    void drawShowMenu(const Inputs& in);
    void drawJobMenu(const Inputs& in);  // once in each window that has jobs in it, after them

    // ---- PlanBuild.cpp: one step of the plan after the other
    struct Flow;
    void drawBetween(float room);            // PlanBetween.cpp: what each role does when no step has them anywhere
    void drawSteps(const Inputs& in, float room);
    void drawStep(const Inputs& in, size_t step, float room);
    size_t hitsOf(const fight_plan::Step& step);
    void drawWords(const fight_plan::Step& step, float room);
    void drawOpenStep(const Inputs& in, const fight_plan::Step& step, float room);
    void drawKind(const Inputs& in, const std::vector<size_t>& jobs, float room);
    void stepEnd(const Inputs& in, const fight_plan::Step& step, Flow& flow);
    void drawMine(const Inputs& in, float room);
    void drawKeepAll(float room);
    void openStep(const Inputs& in, size_t step);
    void placeSpots(const Inputs& in);       // of the open step, for the mouse and to be drawn; for those who watch, of what is cast
    void placeSpotsOf(const Inputs& in, const fight_plan::Step& step);
    void openNextStep(const Inputs& in);     // that isn't done
    // The next click on the map says where these people go; `at` is found for a job
    void startPlacing(Names who, fight_plan::Moment at);
    void startPlacingOrPick(const Inputs& in, size_t job);
    bool placeNext(const std::string& cast);     // of its jobs, the first without a spot; false when all have one
    void placeAt(Spot spot);
    // Rows of menus: whom the game picks from, what a cast can bring, and who can be moved
    void poolRows(const Names* now, const std::function<void(const Names&)>& chosen);
    void bringRows(const std::string& cast);
    void moverRows(const fight_plan::Moment& at);

    // ---- PlanMisses.cpp
    void checkPull();
    double plannedAt(const fight_plan::Verdict& verdict) const;
    std::string nameOf(const std::string& person, uint16_t spec) const;     // of somebody in a pull
    // Everything that was missed in the pull or over the night, beside the map; how wide that is
    float drawFound(const Inputs& in, float top);
    struct Found {
        uint16_t spec = 0;
        std::string who, count, what;
    };
    std::vector<Found> found() const;
    void pickFound(const Inputs& in, size_t index);
    void drawForGame(float room);        // under them: a copy for the addon
    float forGameHeight(float room);
    std::string forGameSays() const;
    void drawMiss(const Inputs& in, ImDrawList* draw, const fight_plan::Verdict& one, uint16_t spec, const std::string& name, float alpha);
    void tell(size_t miss);
    float drawMisses(const Inputs& in, float top);   // its height
    void drawWhereTheyWere(const Inputs& in, ImDrawList* draw);

    // ---- PlanMenus.cpp
    void readBook(const Inputs& in);     // what the boss can cast, once
    void castTip(const Inputs& in, const fight_plan::SheetCast& cast);
    const fight_plan::SheetCast* castAt(Spot floor) const;   // that is on the map now, the closest
    void drawAddCast(const Inputs& in, bool asked, ImVec2 min, ImVec2 max);
    void drawGroups(bool asked, ImVec2 min, ImVec2 max);
    void startRepeat();
    void copyPicked();
    void pasteThere();
    void askName(Names who, const std::string& now);   // `now`: the name it has, if any
    void drawNaming(ImVec2 min, ImVec2 max);
    void askRaid(RaidMenu::Players people = {});     // everybody's name in one list
    void drawRaid(ImVec2 min, ImVec2 max);
    void drawNameless(float room);
    void groupMenu(const fight_plan::SheetGroup& group);        // who is in it
    void drawFirstSteps(float room);
    bool giveName(const std::string& name);   // to whoever naming_ is about; false when it can't have it

    fight_plan::PlanDesk* desk_ = nullptr;
    const fight_plan::NameBook* names_ = nullptr;
    // What is drawn in this picture. A change shows in the next one, so nothing goes away under who draws it.
    std::shared_ptr<fight_plan::PlanDesk::Version> shown_;
    const fight_plan::FightPlan* plan_ = nullptr;
    const fight_plan::PlanSheet* sheet_ = nullptr;
    // The same without real names, while those are hidden. What is changed is changed in the plan on the desk.
    struct Masked {
        std::shared_ptr<fight_plan::PlanDesk::Version> of;
        fight_plan::FightPlan plan;
        std::unique_ptr<fight_plan::PlanSheet> sheet;
    };
    std::unique_ptr<Masked> masked_;
    Picked picked_;                      // as it was when this picture began
    double t_ = 0;                       // seconds into the fight
    std::string problem_, note_;
    Saving saving_ = Saving::Done;
    CameraSettings camera_;
    ActorVisibilitySettings units_;
    NameplateSettings nameplates_;
    PlanTimeline timeline_;
    std::optional<uint16_t> fitted_;     // the room that everybody was in the picture of; from there on it is the user's
    float seenTop_ = 0;                  // the map's part of the window, under the bar
    std::string only_;                   // whose part is shown, by id; empty: everybody
    Eye beforeOnly_;
    std::optional<double> go_;           // where the white line is to go once the fight is that long
    int goTries_ = 0;

    bool wantsReplay_ = false, wantsPull_ = false;
    std::optional<fight_plan::PullSketch> pull_;
    std::shared_ptr<fight_plan::PlanDesk::Version> checked_;     // the version it was held against
    fight_plan::PlanCheck check_;
    std::optional<double> pullFrom_;
    size_t nightPulls_ = 0;
    std::string gameText() const;        // the misses on screen, for the addon
    enum class GameCopy : uint8_t { No, Done, TooLong, NoSpot };
    GameCopy gameCopy_ = GameCopy::No;   // how that went
    std::optional<size_t> copiedOne_;    // which was picked then
    bool wantsNight_ = false;
    Night night_;
    std::shared_ptr<fight_plan::PlanDesk::Version> nightChecked_;
    fight_plan::NightCheck nightCheck_;
    std::optional<size_t> habit_;        // of its habits, whose misses are on the map
    float foundHeight_ = 0;
    std::vector<size_t> misses_;         // of its verdicts
    std::optional<size_t> miss_;         // of `misses_`, the one that is told
    std::vector<Mark> marks_;
    std::vector<fight_plan::Ring> rings_;    // of linked people
    Press press_;
    std::string hovered_;                // by id
    double hoveredSince_ = 0;
    double tried_ = 0, tryTook_ = 0;     // seconds: the last time a drag was worked out, and how long that took
    Aim aim_ = Aim::None;
    std::string aimAt_;                  // whose: a cast's or a job's id, or which marker
    std::string menuOn_;                 // who the map's menu is about; empty: the floor
    Spot menuSpot_;
    std::optional<fight_plan::Clip> clip_;

    std::string field_;                  // the last one that was changed, and when
    double fieldAt_ = 0;
    std::optional<fight_plan::Stretch> repeat_;
    std::vector<uint16_t> rooms_;
    std::vector<BodyChoice> bodies_;

    bool whoOpen_ = true;
    std::string openStep_;               // by id
    std::shared_ptr<fight_plan::PlanDesk::Version> hitsFor_;
    std::vector<std::vector<size_t>> hits_;      // of hitsFor_: whom each of its casts hits, see hitsOf
    bool scrollToStep_ = false, scrollNow_ = false;
    struct {
        std::string step;                // copied to the other casts just now
        size_t casts = 0;
        double at = -100;
    } copied_;
    bool showStep_ = false;              // all of the open one, wherever it was clicked
    float openHeight_ = 0;
    Picked seenPicked_;                  // what openStep_ was last chosen for
    struct {
        std::string step, was;           // whose note is in the field, and what it said in the plan
        char text[fight_plan::kLongestNote + 1]{};
    } words_;
    struct {
        const fight_plan::PlanSheet* of = nullptr;
        std::shared_ptr<const fight_plan::PlanDesk::Version> keeps;      // so no other sheet can come to lie where `of` did
        size_t player = 0;
        std::vector<fight_plan::Duty> all;
    } mine_;                             // what the one player who is shown has to do
    size_t seenDuty_ = SIZE_MAX;         // the one the list has moved to
    struct {
        Names who;
        fight_plan::Moment at;
        Names then;                      // who is next, for the same moment
    } placing_;                          // for Aim::Place
    bool betweenOpen_ = false;
    bool moreOfCast_ = false;            // everything that can be said about a cast is in its line
    bool fillSpots_ = true;              // whoever does it the other times stands where the first ones did
    float listHeight_ = 0, whoBottom_ = 0;
    struct {
        std::string job;
        ImVec2 min, max;
        bool asked = false;
    } jobMenu_;
    char jobName_[96]{};
    std::string jobNameWas_;
    struct {
        Names who;
        bool again = false;              // a player or a group that has a name already
        std::string was;
        char text[96]{};
        bool asked = false, taken = false;
    } naming_;
    char planName_[120]{};
    std::string members_;                // the group whose menu is to open
    RaidMenu raid_;
    std::vector<std::string> duties_;    // of each player, while that is open
    bool nameless_ = true;               // it is still said that nobody has a name
    ShareMenu share_;
    TakeMenu take_;
    FilmMenu filmMenu_;
    struct Film;
    std::unique_ptr<Film> film_;
    std::unique_ptr<Show> show_;
    ImDrawList* canvas_ = nullptr;       // of the film's picture that is drawn now
    ImVec2 canvasSize_;
    Names wearOn_;                       // whom the spell that is chosen there is only put on
    bool addCast_ = false;               // the key for it was pressed
    std::optional<BossBook> book_;
    bool toldCast_ = false;              // the mouse is on a cast on the map, and it says which

    struct {
        float yaw = 0, pitch = 0, distance = 0, height = 0, x = 0, y = 0, z = 0;
        bool above = false;
    } replays_;                          // camera
};

// "Anybody but tanks", for groups the game picks somebody from
std::string poolTitle(const fight_plan::PlanSheet& sheet, const std::vector<std::string>& pool);

}  // namespace planner

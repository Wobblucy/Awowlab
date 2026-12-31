#include "AbilityPreview/BossPreviewScreen.h"
#include "AbilityPreview/CreatureLooks.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/ErrorLogger.h"
#include "Core/LocalizationManager.h"
#include "Core/Utils/ExecutablePath.h"
#include "AbilityPreview/SpellFactLines.h"
#include <algorithm>
#include <iterator>
#include <system_error>
#include <utility>

namespace ability_preview {

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr double kPauseBeforeReplay = 700.0;   // ms
constexpr float kListWidth = 300.0f;
constexpr float kRowHeight = 34.0f;
constexpr float kPhaseHeight = 40.0f;
constexpr float kGroupHeight = 28.0f;
constexpr float kIndent = 14.0f;
constexpr int kDeepest = 3;                    // indents, so names keep their room
constexpr float kControlsHeight = 44.0f;
constexpr float kTextHeight = 132.0f;
constexpr float kAdvancedTextHeight = 262.0f;

// Behind the raid, looking up at the boss across what it aims at
constexpr Vec3 kEye{0.0f, 0.0f, 8.0f};
constexpr Vec3 kLookAt{30.0f, 0.0f, 3.2f};
constexpr float kFov = 1.0471976f;             // 60 degrees
// Yards behind kEye, however small the effect: further for a towering boss,
// closer in for one the size of a player
constexpr float kNearest = -8.0f, kFurthest = 6.0f;
constexpr float kUsualHeight = 9.0f;
constexpr float kMostBack = 48.0f;             // the room's back wall is not much further
constexpr float kInPicture = 0.94f;            // of the way to the picture's edge
constexpr std::array<float, 2> kFloorCentre{20.0f, 0.0f};

const char* tagKey(Confidence confidence) {
    switch (confidence) {
        case Confidence::NameMatch: return "preview.name_match";
        case Confidence::NothingToShow: return "preview.text_only";
        default: return nullptr;
    }
}

// Shown for what the easier difficulties don't have
const char* onlyOnKey(const PhaseEntry& e) {
    if (e.startsAt(Difficulty::Mythic)) return "preview.mythic_only";
    if (e.startsAt(Difficulty::Heroic)) return "preview.heroic_up";
    return nullptr;
}

// Whether a real pull has shown an ability the guide leaves out
const char* seenKey(const PhaseEntry& e) {
    if (!(e.flags & kNotInGuide)) return nullptr;
    return e.flags & kSeenInPull ? "preview.hidden_seen" : "preview.hidden_unseen";
}

// Those abilities are a phase of their own, which the game has no name for
const char* phaseName(const Phase& p) {
    return !p.entries.empty() && (p.entries.front().flags & kNotInGuide) ? L("preview.hidden") : p.name.c_str();
}

// "Tanks · Deadly", from the guide's marks
std::string marks(uint32_t flags) {
    constexpr std::pair<uint32_t, const char*> kMarks[] = {
        {kDeadly, "preview.mark_deadly"}, {kImportant, "preview.mark_important"}, {kInterruptible, "preview.mark_interrupt"},
        {kForTanks, "preview.mark_tanks"}, {kForHealers, "preview.mark_healers"}, {kForDamage, "preview.mark_damage"}};
    std::string out;
    for (const auto& [flag, key] : kMarks) {
        if (!(flags & flag)) continue;
        if (!out.empty()) out += " · ";
        out += L(key);
    }
    return out;
}

// "Mind control · Stuns", from the spell data
std::string factLine(const Ability& a) {
    constexpr const char* kKeys[] = {
        "preview.fact_mind_control", "preview.fact_absorbs_healing", "preview.fact_cuts_healing", "preview.fact_stuns",
        "preview.fact_silences", "preview.fact_roots", "preview.fact_fears", "preview.fact_slows",
        "preview.fact_knocks_back", "preview.fact_pulls_in", "preview.fact_kills", "preview.fact_magic",
        "preview.fact_curse", "preview.fact_disease", "preview.fact_poison", "preview.fact_shields_caster"};
    static_assert(std::size(kKeys) == static_cast<size_t>(Fact::Count));
    std::string out;
    for (size_t i = 0; i < std::size(kKeys); ++i) {
        if (!a.has(static_cast<Fact>(i))) continue;
        if (!out.empty()) out += " · ";
        out += L(kKeys[i]);
    }
    return out;
}

}  // namespace

BossPreviewScreen::~BossPreviewScreen() {
    scene_.close();
    renderer_.cleanup();   // waits for the GPU, so the floor can go too
    floors_.cleanup();
}

std::filesystem::path BossPreviewScreen::packFolder() {
    return awow::getExecutableDirectoryPath() / "PNG" / "BossPreviews";
}

std::filesystem::path BossPreviewScreen::recipeFolder() {
    return awow::getExecutableDirectoryPath() / "data" / "encounter_previews";
}

void BossPreviewScreen::open(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool,
                             bool srgbTarget, const std::filesystem::path& folder) {
    rendererReady_ = renderer_.initialize(physicalDevice, device, queue, commandPool, srgbTarget);
    // Its pool argument is only for textures ImGui draws, and ImGui has its own
    floors_.initialize(device, physicalDevice, queue, commandPool, VK_NULL_HANDLE);

    folder_ = folder;
    setup_.open(recipeFolder(), folder);
    findBosses();
    if (bosses_.empty() && setup_.hasRecipes()) openSetup();
}

void BossPreviewScreen::findBosses() {
    bosses_.clear();
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder_, error)) {
        if (entry.path().extension() != ".awap") continue;
        PreviewPack pack;
        if (pack.load(entry.path().string())) {
            bosses_.push_back({entry.path(), pack.encounterName(), pack.encounterId()});
        } else if (!pack.madeByOlder()) {      // those count as missing, and setup makes them again
            AWOW_LOG_ERROR("PREVIEW", "Could not read " + entry.path().string());
        }
    }
    std::ranges::sort(bosses_, {}, &Boss::name);
    std::vector<uint32_t> have;
    for (const Boss& b : bosses_) have.push_back(b.encounter);
    missing_ = setup_.missing(have);
    if (!bosses_.empty()) chooseBoss(0);
}

void BossPreviewScreen::closeBoss() {
    motion_ = {};
    scene_.close();
    renderer_.clear();
    boss_ = -1;
    lines_.clear();
    line_ = -1;
    onStage_ = false;
    pack_ = PreviewPack{};
}

void BossPreviewScreen::openSetup() {
    closeBoss();                   // its file is about to be replaced
    setup_.reset();
    settingUp_ = true;
}

void BossPreviewScreen::chooseBoss(int index) {
    closeBoss();
    boss_ = index;
    if (!pack_.load(bosses_[index].path.string())) return;
    if (PreviewPack words; words.loadWords(recipeFolder() / (std::to_string(pack_.encounterId()) + ".awrc"))) pack_.takeWords(words);
    pack_.enlarge([](uint32_t display) { return serverScales().of(display); });

    const MapWorldBounds floor = floors_.setCurrentEncounter(pack_.encounterId());
    if (floor.valid) {
        renderer_.setFloor(floors_.getCurrentImageView(), floors_.getCurrentSampler(), kFloorCentre,
                           {floor.maxX - floor.minX, floor.maxY - floor.minY});
    } else {
        renderer_.setFloor(VK_NULL_HANDLE, VK_NULL_HANDLE, {}, {});
    }
    for (const Phase& p : pack_.phases()) {
        for (const PhaseEntry& e : p.entries) lines_.push_back({&p, &e});
    }
    if (!lines_.empty()) chooseLine(0);
}

void BossPreviewScreen::chooseLine(int index) {
    line_ = index;
    time_ = 0;
    playing_ = true;
    const PhaseEntry& e = *lines_[index].entry;
    const Ability& a = pack_.abilities()[e.ability];
    // An empty stage would look like something failed to load
    onStage_ = rendererReady_ && !a.items.empty() && scene_.open(pack_, a, pack_.casters()[e.caster]);
    if (!onStage_) return;
    motion_ = motionFor(pack_, a, pack_.casters()[e.caster]);
    renderer_.prepare(pack_, scene_);
    extent_ = scene_.extent(Camera::look(kEye, kLookAt, kFov, 1.0f));
    leastBack_ = std::clamp(scene_.casterHeight() - kUsualHeight, kNearest, kFurthest);
    aspect_ = 0;
}

bool BossPreviewScreen::show(uint32_t spell, double ms) {
    const auto find = [&] {
        return std::ranges::find_if(lines_, [&](const Line& l) { return pack_.abilities()[l.entry->ability].spell == spell; });
    };
    auto it = find();
    for (int i = 0; i < static_cast<int>(bosses_.size()) && it == lines_.end(); ++i) {
        chooseBoss(i);
        it = find();
    }
    if (it == lines_.end()) return false;
    chooseLine(static_cast<int>(it - lines_.begin()));
    scrollToChoice_ = true;
    playing_ = false;
    time_ = ms;
    return true;
}

bool BossPreviewScreen::render() {
    const float s = awlui::Scale();
    drawn_ = false;

    awlui::Crumb crumbs[3];
    int crumbCount = 0;
    crumbs[crumbCount++] = {L("common.home")};
    crumbs[crumbCount++] = {L("preview.title")};
    if (settingUp_) crumbs[crumbCount++] = {L("preview.setup_crumb")};
    else if (boss_ >= 0) crumbs[crumbCount++] = {bosses_[boss_].name.c_str()};
    const awlui::KeyHint keys[] = {{"Space", L("preview.key_play")}, {"Up/Down", L("preview.key_choose")}};
    const awlui::TaskFrame frame = awlui::BeginTaskFrame("##BossPreview", L("landing.title"), crumbs, crumbCount, 1,
                                                         L("common.back"), keys, line_ >= 0 ? 2 : 0);
    const bool escape = awlui::KeyPressed(ImGuiKey_Escape);
    const bool leave = frame.crumbClicked == 0 || (escape && (!settingUp_ || bosses_.empty()));

    if (settingUp_) {
        const float edge = 16.0f * s;
        const bool done = setup_.render(ImVec2(frame.min.x + frame.margin, frame.min.y + edge),
                                        ImVec2(frame.max.x - frame.margin, frame.max.y - edge));
        // Backing out while it works would only look like it had stopped
        if (done || (escape && !bosses_.empty() && !setup_.working())) {
            settingUp_ = false;
            findBosses();
        }
        awlui::EndTaskFrame();
        return leave;
    }

    if (pack_.abilities().empty()) {
        awlui::EmptyState("##nopreviews", "?", L("preview.none_title"), L("preview.none_hint"));
        awlui::EndTaskFrame();
        return leave;
    }

    const int count = static_cast<int>(lines_.size());
    int wanted = line_;
    if (awlui::KeyPressed(ImGuiKey_DownArrow)) ++wanted;
    if (awlui::KeyPressed(ImGuiKey_UpArrow)) --wanted;
    wanted = std::min(std::max(wanted, 0), count - 1);
    if (wanted != line_) {
        chooseLine(wanted);
        scrollToChoice_ = true;
    }
    if (awlui::KeyPressed(ImGuiKey_Space, false) && !awlui::FocusRingShown()) playing_ = !playing_;

    const float top = frame.min.y + 16.0f * s, bottom = frame.max.y - 16.0f * s;
    const float left = frame.min.x + frame.margin;
    const float listRight = left + kListWidth * s;
    renderList(ImVec2(left, top), ImVec2(listRight, bottom));
    if (line_ >= 0) renderPreview(ImVec2(listRight + 24.0f * s, top), ImVec2(frame.max.x - frame.margin, bottom));

    awlui::EndTaskFrame();
    return leave;
}

void BossPreviewScreen::renderList(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const float width = max.x - min.x;
    float top = min.y;
    if (bosses_.size() > 1) {
        std::vector<const char*> names;
        for (const Boss& b : bosses_) names.push_back(b.name.c_str());
        int chosen = boss_;
        awlui::MoveTo(min);
        awlui::NextItemWidth(width);
        if (awlui::Combo("##boss", &chosen, names.data(), static_cast<int>(names.size())) && chosen != boss_) {
            chooseBoss(chosen);
            if (lines_.empty()) return;
        }
        top += 40.0f * s;
    }
    float bottom = max.y;
    if (setup_.hasRecipes()) {
        bottom -= 44.0f * s;
        awlui::MoveTo(ImVec2(min.x, bottom + 10.0f * s));
        const std::string label = missing_ > 0 ? LF("preview.setup_get_missing", missing_) : std::string(L("preview.setup_change"));
        if (awlui::Button((label + "##setup").c_str(), missing_ > 0 ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost)) {
            openSetup();
            return;
        }
    }
    awlui::MoveTo(ImVec2(min.x, top));
    awlui::BeginArea("##abilities", ImVec2(width, bottom - top), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float rowWidth = awlui::Available().x - 4.0f * s;
    const auto heading = [&](TextRole role, const std::string& text, float x, float height) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        awlui::TextAt(ImVec2(at.x + x, at.y + height - awlui::TextLineHeight() - 6.0f * s), role, text.c_str(), rowWidth - x);
        awlui::MoveTo(ImVec2(at.x, at.y + height));
    };
    int clicked = -1;
    for (int i = 0; i < static_cast<int>(lines_.size()); ++i) {
        const PhaseEntry& e = *lines_[i].entry;
        const Ability& a = pack_.abilities()[e.ability];
        const bool newPhase = i == 0 || lines_[i].phase != lines_[i - 1].phase;
        if (newPhase && !lines_[i].phase->name.empty()) heading(TextRole::Subheading, phaseName(*lines_[i].phase), 0.0f, kPhaseHeight * s);
        if (!e.group.empty() && (newPhase || e.group != lines_[i - 1].entry->group)) {
            heading(TextRole::Caption, e.group, 12.0f * s, kGroupHeight * s);
        }
        awlui::PushId(i);
        if (scrollToChoice_ && i == line_) awlui::ScrollToCursor(0.5f);
        const awlui::RowState row = awlui::BeginRow("##ability", rowWidth, kRowHeight * s, i == line_);
        float right = rowWidth;
        const auto tag = [&](const char* key, ImVec4 colour) {
            if (!key) return;
            const float tagWidth = awlui::TextWidth(TextRole::Caption, L(key)) + 12.0f * s;
            right -= tagWidth;
            awlui::CellText(row, right, tagWidth, TextRole::Caption, L(key), colour);
        };
        tag(onlyOnKey(e), T::Accent);
        tag(tagKey(a.confidence), T::TextMuted);
        tag(seenKey(e), e.flags & kSeenInPull ? T::Accent : T::TextMuted);
        const float x = (12.0f + kIndent * static_cast<float>(std::min<int>(e.depth, kDeepest))) * s;
        awlui::CellText(row, x, right - x - 8.0f * s, tagKey(a.confidence) ? TextRole::Muted : TextRole::Body, a.name.c_str());
        if (row.clicked) clicked = i;
        awlui::EndRow();
        awlui::PopId();
    }
    scrollToChoice_ = false;
    awlui::PopSpacing();
    awlui::EndArea();
    if (clicked >= 0) chooseLine(clicked);
}

void BossPreviewScreen::renderPreview(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const PhaseEntry& entry = *lines_[line_].entry;
    const Ability& a = pack_.abilities()[entry.ability];
    const float width = max.x - min.x;
    float textTop = min.y;
    const spell_facts::Spell* facts = spell_facts::store().find(a.spell);
    const bool known = facts != nullptr;
    bool advanced = known && spell_facts::advancedShown();

    if (onStage_) {
        const float imageBottom = max.y - (kControlsHeight + (advanced ? kAdvancedTextHeight : kTextHeight)) * s;
        const float height = imageBottom - min.y;
        if (width >= 64.0f && height >= 64.0f) {
            if (playing_) {
                time_ += awlui::FrameSeconds() * 1000.0;
                if (time_ > scene_.lengthMs() + kPauseBeforeReplay) time_ = 0;
            }
            const float aspect = width / height;
            const Camera usual = Camera::look(kEye, kLookAt, kFov, aspect);
            if (aspect != aspect_) {
                aspect_ = aspect;
                back_ = std::clamp(pullBack(usual, extent_, kInPicture), leastBack_, kMostBack);
            }
            Vec3 eye = kEye;
            for (int k = 0; k < 3; ++k) eye[k] += usual.back[k] * back_;
            camera_ = Camera::look(eye, kLookAt, kFov, aspect);
            if (moves_) scene_.poseBody(motion_.at(time_, 0));
            scene_.seek(time_, camera_);
            renderer_.resize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
            const ImTextureID image = renderer_.image();
            if (image) {
                ImGui::GetWindowDrawList()->AddImage(image, min, ImVec2(max.x, imageBottom));
                drawn_ = true;
            }
        }
        renderControls(ImVec2(min.x, imageBottom), width);
        textTop = imageBottom + kControlsHeight * s;
    }

    awlui::MoveTo(ImVec2(min.x, textTop));
    awlui::BeginArea("##about", ImVec2(width, max.y - textTop));
    if (known) {
        // Always in the same place, whatever the text under it needs
        const float box = awlui::TextWidth(TextRole::Body, L("facts.advanced")) + 40.0f * s;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        awlui::MoveTo(ImVec2(at.x + awlui::Available().x - box, at.y));
        if (awlui::Checkbox(L("facts.advanced"), &advanced)) spell_facts::setAdvancedShown(advanced);
        if (awlui::LastItemHovered()) awlui::ShowTooltip(L("facts.advanced_hint"));
        awlui::MoveTo(at);
    }
    awlui::Text(TextRole::Heading, "%s", a.name.c_str());
    std::string under = pack_.casters()[entry.caster].name;
    if (const char* only = onlyOnKey(entry)) under += (under.empty() ? "" : " · ") + std::string(L(only));
    if (const std::string m = marks(entry.flags); !m.empty()) under += (under.empty() ? "" : " · ") + m;
    if (const std::string f = factLine(a); !f.empty()) under += (under.empty() ? "" : " · ") + f;
    if (!under.empty()) awlui::Text(TextRole::Secondary, "%s", under.c_str());
    if (const std::string to = facts ? spell_facts::aimText(facts->aims) : std::string(); !to.empty()) {
        awlui::Text(TextRole::Secondary, L("preview.aims"), to.c_str());
    }
    awlui::Gap(4.0f * s);
    if (!a.description.empty()) awlui::TextWrapped(TextRole::Body, "%s", a.description.c_str());
    if (!a.adds.empty()) awlui::TextWrapped(TextRole::Secondary, L("preview.adds"), a.adds.c_str());
    if (a.estimated) awlui::TextWrapped(TextRole::Muted, "%s", L("preview.damage_order"));
    if (advanced) {
        awlui::Gap(6.0f * s);
        spell_facts::drawLines(spell_facts::lines(spell_facts::store(), a.spell));
    }
    if (entry.flags & kOurBody) awlui::TextWrapped(TextRole::Muted, "%s", L("preview.our_body_note"));
    if (seenKey(entry)) {
        awlui::TextWrapped(TextRole::Muted, "%s", L(entry.flags & kSeenInPull ? "preview.hidden_seen_note" : "preview.hidden_unseen_note"));
    }
    if (a.confidence == Confidence::NameMatch) awlui::TextWrapped(TextRole::Muted, "%s", L("preview.name_match_note"));
    if (!onStage_) {
        awlui::Gap(8.0f * s);
        awlui::TextWrapped(TextRole::Muted, "%s", L(rendererReady_ ? "preview.text_only_note" : "preview.no_renderer"));
    }
    awlui::EndArea();
}

void BossPreviewScreen::renderControls(ImVec2 min, float width) {
    const float s = awlui::Scale();
    const float top = min.y + 8.0f * s;
    awlui::MoveTo(ImVec2(min.x, top));
    if (awlui::TransportButton("##restart", awlui::Transport::Back, false, true, L("preview.restart"))) time_ = 0;
    awlui::SameLineGap(6.0f * s);
    if (awlui::TransportButton("##play", playing_ ? awlui::Transport::Pause : awlui::Transport::Play, false, true,
                               L(playing_ ? "preview.pause" : "preview.play"))) {
        playing_ = !playing_;
        if (playing_ && time_ >= scene_.lengthMs()) time_ = 0;
    }
    const float track = awlui::LastItemMax().x + 16.0f * s;
    awlui::MoveTo(ImVec2(track, top));
    float seconds = static_cast<float>(scene_.time() / 1000.0);
    awlui::SliderSpec spec;
    spec.hi = std::max(0.1f, static_cast<float>(scene_.lengthMs()) / 1000.0f);
    spec.fmt = "%.1f s";
    spec.width = min.x + width - track;
    if (awlui::SliderFloat("##time", &seconds, spec)) {
        time_ = seconds * 1000.0;
        playing_ = false;
    }
}

void BossPreviewScreen::record(VkCommandBuffer cmd, uint32_t slot) {
    // The picture must be written before the UI's pass reads it
    if (drawn_) renderer_.record(cmd, slot, scene_, camera_);
}

#if AWOWLAB_UI_CAPTURE
void BossPreviewScreen::showSetupForCapture(const game_files::ArtSetup::Report* report) {
    openSetup();
    if (report) setup_.showForCapture(*report);
}
#endif

}  // namespace ability_preview

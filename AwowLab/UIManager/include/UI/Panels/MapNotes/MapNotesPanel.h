#pragma once

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "AutoAnnotationTypes.h"
#include "AnnotationLooks.h"
#include "Encounter/BossAbilityRoles.h"
#include "Encounter/BossSpellList.h"

class AnnotationManager;
class AutoAnnotationTriggerManager;
class SpellIconLoader;
class SpellCastDatabase;
class CombatDatabase;
class AuraDatabase;
class EventDatabase;
struct Annotation;
struct EnemyCasts;
struct HostileCreatureSpells;

namespace map_notes {
class RuleSentence;
}
namespace ui {
struct SpellMenuSubject;
}

// Map notes: what is drawn on the map, in one window with two tabs.
// Placed lists the markers and shapes put down by hand, the selected one
// open with its properties. Automatic lists the rules that draw a boss
// ability's effects each time it happens (the shipped ones are on until
// the user turns them off), one sentence each, the selected one with its
// words as controls; the log's suggestions for abilities no rule covers sit
// on top. Notes start from the ability itself: a boss cast's right-click
// menu has "Draw on the map when cast", and a strip under the bar reads the
// new rule back with Edit and Undo.
class MapNotesPanel {
public:
    MapNotesPanel();
    ~MapNotesPanel();

    struct Owners {
        AnnotationManager* notes = nullptr;
        AutoAnnotationTriggerManager* rules = nullptr;
        SpellIconLoader* icons = nullptr;
        const SpellCastDatabase* casts = nullptr;
        const CombatDatabase* combat = nullptr;
        const AuraDatabase* auras = nullptr;
        const EventDatabase* events = nullptr;
        const std::vector<HostileCreatureSpells>* enemies = nullptr;
        // The pull's enemies and their casts, bosses marked, as the band has them
        const std::vector<EnemyCasts>* enemyCasts = nullptr;
        std::function<int32_t()> nowMs;          // log time
        std::function<int32_t()> pullStartMs;
        std::function<void(int32_t logMs)> seek;
        std::function<std::string(uint32_t spellId)> spellName;
        // Reads names and icons for spells the log doesn't have
        std::function<void(const std::unordered_set<uint32_t>& spellIds)> loadSpells;
        // Whether a unit's guid is a player, and its name in its colour
        std::function<std::string(const std::string& guid)> unitName;
        std::function<ImVec4(const std::string& guid)> unitColour;
        std::function<void(float x, float y)> lookAt;   // puts the camera over a spot
        // Whether this computer has the art to play a note's real effect
        std::function<bool(const AutoAnnotationTrigger& note)> canPlayEffect;
        std::function<void()> switchToFree;
        bool free = false;                        // the layout is Free
        bool loading = false;                     // the pull is still being read
    };
    void setOwners(const Owners& owners) { owners_ = owners; }
    Owners& owners() { return owners_; }
    void setLayoutFree(bool free) { owners_.free = free; }

    // What the log says each boss ability did, worked out once when a pull loads
    void setRoles(boss_roles::PullRoles roles);
    void resetForNewPull();
    // Another version of the same pull: what was worked out from it goes, what is being looked at stays
    void pullChanged();
    // The Adventure Guide's spells by encounter; the caller keeps them
    void setGuideSpells(const boss_spells::GuideSpells* guide) { guide_ = guide; }

    enum class Tab { Placed, Automatic };
    bool isVisible() const { return open_; }
    void setVisible(bool visible);
    bool* visiblePtr() { return &open_; }
    // Opens on the tab the user last had, or the one that fits a first open
    void open();
    void openTab(Tab tab);
    void openRule(uint64_t ruleId);
    void openNote(uint64_t noteId);
    // A new rule for an ability, its event slot to change first
    void openNewRule(uint32_t spellId, const std::string& casterName);

    void render();

    // The rows of a boss cast's "Draw on the map when cast" submenu
    void drawCastMenu(const ui::SpellMenuSubject& subject);

    // The strip under the bar after a note was made from a menu: its height,
    // 0 when there is none. Draws it at `top`, the page's width.
    float drawStrip(float top);

    // While the window is open on an ability, the band shows its casts
    // ringed and the other boss casts faded; 0 when nothing is picked
    uint32_t previewSpellId() const;

    // Whether rules draw on the map at all (the window's menu), kept per user
    bool automaticShown() const;

#if AWOWLAB_UI_CAPTURE
    // Gives the first boss cast a look and puts up its strip, as a click in
    // its menu would, for the capture screens
    void addBossLookForCapture(map_notes::Look look);
    void selectFirstRuleForCapture();
    void startNewRuleForCapture();
    // Shows a boss's spells from the guide as if the pull were its fight, and
    // folds what is above them
    void showSpellListForCapture(uint32_t encounterId, const char* search);
    void resetForCapture();
#endif

private:
    struct Strip {
        enum class Kind { Added, Changed } kind = Kind::Added;
        uint64_t ruleId = 0;
        std::optional<AutoAnnotationTrigger> before;   // a changed rule as it was
        double shownAt = 0.0;
    };

    void renderPlaced(float x0, float top, float width, float bottom);
    void renderAutomatic(float x0, float top, float width, float bottom);
    void renderHead(float x0, float top, float width);
    void renderMoreMenu();
    void renderSuggestions(float x0, float width, bool compact);
    void renderSpellList(float x0, float width);
    void renderSpellRow(const boss_spells::BossSpell& spell, float width);
    // The fight's spells that no rule draws and nothing above suggests
    std::vector<const boss_spells::BossSpell*> undrawnSpells();
    void renderRuleRow(const AutoAnnotationTrigger& rule, float x0, float width);
    void renderRuleEditor(AutoAnnotationTrigger& rule, float x0, float width, bool isNew);
    void renderFreeRows(AutoAnnotationTrigger& rule, float x0, float width);
    void renderUntilRows(AutoAnnotationTrigger& rule, float x0, float width, float labelW, bool& changed);
    void renderAbilityPicker();
    void renderNoteRow(const Annotation& note, float x0, float width);
    void renderNoteProperties(Annotation& note, float x0, float width);

    // The editor's sentence: one call per slot of its template
    struct EditorContext;
    static bool editorSlot(std::string_view name, void* user);

    // Rules and their sentences
    map_notes::RuleSentence& sentenceFor(const AutoAnnotationTrigger& rule, bool suggestion);
    std::string spellNameOf(uint32_t spellId) const;
    int drawCount(uint64_t ruleId);
    const AutoAnnotationTrigger* ruleForSpell(uint32_t spellId) const;
    uint64_t addRule(AutoAnnotationTrigger rule);
    void commitRule(const AutoAnnotationTrigger& rule);
    void previewRule(const AutoAnnotationTrigger& rule);
    void clearPreview();
    // A suggestion for an ability no rule covers, made into a rule
    AutoAnnotationTrigger ruleFromSuggestion(const boss_roles::BossAbility& ability) const;
    std::vector<const boss_roles::BossAbility*> openSuggestions() const;
    void seekToNextCast(uint32_t spellId);

    Owners owners_;
    bool open_ = false;
    bool justOpened_ = false;
    bool everOpened_ = false;
    Tab tab_ = Tab::Automatic;
    boss_roles::PullRoles roles_;
    bool rolesReady_ = false;

    // Automatic
    uint64_t selectedRule_ = 0;
    std::optional<AutoAnnotationTrigger> newRule_;   // "Add a rule" before it is added
    bool focusNewRuleSpell_ = false;
    bool suggestionsFolded_ = false;
    bool suggestionsFoldSet_ = false;
    bool showDismissed_ = false;
    uint64_t confirmDeleteRule_ = 0;
    uint64_t addedRule_ = 0;   // just added: its row lights up for a moment
    double addedAt_ = 0.0;
    uint32_t hoveredSpell_ = 0;      // a suggestion or rule under the mouse, for the band and map preview
    uint32_t pickedSpell_ = 0;
    char pickerSearch_[64] = {};
    bool pickerJustOpened_ = false;
    ImVec2 pickerAnchorMin_;
    ImVec2 pickerAnchorMax_;
    float pickerRight_ = 0.0f;           // where the picker ends: the window's left edge
    uint64_t pickerRule_ = 0;            // the rule the picker sets; 0 for the new one
    bool openPickerNext_ = false;
    bool editorChanged_ = false;
    bool pendingSave_ = false;
    std::unordered_map<uint64_t, float> editorHeights_;   // last frame's, for the block behind each
    float newRuleHeight_ = 140.0f;
    uint64_t menuRule_ = 0;              // the rule whose row menu is open
    bool menuConfirmDelete_ = false;
    char clearsField_[32] = {};
    float bodyHeight_ = 0.0f;
    bool previewTouched_ = false;
    uint64_t previewKey_ = 0;            // what the preview on the map was built from
    // A look in a boss cast's menu under the mouse, and since when
    int menuHoverLook_ = -1;
    uint32_t menuHoverSpell_ = 0;
    double menuHoverSince_ = 0.0;

    // Every spell of the fight, built again when the pull or the boss changes
    const boss_spells::GuideSpells* guide_ = nullptr;
    std::vector<boss_spells::BossSpell> spells_;
    uint64_t spellsKey_ = 0;
    char spellSearch_[64] = {};
    bool spellsFolded_ = false;
    bool unseenFolded_ = true;
    uint32_t captureEncounter_ = 0;

    // Placed
    uint64_t selectedNote_ = 0;
    bool scrollToNote_ = false;
    std::unordered_map<uint64_t, float> noteHeights_;
    uint64_t confirmDeleteNote_ = 0;
    bool confirmClearPlaced_ = false;

    std::unordered_map<uint64_t, std::unique_ptr<map_notes::RuleSentence>> sentences_;
    std::unordered_map<uint64_t, int> drawCounts_;
    uint64_t countedEvents_ = static_cast<uint64_t>(-1);   // the cache generation drawCounts_ is from
    bool previewShown_ = false;
    std::optional<Strip> strip_;
};

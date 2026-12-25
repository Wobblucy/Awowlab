#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "UI/SpellPlaces.h"

class SpellCastDatabase;
class AuraDatabase;
class SpellIconLoader;
class ActorColorGenerator;

// Spells: the one place to change where a spec's spells show. It opens on
// a spec of the pull, lists every spell its players cast (or had on them)
// with its role and the places it shows in, and marks what the user changed
// as theirs, with a link back to the role.
class UISpellsSheet {
public:
    struct Inputs {
        const SpellCastDatabase* casts = nullptr;
        const AuraDatabase* auras = nullptr;
        SpellIconLoader* icons = nullptr;
        const ActorColorGenerator* colours = nullptr;
        const std::unordered_map<std::string_view, std::string_view>* names = nullptr;
    };
    void render(const Inputs& in);

    // Opens on a spec (0: the first of the pull), with `spellId` as the
    // cursor row when given
    void open(uint16_t specId, uint32_t spellId = 0);
    bool isVisible() const { return visible_; }
    void setVisible(bool visible) { visible_ = visible; }
    bool* getVisiblePtr() { return &visible_; }
    uint16_t specId() const { return specId_; }
    // Forgets the pull's rows, for the next pull
    void resetForNewFight();

    enum class Tab { Casts, Buffs, Debuffs };
    // Opens the spec menu (1) or the first row's role menu (2) on the next
    // frame, for the UI captures
    void openMenuForCapture(int which) { pendingMenu_ = which; }

private:
    struct Row {
        uint32_t spellId = 0;
        int count = 0;                // casts or applications in this pull
        int group = 0;                // index into the tab's groups, fixed while open
        spell_places::DebuffSource source = spell_places::DebuffSource::Trash;
        std::string sourceName;       // the boss, for a debuff from one
        std::string casters;          // who cast it, for the tooltip
    };
    // How wide a tab's columns are in this language; the spell's name takes the rest
    struct ColumnWidths {
        float source = 0.0f;
        float places[3] = {};
        float role = 0.0f;
        float casts = 0.0f;
    };
    static ColumnWidths columnWidths(Tab tab, float scale);
    static float sheetWidthFor(Tab tab);

    void rebuild(const Inputs& in);
    uint8_t defaultOf(const Row& row) const;
    void drawRoleMenu(const Row& row, const char* menuId);

    bool visible_ = false;
    bool wasVisible_ = false;
    uint16_t specId_ = 0;
    uint32_t focusSpell_ = 0;
    Tab tab_ = Tab::Casts;
    char search_[64] = {};
    std::string builtSearch_;
    bool dirty_ = true;
    const SpellCastDatabase* builtFor_ = nullptr;
    std::vector<Row> rows_;
    int cursor_ = -1;
    bool confirmReset_ = false;
    bool scrollToCursor_ = false;
    int counts_[3] = {0, 0, 0};
    int pendingMenu_ = 0;
};

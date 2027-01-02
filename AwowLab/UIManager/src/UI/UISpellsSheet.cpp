#include "UI/UISpellsSheet.h"

#include "Core/CurrentEncounter.h"
#include "Core/LocalizationManager.h"
#include "Core/MobWeightSettings.h"
#include "Core/ReplayLayout.h"
#include "Core/SpellNameDatabase.h"
#include "Color/ActorColorGenerator.h"
#include "Database/AuraDatabase.h"
#include "Database/SpellCastDatabase.h"
#include "Parser/SpecializationColors.h"
#include "UI/Benchmark/SpellRoleNames.h"
#include "UI/PullRoster.h"
#include "UI/SpellIconLoader.h"
#include "UI/SpellPlacesModel.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"

#include <algorithm>
#include <map>

namespace spells_sheet {

namespace T = awlui::theme;
using awlui::TextRole;
using benchmark::AuraRole;
using benchmark::CastRole;
using spell_places::bit;
using spell_places::DebuffSource;
using spell_places::Place;
using Tab = UISpellsSheet::Tab;

constexpr float kSpellRowHeight = 28.0f;
// Across a row, at 100%
constexpr float kNameX = 28.0f;      // after the icon
constexpr float kNameRoom = 125.0f;  // the least a spell's name gets
constexpr float kCastsGap = 10.0f;
constexpr float kRoleGap = 8.0f;
constexpr float kSourceGap = 12.0f;
constexpr float kSourcePad = 8.0f;

const Place kTabPlaces[3][3] = {
    {Place::RaidCds, Place::Cooldowns, Place::Recent},
    {Place::RaidFrames, Place::Nameplates, Place::Buffs},
    {Place::RaidFrames, Place::Nameplates, Place::Debuffs},
};

uint8_t tabMask(Tab tab) {
    uint8_t mask = 0;
    for (Place place : kTabPlaces[static_cast<int>(tab)]) mask |= bit(place);
    return mask;
}

const char* placeKey(Place place) {
    switch (place) {
        case Place::RaidCds: return "spells.place_raidcds";
        case Place::Cooldowns: return "common.cooldowns";
        case Place::Recent: return "spells.place_recent";
        case Place::RaidFrames: return "spells.place_raidframes";
        case Place::Nameplates: return "common.nameplates";
        case Place::Buffs: return "common.buffs";
        default: return "common.debuffs";
    }
}

const char* placeTipKey(Place place) {
    switch (place) {
        case Place::RaidCds: return "spells.place_raidcds_tip";
        case Place::Cooldowns: return "spells.place_cooldowns_tip";
        case Place::Recent: return "spells.place_recent_tip";
        case Place::RaidFrames: return "spells.place_raidframes_tip";
        case Place::Nameplates: return "spells.place_nameplates_tip";
        case Place::Buffs: return "spells.place_buffs_tip";
        default: return "spells.place_debuffs_tip";
    }
}

// Each tab's groups, top to bottom
const char* const kCastGroups[] = {"common.cooldowns", "spells.group_defutil", "common.rotation",
                                   "spells.group_hidden"};
const char* const kBuffGroups[] = {"spells.group_cdbuffs", "spells.group_procs", "spells.group_hidden"};
const char* const kDebuffGroups[] = {"spells.group_from_bosses", "common.from_trash",
                                     "spells.group_from_players"};

int castGroupOf(CastRole role) {
    switch (role) {
        case CastRole::MajorCooldown:
        case CastRole::MinorCooldown:
        case CastRole::Trinket: return 0;
        case CastRole::Defensive:
        case CastRole::Utility: return 1;
        case CastRole::Melee:
        case CastRole::Ignored: return 3;
        default: return 2;
    }
}

int auraGroupOf(AuraRole role) {
    switch (role) {
        case AuraRole::CooldownBuff:
        case AuraRole::MajorCooldown: return 0;
        case AuraRole::Channel:
        case AuraRole::Unimportant: return 2;
        default: return 1;
    }
}

// The cast roles in the menu's order, and the Raid cooldowns tab each feeds
struct CastChoice {
    CastRole role;
    const char* tabKey;   // null: none
};
const CastChoice kCooldownChoices[] = {{CastRole::MajorCooldown, "raidcd.tab_major"},
                                       {CastRole::MinorCooldown, "raidcd.tab_minor"},
                                       {CastRole::Trinket, "raidcd.tab_minor"},
                                       {CastRole::Defensive, "common.utility"},
                                       {CastRole::Utility, "common.utility"}};
const CastChoice kRotationChoices[] = {{CastRole::Filler, nullptr},
                                       {CastRole::ResourceSpender, nullptr},
                                       {CastRole::ProcConsumer, nullptr},
                                       {CastRole::Cantrip, nullptr}};
const CastChoice kHiddenChoices[] = {{CastRole::Melee, nullptr}, {CastRole::Ignored, nullptr}};
const AuraRole kAuraChoices[] = {AuraRole::CooldownBuff, AuraRole::MajorCooldown, AuraRole::Proc,
                                 AuraRole::Maintenance,  AuraRole::Channel,       AuraRole::Unimportant};

}  // namespace spells_sheet

using namespace spells_sheet;

void UISpellsSheet::open(uint16_t specId, uint32_t spellId) {
    visible_ = true;
    if (specId != 0 && specId != specId_) {
        specId_ = specId;
        dirty_ = true;
        confirmReset_ = false;
    }
    focusSpell_ = spellId;
    scrollToCursor_ = spellId != 0;
    if (spellId != 0) {
        // The spell's own tab: casts unless it was only ever an aura
        tab_ = Tab::Casts;
        search_[0] = '\0';  // an old search could hide it
        dirty_ = true;
    }
    replay::ReplayLayout::instance().focusNextPanel();
}

void UISpellsSheet::resetForNewFight() {
    rows_.clear();
    builtFor_ = nullptr;
    specId_ = 0;  // render() takes one of the new fight's
    dirty_ = true;
    cursor_ = -1;
}

uint8_t UISpellsSheet::defaultOf(const Row& row) const {
    switch (tab_) {
        case Tab::Casts: return spell_places::castDefault(specId_, row.spellId);
        case Tab::Buffs: return spell_places::auraDefault(specId_, row.spellId);
        default: return spell_places::defaultDebuffPlaces(row.source);
    }
}

void UISpellsSheet::rebuild(const Inputs& in) {
    dirty_ = false;
    builtFor_ = in.casts;
    builtSearch_ = search_;
    rows_.clear();
    cursor_ = -1;
    const pull_roster::Roster& roster = pull_roster::rosterFor(in.casts, in.colours, in.names);
    if (specId_ == 0 && !roster.players.empty()) specId_ = roster.players.front().specId;
    std::vector<const pull_roster::Player*> players;
    for (const pull_roster::Player& player : roster.players) {
        if (player.specId == specId_) players.push_back(&player);
    }

    // Casts, buffs and debuffs of the spec's players, and who cast each
    std::map<uint32_t, Row> casts;
    std::map<uint32_t, Row> buffs;
    std::map<uint32_t, Row> debuffs;
    auto& cache = spell_places::PlacesCache::instance();
    cache.setPull(in.casts);
    const auto addCaster = [](Row& row, const std::string& name) {
        if (row.casters.find(name) != std::string::npos) return;
        if (!row.casters.empty()) row.casters += ", ";
        row.casters += name;
    };
    const auto& encounter = CurrentEncounter::instance();
    for (const pull_roster::Player* player : players) {
        for (const auto& [spellId, count] : cache.castsBy(player->guid)) {
            Row& row = casts[spellId];
            row.spellId = spellId;
            row.count += count;
            addCaster(row, player->name);
        }
        if (!in.auras) continue;
        const auto& all = in.auras->getAllTargetAuras();
        const auto it = all.find(player->guid);
        if (it == all.end()) continue;
        for (const AuraInstance& aura : it->second) {
            if (aura.spell_id <= 1) continue;
            const bool buff = aura.aura_type == AuraType::BUFF;
            Row& row = (buff ? buffs : debuffs)[aura.spell_id];
            if (row.spellId == 0 && !buff) {
                // Who put it on them decides its default
                if (aura.source_guid.starts_with("Player-")) {
                    row.source = DebuffSource::Player;
                } else if (encounter.isBossNpc(MobWeightSettings::npcIdFromGuid(aura.source_guid))) {
                    row.source = DebuffSource::Boss;
                    if (in.colours) row.sourceName = std::string(in.colours->getActorName(aura.source_guid));
                }
            }
            row.spellId = aura.spell_id;
            ++row.count;
        }
    }
    // Spells the user changed but nobody cast this pull, so they can be put back
    if (const auto* changes = spell_places::SpellPlaces::instance().overridesFor(specId_)) {
        for (const auto& [spellId, change] : *changes) {
            const uint8_t any = change.on | change.off;
            if ((any & spell_places::kCastPlaces) && !casts.count(spellId)) casts[spellId].spellId = spellId;
            if ((any & (bit(Place::RaidFrames) | bit(Place::Nameplates) | bit(Place::Buffs))) && !buffs.count(spellId) &&
                !debuffs.count(spellId)) {
                buffs[spellId].spellId = spellId;
            }
        }
    }
    counts_[0] = static_cast<int>(casts.size());
    counts_[1] = static_cast<int>(buffs.size());
    counts_[2] = static_cast<int>(debuffs.size());

    const std::map<uint32_t, Row>& source = tab_ == Tab::Casts ? casts : tab_ == Tab::Buffs ? buffs : debuffs;
    const std::string needle = awlui::format::lower(awlui::format::trimmed(search_));
    for (const auto& [spellId, row] : source) {
        Row placed = row;
        if (tab_ == Tab::Casts) placed.group = castGroupOf(spell_places::castRoleOf(specId_, spellId));
        else if (tab_ == Tab::Buffs) placed.group = auraGroupOf(spell_places::auraRoleOf(specId_, spellId));
        else placed.group = row.source == DebuffSource::Boss ? 0 : row.source == DebuffSource::Trash ? 1 : 2;
        if (!needle.empty()) {
            const char* name = SPELL_NAME(spellId);
            const std::string lowered = awlui::format::lower(name ? name : "");
            if (lowered.find(needle) == std::string::npos && std::to_string(spellId).find(needle) == std::string::npos) {
                continue;
            }
        }
        rows_.push_back(std::move(placed));
    }
    std::stable_sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) {
        if (a.group != b.group) return a.group < b.group;
        if (a.count != b.count) return a.count > b.count;
        return a.spellId < b.spellId;
    });
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].spellId == focusSpell_) cursor_ = static_cast<int>(i);
    }
}

void UISpellsSheet::drawRoleMenu(const Row& row, const char* menuId) {
    if (!awlui::BeginMenuPopup(menuId, awlui::MenuAlign::Left)) return;
    auto& store = benchmark::ClassificationStore::instance();
    const char* name = SPELL_NAME(row.spellId);
    const std::string spellName = name && name[0] ? name : std::to_string(row.spellId);
    const std::string specName = parser::getSpecName(specId_);
    if (tab_ == Tab::Casts) {
        const auto* spec = store.find(specId_);
        const auto* spell = spec ? spec->findSpell(row.spellId) : nullptr;
        const CastRole current = spell ? spell->role : CastRole::Unclassified;
        const CastRole suggested = spell ? spell->suggestedRole : CastRole::Unclassified;
        const auto choices = [&](const CastChoice* list, int count) {
            for (int i = 0; i < count; ++i) {
                std::string figure = list[i].tabKey ? L(list[i].tabKey) : "";
                if (list[i].role == suggested) {
                    figure = figure.empty() ? std::string(L("spells.suggested"))
                                            : std::string(L("spells.suggested")) + " \xC2\xB7 " + figure;
                }
                if (awlui::MenuRadio(L(benchmark_ui::castRoleKey(list[i].role)), current == list[i].role,
                                     figure.empty() ? nullptr : figure.c_str())) {
                    store.ruleSpell(specId_, specName, row.spellId, spellName, list[i].role);
                }
            }
        };
        awlui::MenuCaption(L("common.cooldowns"));
        choices(kCooldownChoices, 5);
        awlui::MenuSeparator();
        awlui::MenuCaption(L("common.rotation"));
        choices(kRotationChoices, 4);
        awlui::MenuSeparator();
        choices(kHiddenChoices, 2);
        awlui::MenuSeparator();
        awlui::MenuItemSpec back;
        back.label = L("spells.put_back");
        back.figure = L(benchmark_ui::castRoleKey(suggested));
        back.enabled = spell && spell->confirmed && spell->role != suggested;
        if (awlui::MenuItem(back)) store.useSuggestion(specId_, row.spellId);
    } else {
        const auto* spec = store.find(specId_);
        const auto* aura = spec ? spec->findAura(row.spellId) : nullptr;
        const AuraRole current = aura ? aura->role : AuraRole::Unclassified;
        for (AuraRole role : kAuraChoices) {
            if (awlui::MenuRadio(L(benchmark_ui::auraRoleKey(role)), current == role)) {
                if (!spec) store.getOrCreate(specId_, specName);
                if (aura) store.confirmAura(specId_, row.spellId, role);
                else store.ruleUnlistedAura(specId_, row.spellId, role);
            }
        }
    }
    awlui::EndMenuPopup();
}

UISpellsSheet::ColumnWidths UISpellsSheet::columnWidths(Tab tab, float s) {
    ColumnWidths w;
    const bool debuffs = tab == Tab::Debuffs;
    w.source = std::max(awlui::CellSourceWidth(L("spells.source_yours"),
                                               L(debuffs ? "common.use_the_default" : "common.use_the_role")),
                        awlui::CellSourceWidth(L(debuffs ? "mobweight.source_default" : "spells.source_roles"), nullptr));
    // Each place as wide as its own label: one long word must not widen all three
    for (int i = 0; i < 3; ++i) {
        const char* label = L(placeKey(kTabPlaces[static_cast<int>(tab)][i]));
        w.places[i] = std::max(64.0f * s, awlui::TextWidth(TextRole::Caption, label) + 12.0f * s);
    }
    if (tab == Tab::Casts) {
        for (CastRole role : {CastRole::MajorCooldown, CastRole::MinorCooldown, CastRole::Trinket, CastRole::Defensive,
                              CastRole::Utility, CastRole::Filler, CastRole::ResourceSpender, CastRole::ProcConsumer,
                              CastRole::Cantrip, CastRole::Melee, CastRole::Ignored, CastRole::Unclassified}) {
            w.role = std::max(w.role, awlui::TextWidth(TextRole::Body, L(benchmark_ui::castRoleKey(role))));
        }
    } else if (tab == Tab::Buffs) {
        for (AuraRole role : kAuraChoices) {
            w.role = std::max(w.role, awlui::TextWidth(TextRole::Body, L(benchmark_ui::auraRoleKey(role))));
        }
        w.role = std::max(w.role, awlui::TextWidth(TextRole::Body, L(benchmark_ui::auraRoleKey(AuraRole::Unclassified))));
    } else {
        w.role = 150.0f * s;
    }
    // The label, the menu button's padding and chevron
    w.role = std::min(w.role + 36.0f * s, 200.0f * s);
    w.casts = std::max(44.0f * s, awlui::TextWidth(TextRole::Caption, L("common.casts")) + 12.0f * s);
    return w;
}

float UISpellsSheet::sheetWidthFor(Tab tab) {
    const float s = awlui::Scale();
    const ColumnWidths w = columnWidths(tab, s);
    const float columns = w.source + w.places[0] + w.places[1] + w.places[2] + w.role + w.casts;
    // The columns, the gaps between them and the window's own padding
    return columns / s + kSourcePad + kSourceGap + kRoleGap + kCastsGap + kNameX + kNameRoom + 24.0f;
}

void UISpellsSheet::render(const Inputs& in) {
    if (!visible_) {
        wasVisible_ = false;
        return;
    }
    if (!wasVisible_ || in.casts != builtFor_ || builtSearch_ != search_) dirty_ = true;
    wasVisible_ = true;
    if (dirty_) rebuild(in);

    replay::ReplayLayout::SheetSpec sheet;
    sheet.key = "spells";
    sheet.title = L("common.spells");
    // Wider in a language whose words need it, the same on every tab
    sheet.preferredWidth = 660.0f;
    for (Tab tab : {Tab::Casts, Tab::Buffs, Tab::Debuffs}) {
        sheet.preferredWidth = std::max(sheet.preferredWidth, sheetWidthFor(tab));
    }
    sheet.minWidth = 560.0f;
    sheet.open = &visible_;
    auto& layout = replay::ReplayLayout::instance();
    const awlui::ToolWindowFrame frame = layout.beginSheet(sheet);
    if (!frame.shown) {
        layout.endSheet();
        return;
    }
    const float s = awlui::Scale();
    const float width = frame.max.x - frame.min.x;
    const bool narrow = awlui::DisplaySize().x / s < 1200.0f;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::MoveTo(frame.min);
    auto& places = spell_places::SpellPlaces::instance();

    // The head: the spec, its players, and Use roles for all
    const pull_roster::Roster& roster = pull_roster::rosterFor(in.casts, in.colours, in.names);
    const std::string specName = specId_ ? pull_roster::specLabel(specId_) : std::string();
    const float headTop = awlui::Cursor().y;
    const float headH = 28.0f * s;
    const char* useAll = L("spells.use_roles_all");
    const auto* changes = places.overridesFor(specId_);
    const int changed = changes ? static_cast<int>(changes->size()) : 0;
    const float useAllW = awlui::ButtonWidth(useAll, awlui::ButtonSize::Sm, false, false, awlui::ButtonVariant::Link);
    const float specMax = std::min(260.0f * s, width - useAllW - 24.0f * s);
    awlui::MoveTo(ImVec2(frame.min.x, headTop + (headH - T::ControlHeight * s) * 0.5f));
    awlui::MenuButton("##spec", specName.empty() ? "-" : specName.c_str(), TextRole::Label, specMax);
    if (pendingMenu_ == 1) {
        awlui::OpenMenu("##spec");
        pendingMenu_ = 0;
    }
    if (awlui::BeginMenuPopup("##spec", awlui::MenuAlign::Left)) {
        const char* captions[] = {L("common.tanks"), L("common.healers"), L("common.damage")};
        int lastRole = -1;
        std::vector<uint16_t> seen;
        for (const pull_roster::Player& player : roster.players) {
            if (std::find(seen.begin(), seen.end(), player.specId) != seen.end()) continue;
            seen.push_back(player.specId);
            if (static_cast<int>(player.role) != lastRole) {
                lastRole = static_cast<int>(player.role);
                awlui::MenuCaption(captions[lastRole]);
            }
            int count = 0;
            for (const pull_roster::Player& other : roster.players) count += other.specId == player.specId ? 1 : 0;
            const std::string label = pull_roster::specLabel(player.specId);
            const std::string figure = std::to_string(count);
            if (awlui::MenuRadio(label.c_str(), player.specId == specId_, figure.c_str())) {
                specId_ = player.specId;
                dirty_ = true;
                confirmReset_ = false;
            }
        }
        awlui::EndMenuPopup();
    }
    std::string who;
    for (const pull_roster::Player& player : roster.players) {
        if (player.specId != specId_) continue;
        if (!who.empty()) who += ", ";
        who += player.name;
    }
    const float whoX = frame.min.x + awlui::MenuButtonWidth(specName.c_str(), TextRole::Label, specMax) + 12.0f * s;
    const float whoRoom = frame.max.x - useAllW - 16.0f * s - whoX;
    if (whoRoom > 20.0f * s) {
        awlui::TextAt(ImVec2(whoX, headTop + (headH - awlui::LineHeight(TextRole::Body)) * 0.5f), TextRole::Body,
                      who.c_str(), whoRoom, T::TextMuted);
        if (awlui::MouseIn(ImVec2(whoX, headTop), ImVec2(whoX + whoRoom, headTop + headH)) &&
            awlui::TextWidth(TextRole::Body, who.c_str()) > whoRoom) {
            awlui::ShowTooltip(who.c_str());
        }
    }
    awlui::MoveTo(ImVec2(frame.max.x - useAllW, headTop + (headH - 22.0f * s) * 0.5f));
    awlui::BeginDisabled(changed == 0);
    if (awlui::Button(useAll, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) confirmReset_ = true;
    awlui::EndDisabled();
    if (changed == 0) awlui::ItemTooltip(L("spells.nothing_yours"));
    awlui::MoveTo(ImVec2(frame.min.x, headTop + headH + 6.0f * s));

    // The tabs and the search, or the question in their place
    if (confirmReset_ && changed > 0) {
        const std::string question = LF("spells.reset_confirm_fmt", specName.c_str(), changed);
        const float h = awlui::InlineConfirmHeight(question.c_str(), useAll, L("spells.keep"), width);
        const awlui::ConfirmResult answer =
            awlui::InlineConfirm("##use_roles", question.c_str(), useAll, L("spells.keep"), width, h);
        if (answer == awlui::ConfirmResult::Confirmed) {
            places.useRolesForAll(specId_);
            places.saveToSettings();
            confirmReset_ = false;
        } else if (answer == awlui::ConfirmResult::Cancelled) {
            confirmReset_ = false;
        }
    } else {
        confirmReset_ = false;
        const float tabsTop = awlui::Cursor().y;
        const float searchW = (narrow ? 130.0f : 170.0f) * s;
        awlui::MoveTo(ImVec2(frame.max.x - searchW, tabsTop));
        awlui::SearchField("##spell_search", search_, sizeof(search_), L("spells.search"), searchW);
        if (awlui::ChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) awlui::FocusLastItem();
        awlui::MoveTo(ImVec2(frame.min.x, tabsTop));
        const char* labels[3] = {L("common.casts"), L("common.buffs"), L("common.debuffs")};
        const std::string countText[3] = {std::to_string(counts_[0]), std::to_string(counts_[1]),
                                          std::to_string(counts_[2])};
        const char* countPtrs[3] = {countText[0].c_str(), countText[1].c_str(), countText[2].c_str()};
        int tab = static_cast<int>(tab_);
        if (awlui::CountTabs("##spell_tabs", labels, countPtrs, 3, &tab, nullptr, width - searchW - 12.0f * s)) {
            tab_ = static_cast<Tab>(tab);
            dirty_ = true;
        }
    }
    awlui::Reserve(ImVec2(width, 4.0f * s));

    // Columns, from the right: the source tag, three places, the role, casts
    const Place* tabPlaces = kTabPlaces[static_cast<int>(tab_)];
    const char* yours = L("spells.source_yours");
    const char* fromRoles = tab_ == Tab::Debuffs ? L("mobweight.source_default") : L("spells.source_roles");
    const char* useRole = tab_ == Tab::Debuffs ? L("common.use_the_default") : L("common.use_the_role");
    const ColumnWidths cols = columnWidths(tab_, s);
    const float sourceR = width - kSourcePad * s;
    float placeCentre[3] = {};
    float placesLeft = sourceR - cols.source - kSourceGap * s;
    for (int i = 2; i >= 0; --i) {
        placesLeft -= cols.places[i];
        placeCentre[i] = placesLeft + cols.places[i] * 0.5f;
    }
    // On a screen too small for the width it asked for, the role is cut
    // before the spell's name is
    const float roleRoom = placesLeft - (kRoleGap + kCastsGap + kNameX + kNameRoom) * s - cols.casts;
    const float roleW = std::min(cols.role, std::max(roleRoom, 90.0f * s));
    const float roleX = placesLeft - roleW - kRoleGap * s;
    const float castsR = roleX - kCastsGap * s;
    const float nameX = kNameX * s;
    const float nameRight = castsR - cols.casts;

    const awlui::ColumnLabel columns[] = {
        {L("common.spell"), nameX, false},
        {L("common.casts"), castsR, true},
        {L("common.role"), roleX, false},
    };
    const float labelsTop = awlui::Cursor().y;
    awlui::ColumnLabels(columns, 3, width, 22.0f * s);
    for (int i = 0; i < 3; ++i) {
        const char* label = L(placeKey(tabPlaces[i]));
        const float w = awlui::TextWidth(TextRole::Caption, label);
        const ImVec2 at(frame.min.x + placeCentre[i] - w * 0.5f, labelsTop + (22.0f * s - awlui::LineHeight(TextRole::Caption)) * 0.5f);
        awlui::TextAt(at, TextRole::Caption, label, 0.0f, T::TextMuted);
        if (awlui::MouseIn(at, ImVec2(at.x + w, at.y + awlui::LineHeight(TextRole::Caption)))) {
            awlui::ShowTooltip(L(placeTipKey(tabPlaces[i])));
        }
    }

    // The rows, under their groups
    const float footH = 26.0f * s;
    const float listTop = awlui::Cursor().y;
    awlui::BeginArea("##spell_rows", ImVec2(width, std::max(frame.max.y - listTop - footH, 1.0f)));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    if (rows_.empty()) {
        const ImVec2 min = awlui::Cursor();
        const ImVec2 max(min.x + width, min.y + 120.0f * s);
        if (search_[0]) {
            const std::string note = LF("spells.no_match_fmt", search_);
            if (awlui::EmptyNote("##spells_empty", note.c_str(), nullptr, L("spells.clear_search"), min, max)) {
                search_[0] = '\0';
                dirty_ = true;
            }
        } else {
            awlui::EmptyNote("##spells_empty", L("spells.nothing_here"), nullptr, nullptr, min, max);
        }
    }
    const char* const* groupKeys = tab_ == Tab::Casts ? kCastGroups : tab_ == Tab::Buffs ? kBuffGroups : kDebuffGroups;
    int lastGroup = -1;
    const uint8_t mask = tabMask(tab_);
    for (size_t i = 0; i < rows_.size(); ++i) {
        const Row& row = rows_[i];
        if (row.group != lastGroup) {
            lastGroup = row.group;
            int inGroup = 0;
            for (const Row& other : rows_) inGroup += other.group == row.group ? 1 : 0;
            awlui::Reserve(ImVec2(width, 4.0f * s));
            awlui::SectionCaption(L(groupKeys[row.group]), std::to_string(inGroup).c_str(), T::TextMuted, width);
        }
        awlui::PushId(static_cast<int>(row.spellId));
        const bool cursor = static_cast<int>(i) == cursor_;
        const awlui::RowState line = awlui::BeginRow("##spell", width, kSpellRowHeight * s, cursor);
        if (cursor && scrollToCursor_) {
            awlui::ScrollToCursor(0.4f);
            scrollToCursor_ = false;
        }
        if (line.clicked) cursor_ = static_cast<int>(i);
        const char* name = SPELL_NAME(row.spellId);
        const std::string spellName = name && name[0] ? name : std::to_string(row.spellId);
        awlui::CellIcon(line, 2.0f * s, in.icons && line.visible ? in.icons->getSpellIcon(row.spellId) : ImTextureID{}, 20.0f * s);
        awlui::CellText(line, nameX, nameRight - nameX, TextRole::Body, spellName.c_str());
        if (line.hovered && awlui::MouseIn(line.min, ImVec2(line.min.x + nameRight, line.max.y))) {
            std::string tip = spellName + "\n" + std::to_string(row.spellId);
            if (row.count > 0 && !row.casters.empty()) tip += "\n" + LF("spells.casts_tip_fmt", row.count, row.casters.c_str());
            awlui::ShowTooltip(tip.c_str());
        }
        if (row.count > 0) awlui::CellFigure(line, castsR, std::to_string(row.count).c_str(), T::TextSecondary);

        // The role: a menu, or for a debuff where it came from
        const uint8_t byRole = defaultOf(row);
        if (tab_ == Tab::Debuffs) {
            const std::string from = row.source == DebuffSource::Boss && !row.sourceName.empty()
                                         ? LF("spells.from_unit_fmt", row.sourceName.c_str())
                                         : std::string(L(row.source == DebuffSource::Player ? "spells.from_player"
                                                                                             : "common.from_trash"));
            awlui::CellText(line, roleX, roleW, TextRole::Body, from.c_str(), T::TextMuted);
        } else {
            std::string roleLabel;
            bool ruledAway = false;
            if (tab_ == Tab::Casts) {
                const CastRole role = spell_places::castRoleOf(specId_, row.spellId);
                roleLabel = L(benchmark_ui::castRoleKey(role));
                const auto* spec = benchmark::ClassificationStore::instance().find(specId_);
                const auto* spell = spec ? spec->findSpell(row.spellId) : nullptr;
                ruledAway = spell && spell->confirmed && spell->role != spell->suggestedRole;
            } else {
                roleLabel = L(benchmark_ui::auraRoleKey(spell_places::auraRoleOf(specId_, row.spellId)));
            }
            awlui::MoveTo(ImVec2(line.min.x + roleX, line.min.y + (kSpellRowHeight * s - T::ControlHeight * s) * 0.5f));
            awlui::MenuButton("##role", roleLabel.c_str(), ruledAway ? TextRole::Label : TextRole::Body, roleW);
            if (pendingMenu_ == 2) {
                awlui::OpenMenu("##role");
                pendingMenu_ = 0;
            }
            if (ruledAway) {
                const ImVec2 end = awlui::LastItemMax();
                awlui::FillRect(ImVec2(end.x + 3.0f * s, (line.min.y + line.max.y) * 0.5f - 2.5f * s),
                                ImVec2(end.x + 8.0f * s, (line.min.y + line.max.y) * 0.5f + 2.5f * s),
                                T::TextSecondary, 2.5f * s);
            }
            drawRoleMenu(row, "##role");
        }

        // The places
        const uint8_t shown = places.places(specId_, row.spellId, byRole);
        for (int p = 0; p < 3; ++p) {
            const Place place = tabPlaces[p];
            const bool on = (shown & bit(place)) != 0;
            bool enabled = true;
            const char* tip = nullptr;
            if (place == Place::RaidCds && !on &&
                spell_places::groupOf(spell_places::castRoleOf(specId_, row.spellId)) == spell_places::RaidCdGroup::None) {
                enabled = false;
                tip = L("spells.raidcds_disabled");
            }
            awlui::PushId(p);
            if (awlui::CellCheck(line, "##place", placeCentre[p], on, tip, enabled)) {
                places.setPlace(specId_, row.spellId, place, !on, byRole);
                places.saveToSettings();
                cursor_ = static_cast<int>(i);
            }
            awlui::PopId();
        }
        const bool mine = places.isYours(specId_, row.spellId, byRole, mask);
        if (awlui::CellSource(line, sourceR, mine ? yours : fromRoles, mine, useRole)) {
            places.useRole(specId_, row.spellId, mask);
            places.saveToSettings();
        }
        awlui::EndRow();
        awlui::PopId();
    }
    awlui::PopSpacing();
    awlui::EndArea();

    // Up and Down move the cursor row; Esc clears the search, then closes
    if (awlui::WindowFocused() && awlui::KeysFree() && !rows_.empty()) {
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) {
            cursor_ = std::min(cursor_ + 1, static_cast<int>(rows_.size()) - 1);
            scrollToCursor_ = true;
        }
        if (awlui::KeyPressed(ImGuiKey_UpArrow)) {
            cursor_ = std::max(cursor_ - 1, 0);
            scrollToCursor_ = true;
        }
    }
    if (awlui::WindowFocused() && awlui::KeyPressed(ImGuiKey_Escape) && !awlui::AnyMenuOpen()) {
        if (search_[0]) {
            search_[0] = '\0';
            dirty_ = true;
        } else {
            visible_ = false;
        }
    }

    awlui::TextAt(ImVec2(frame.min.x, frame.max.y - footH + (footH - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                  TextRole::Caption, L(tab_ == Tab::Debuffs ? "spells.footer_debuffs" : "spells.footer"), width,
                  T::TextMuted);
    awlui::PopSpacing();
    layout.endSheet();
}

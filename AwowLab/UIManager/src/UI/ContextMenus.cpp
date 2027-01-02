#include "UI/ContextMenus.h"
#include "UI/Panels/Combat/BreakdownRoles.h"
#include "UI/SpellContextMenu.h"
#include "UI/SpellGroupSettings.h"
#include "UI/SpellLinkOpener.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Core/PhaseSettings.h"

#include <cstdio>
#include <cstdlib>
#include <utility>

namespace ui {

namespace {

UnitMenuHooks gUnitMenuHooks;
SpellMenuHooks gSpellMenuHooks;

using benchmark::CastRole;

// The roles a spell's Role submenu offers, in the order the review lists them
struct SpellRoleChoice {
    CastRole role;
    const char* key;
};
constexpr SpellRoleChoice kSpellRoleChoices[] = {
    {CastRole::Filler, "classify.role.filler"},
    {CastRole::ProcConsumer, "classify.role.proc"},
    {CastRole::ResourceSpender, "classify.role.spender"},
    {CastRole::MajorCooldown, "classify.role.major"},
    {CastRole::MinorCooldown, "classify.role.minor"},
    {CastRole::Defensive, "classify.role.defensive"},
    {CastRole::Utility, "common.utility"},
    {CastRole::Trinket, "classify.role.trinket"},
    {CastRole::Cantrip, "classify.role.cantrip"},
};

const char* spellRoleKey(CastRole role) {
    for (const SpellRoleChoice& choice : kSpellRoleChoices) {
        if (choice.role == role) return choice.key;
    }
    if (role == CastRole::Melee) return "common.auto_attack";
    if (role == CastRole::Ignored) return "classify.role.ignored";
    return "common.not_classified";
}

}  // namespace

std::string menuTime(int32_t ms) {
    const bool negative = ms < 0;
    const int32_t a = std::abs(ms);
    char text[24];
    std::snprintf(text, sizeof(text), "%s%d:%02d.%d", negative ? "-" : "", a / 60000, (a / 1000) % 60, (a / 100) % 10);
    return text;
}

void setUnitMenuHooks(UnitMenuHooks hooks) {
    gUnitMenuHooks = std::move(hooks);
}

void setSpellMenuHooks(SpellMenuHooks hooks) {
    gSpellMenuHooks = std::move(hooks);
}

UnitAction drawUnitMenu(const UnitMenuSubject& subject) {
    // Asked when the menu opens, not every frame it stays open
    static UnitFacts facts;
    static std::string factsGuid;
    if (awlui::JustOpened() || factsGuid != subject.guid) {
        facts = gUnitMenuHooks.facts ? gUnitMenuHooks.facts(subject.guid) : UnitFacts{};
        factsGuid = subject.guid;
    }
    UnitAction picked = UnitAction::None;

    // The subject: a player in their class colour with their spec, an enemy
    // with "Boss" when it is one
    const ImVec4 nameColour = awlui::theme::ClassTextColour(subject.colour);
    awlui::MenuSubjectSpec caption;
    caption.name = subject.name.c_str();
    caption.colour = subject.isPlayer ? &nameColour : nullptr;
    caption.figure = subject.isPlayer ? (subject.spec.empty() ? nullptr : subject.spec.c_str())
                                      : (subject.isBoss ? L("ctx.boss") : nullptr);
    awlui::MenuSubject(caption);

    const char* loading = facts.loading ? L("common.loading") : nullptr;
    if (subject.canBreakdown) {
        awlui::MenuItemSpec item;
        item.label = L("ctx.open_breakdown");
        item.shortcut = "Enter";
        item.enabled = !facts.loading;
        item.reason = loading;
        if (awlui::MenuItem(item)) picked = UnitAction::Breakdown;
    }
    if (facts.inScene) {
        awlui::MenuItemSpec select;
        select.label = L("ctx.select");
        select.checked = facts.selected;
        if (awlui::MenuItem(select)) picked = UnitAction::Select;

        awlui::MenuItemSpec follow;
        follow.label = L("ctx.follow");
        follow.shortcut = "R";
        if (awlui::MenuItem(follow)) picked = UnitAction::Follow;

        if (subject.isPlayer) {
            const std::string deathTime = facts.deathMs >= 0 ? menuTime(facts.deathMs) : std::string();
            const std::string deathTip = LF("ctx.reason.no_death_tip", subject.name.c_str());
            awlui::MenuItemSpec death;
            death.label = L("ctx.watch_death");
            death.figure = facts.deathMs >= 0 ? deathTime.c_str() : nullptr;
            death.enabled = facts.deathMs >= 0 && !facts.loading;
            death.reason = facts.loading ? loading : L("ctx.reason.no_death");
            death.tooltip = death.enabled || facts.loading ? nullptr : deathTip.c_str();
            if (awlui::MenuItem(death)) picked = UnitAction::WatchDeath;

            const std::string label = LF("ctx.play_along_fmt", subject.name.c_str());
            const std::string spec = subject.spec.empty() ? subject.name : subject.spec;
            const std::string playTip = LF("ctx.reason.no_spell_list_tip", spec.c_str());
            awlui::MenuItemSpec play;
            play.label = label.c_str();
            play.enabled = facts.playAlongReady && !facts.loading;
            play.reason = facts.loading ? loading : L("ctx.reason.no_spell_list");
            play.tooltip = play.enabled || facts.loading ? nullptr : playTip.c_str();
            if (awlui::MenuItem(play)) picked = UnitAction::PlayAlong;
        }
    }
    if (subject.copyLine && awlui::MenuItem(L("ctx.copy_line"))) picked = UnitAction::CopyLine;

    const bool addToMap = facts.inScene && gUnitMenuHooks.addToMap;
    const bool look = facts.inScene && gUnitMenuHooks.shapeAndColour;
    if (addToMap || look) awlui::MenuSeparator();
    if (addToMap) {
        if (awlui::BeginSubMenu(L("ctx.add_to_map"), true, nullptr)) {
            gUnitMenuHooks.addToMap(subject.guid, subject.name);
            awlui::EndSubMenu();
        }
    }
    if (look && awlui::MenuItem(L("settings.hub.appearance"))) picked = UnitAction::Appearance;
    return picked;
}

SpellAction drawSpellMenu(const SpellMenuSubject& subject) {
    SpellAction picked = SpellAction::None;
    const uint32_t spellId = subject.spellId;
    char idText[16];
    std::snprintf(idText, sizeof(idText), "%u", spellId);
    awlui::MenuSubjectSpec caption;
    caption.name = subject.name.c_str();
    caption.figure = subject.melee ? nullptr : idText;
    caption.figureMono = true;
    awlui::MenuSubject(caption);

    if (!subject.melee) {
        // The overlay has no browser link; the row stays so the menu reads the same
        awlui::MenuItemSpec wowhead;
        wowhead.label = L("context_menu.open_wowhead");
        wowhead.shortcut = "Ctrl+click";
        wowhead.enabled = static_cast<bool>(spellLinkOpener());
        wowhead.reason = L("ctx.reason.offline");
        if (awlui::MenuItem(wowhead)) {
            spellLinkOpener()(spellId);
            picked = SpellAction::Wowhead;
        }
    }

    const bool replay = gSpellMenuHooks.replay;
    if (subject.hostile) {
        // A boss spell: phases, the timeline, the map
        const uint32_t encounterId = SpellContextMenu::getCurrentEncounterId();
        if (encounterId != 0 && !subject.melee) {
            const bool trigger = PhaseSettings::instance().hasRule(encounterId, spellId);
            awlui::MenuItemSpec phase;
            phase.label = L("context_menu.set_phase_trigger");
            phase.checked = trigger;
            if (awlui::MenuItem(phase)) {
                SpellContextMenu::requestPhaseToggle(spellId, !trigger);
                picked = SpellAction::Phase;
            }
        }
        if (replay && !subject.melee) {
            awlui::MenuItemSpec hide;
            hide.label = L("ctx.hide_on_timeline");
            hide.tooltip = L("ctx.hide_on_timeline_back_tip");
            if (awlui::MenuItem(hide)) {
                SpellContextMenu::requestHideOnTimeline(spellId);
                picked = SpellAction::HideOnTimeline;
            }
            if (gSpellMenuHooks.drawOnMap) {
                awlui::MenuSeparator();
                if (awlui::BeginSubMenu(L("ctx.draw_on_map"), true, nullptr)) {
                    gSpellMenuHooks.drawOnMap(subject);
                    awlui::EndSubMenu();
                }
            }
        }
        return picked;
    }

    // A player's spell: its role, and whether the meter counts it
    BreakdownRoles* roles = gSpellMenuHooks.roles;
    uint16_t specId = subject.specId;
    if (specId == 0 && gSpellMenuHooks.specOf && !subject.casterGuid.empty()) {
        specId = gSpellMenuHooks.specOf(subject.casterGuid);
    }
    const uint32_t roleSpell = subject.roleSpellId != 0 ? subject.roleSpellId : spellId;
    BreakdownRoles::Role role;
    const bool hasRole = roles && specId != 0 && !subject.pet && !subject.melee;
    if (hasRole) {
        role = roles->roleOf(specId, roleSpell);
        if (awlui::BeginSubMenu(L("common.role"), true, L(spellRoleKey(role.role)))) {
            const std::string from = LF("breakdown.role_from_fmt", L(spellRoleKey(role.suggested)));
            awlui::MenuCaption(from.c_str());
            for (const SpellRoleChoice& choice : kSpellRoleChoices) {
                if (awlui::MenuRadio(L(choice.key), role.role == choice.role)) {
                    roles->setRole(specId, roleSpell, subject.name, choice.role);
                    picked = SpellAction::Role;
                }
            }
            awlui::MenuSeparator();
            if (awlui::MenuItem(L("common.use_the_role"), nullptr, role.ruled)) {
                roles->useSuggested(specId, roleSpell);
                picked = SpellAction::Role;
            }
            awlui::EndSubMenu();
        }
    }

    if (replay && !subject.melee && !subject.pet && specId != 0) {
        if (awlui::MenuItem(L("spells.where_this"))) {
            SpellContextMenu::NavigationRequest request;
            request.target = SpellContextMenu::NavigationRequest::Target::SpellSettings;
            request.spellId = roleSpell;
            request.actorGuid = subject.casterGuid;
            SpellContextMenu::requestNavigation(request);
            picked = SpellAction::Places;
        }
    }

    if (!subject.melee) {
        // Read when the menu opens, not every frame it stays open
        static spell_grouping::SpellGroupSettings leaveOut;
        if (awlui::JustOpened()) leaveOut.loadFromSettings();
        awlui::MenuItemSpec item;
        item.label = L("breakdown.leave_out");
        item.checked = leaveOut.isSpellBlacklisted(spellId);
        if (awlui::MenuItem(item)) {
            if (item.checked) leaveOut.unblacklistSpell(spellId);
            else leaveOut.blacklistSpell(spellId);
            leaveOut.saveToSettings();
            picked = SpellAction::LeaveOut;
        }
    }
    return picked;
}

}  // namespace ui

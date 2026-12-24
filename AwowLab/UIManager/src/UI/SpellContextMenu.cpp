#include "UI/SpellContextMenu.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"

namespace {
constexpr const char* kSpellMenuId = "###awl.spellmenu";
}

ui::SpellMenuSubject SpellContextMenu::s_subject;

SpellContextMenu::NavigationRequest SpellContextMenu::s_pendingNavigation;
uint32_t SpellContextMenu::s_pendingHideSpellId = 0;

uint32_t SpellContextMenu::s_currentEncounterId = 0;
SpellContextMenu::PhaseRequest SpellContextMenu::s_pendingPhaseRequest;
bool SpellContextMenu::s_hasPendingPhaseRequest = false;

void SpellContextMenu::open(uint32_t spellId, const std::string& spellName, int32_t timestamp_ms, bool isHostile,
                            const std::vector<int32_t>& groupedTimestamps, std::string_view actorGuid, bool upward) {
    s_subject = ui::SpellMenuSubject{};
    s_subject.spellId = spellId;
    s_subject.name = spellName;
    s_subject.hostile = isHostile;
    s_subject.casterGuid = std::string(actorGuid);
    s_subject.atMs = timestamp_ms;
    s_subject.groupedTimestamps = groupedTimestamps;
    awlui::OpenContextMenu(kSpellMenuId, awlui::MousePos(), upward);
}

bool SpellContextMenu::isHeld(uint32_t spellId, int32_t timestamp_ms) {
    return awlui::ContextMenuHeld(kSpellMenuId) && s_subject.spellId == spellId && s_subject.atMs == timestamp_ms;
}

bool SpellContextMenu::isPopupOpen() {
    return awlui::ContextMenuHeld(kSpellMenuId);
}

bool SpellContextMenu::checkAndShow(uint32_t spellId, const std::string& spellName,
                                     int32_t timestamp_ms, bool isHostile,
                                     const std::vector<int32_t>& groupedTimestamps,
                                     std::string_view actorGuid) {
    const ImVec2 min = awlui::LastItemMin();
    const ImVec2 max = awlui::LastItemMax();
    if (isHeld(spellId, timestamp_ms)) awlui::HeldOutline(min, max);
    if (!awlui::ContextMenuOnItem()) return false;
    open(spellId, spellName, timestamp_ms, isHostile, groupedTimestamps, actorGuid, false);
    return true;
}

bool SpellContextMenu::checkAndShowRect(uint32_t spellId, const std::string& spellName,
                                         int32_t timestamp_ms, bool isHostile,
                                         ImVec2 min, ImVec2 max,
                                         const std::vector<int32_t>& groupedTimestamps,
                                         std::string_view actorGuid, bool upward) {
    if (isHeld(spellId, timestamp_ms)) awlui::HeldOutline(min, max);
    if (!awlui::ContextMenuOnRect(min, max)) return false;
    open(spellId, spellName, timestamp_ms, isHostile, groupedTimestamps, actorGuid, upward);
    return true;
}

void SpellContextMenu::renderPopup() {
    if (!awlui::BeginContextMenu(kSpellMenuId)) return;
    ui::drawSpellMenu(s_subject);
    awlui::EndContextMenu();
}

SpellContextMenu::NavigationRequest SpellContextMenu::consumePendingNavigation() {
    NavigationRequest request = s_pendingNavigation;
    s_pendingNavigation = NavigationRequest{};
    return request;
}

bool SpellContextMenu::hasPendingPhaseRequest() {
    return s_hasPendingPhaseRequest;
}

SpellContextMenu::PhaseRequest SpellContextMenu::consumePhaseRequest() {
    s_hasPendingPhaseRequest = false;
    PhaseRequest request = s_pendingPhaseRequest;
    s_pendingPhaseRequest = PhaseRequest{};
    return request;
}

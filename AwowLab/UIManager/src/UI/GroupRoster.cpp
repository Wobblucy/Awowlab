#include "UI/GroupRoster.h"
#include "UI/ActorAppearanceSettings.h"
#include "Parser/SpecializationColors.h"
#include "Core/FightIndex.h"
#include <imgui.h>
#include <algorithm>
#include <utility>

uint32_t classColour(const std::string& className) {
    size_t count = 0;
    const uint16_t* specs = parser::allSpecIds(count);
    for (size_t i = 0; i < count; ++i) {
        if (parser::wclClassName(specs[i]) == className) {
            const parser::ClassColor c = parser::getColorFromSpecId(specs[i]);
            return IM_COL32(c.r, c.g, c.b, 255);
        }
    }
    const parser::ClassColor grey = parser::ClassColors::Unknown;
    return IM_COL32(grey.r, grey.g, grey.b, 255);
}

uint32_t specColour(uint16_t specId) {
    const parser::ClassColor c = parser::getColorFromSpecId(specId);
    return IM_COL32(c.r, c.g, c.b, 255);
}

std::string specClassName(uint16_t specId) {
    return parser::wclClassName(specId);
}

Roster buildRoster(const std::vector<IndexedPlayer>& players) {
    std::array<std::vector<std::pair<std::string, uint32_t>>, static_cast<size_t>(RosterColumn::Count)> columns;
    for (const IndexedPlayer& player : players) {
        RosterColumn column = RosterColumn::MultiSpec;
        switch (ActorAppearanceSettings::getRoleFromSpecId(player.specId)) {
            case ActorRole::Tank:      column = RosterColumn::Tank; break;
            case ActorRole::Healer:    column = RosterColumn::Healer; break;
            case ActorRole::MeleeDPS:  column = RosterColumn::Melee; break;
            case ActorRole::RangedDPS: column = RosterColumn::Ranged; break;
            case ActorRole::Unknown:   break;
        }
        columns[static_cast<size_t>(column)].emplace_back(player.className, classColour(player.className));
    }
    Roster roster;
    for (size_t i = 0; i < columns.size(); ++i) {
        std::stable_sort(columns[i].begin(), columns[i].end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [className, colour] : columns[i]) roster[i].push_back(colour);
    }
    return roster;
}

GroupLines groupLines(const std::vector<IndexedPlayer>& players, int* multiSpec) {
    Roster roster = buildRoster(players);
    if (multiSpec) *multiSpec = static_cast<int>(roster[static_cast<size_t>(RosterColumn::MultiSpec)].size());
    GroupLines lines;
    for (size_t i = 0; i < lines.size(); ++i) lines[i] = std::move(roster[i]);
    for (uint32_t colour : roster[static_cast<size_t>(RosterColumn::MultiSpec)]) {
        auto& melee = lines[static_cast<size_t>(RosterColumn::Melee)];
        auto& ranged = lines[static_cast<size_t>(RosterColumn::Ranged)];
        (melee.size() < ranged.size() ? melee : ranged).push_back(colour);
    }
    return lines;
}

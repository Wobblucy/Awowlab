#include "Core/SeasonEncounters.h"
#include "Models/SeasonZones.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

std::filesystem::path seasonZonesFile() {
    std::error_code error;
    const std::filesystem::path fetched = seasonZonesPath();
    if (std::filesystem::exists(fetched, error) && std::filesystem::file_size(fetched, error) > 0 && !error) {
        return fetched;
    }
    return shippedSeasonZonesPath();
}

namespace {

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

SeasonFights readGameSeason(const std::filesystem::path& path) {
    SeasonFights season;
    rapidjson::Document doc;
    doc.Parse(readText(path).c_str());
    if (doc.HasParseError() || !doc.IsObject()) return season;
    const auto entries = [&doc](const char* key, auto&& each) {
        const auto list = doc.FindMember(key);
        if (list == doc.MemberEnd() || !list->value.IsArray()) return;
        for (const auto& entry : list->value.GetArray()) {
            if (!entry.IsObject() || !entry.HasMember("name") || !entry["name"].IsString()) continue;
            each(entry);
        }
    };
    entries("raidBosses", [&season](const rapidjson::Value& boss) {
        season.names.insert(boss["name"].GetString());
        if (boss.HasMember("id") && boss["id"].IsUint()) season.bossIds.insert(boss["id"].GetUint());
    });
    entries("dungeons", [&season](const rapidjson::Value& dungeon) {
        season.names.insert(dungeon["name"].GetString());
        const auto modes = dungeon.FindMember("challengeModes");
        if (modes == dungeon.MemberEnd() || !modes->value.IsArray()) return;
        for (const auto& mode : modes->value.GetArray()) {
            if (mode.IsUint()) season.challengeModes.insert(mode.GetUint());
        }
    });
    return season;
}

}  // namespace

SeasonFights currentSeasonFights(const std::filesystem::path& zonesFile, const std::filesystem::path& seasonFile) {
    SeasonFights live;
    const std::string json = readText(zonesFile);
    for (const warcraftlogs::ZoneKind kind : {warcraftlogs::ZoneKind::Raid, warcraftlogs::ZoneKind::Dungeon}) {
        for (const warcraftlogs::SeasonZone& zone : warcraftlogs::parseSeasonZones(json, kind)) {
            for (const warcraftlogs::SeasonEncounter& encounter : zone.encounters) {
                live.names.insert(encounter.name);
                if (kind == warcraftlogs::ZoneKind::Raid) live.bossIds.insert(static_cast<uint32_t>(encounter.id));
            }
        }
    }

    SeasonFights game = readGameSeason(seasonFile);
    const std::vector<int32_t> bosses(game.bossIds.begin(), game.bossIds.end());
    const bool open = std::any_of(game.bossIds.begin(), game.bossIds.end(),
                                  [&live](uint32_t id) { return live.bossIds.count(id) > 0; });
    if (!open && warcraftlogs::listsAnyEncounter(json, bosses)) return live;   // listed, and over
    live.names.merge(game.names);
    live.bossIds.merge(game.bossIds);
    live.challengeModes.merge(game.challengeModes);
    return live;
}

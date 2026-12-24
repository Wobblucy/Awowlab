#include "UI/BossTimerSettings.h"
#include <rapidjson/document.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/error/en.h>
#include "Core/ErrorLogger.h"

#include <algorithm>
#include <vector>

// Version 3: casts shown by npc and spell, as differences from bosses on
// and trash off
std::string BossTimerSettings::serializeToJson() const {
    rapidjson::Document doc;
    doc.SetObject();
    auto& alloc = doc.GetAllocator();

    doc.AddMember("version", 3, alloc);
    doc.AddMember("enabled", enabled, alloc);
    doc.AddMember("showDeaths", showDeaths, alloc);
    doc.AddMember("showPhases", showPhases, alloc);
    doc.AddMember("groupingWindowMs", groupingWindowMs, alloc);
    doc.AddMember("nextWithinSeconds", nextWithinSeconds, alloc);

    std::vector<std::pair<uint64_t, bool>> choices(casts.choices().begin(), casts.choices().end());
    std::sort(choices.begin(), choices.end());
    rapidjson::Value list(rapidjson::kArrayType);
    for (const auto& [key, shown] : choices) {
        rapidjson::Value entry(rapidjson::kObjectType);
        entry.AddMember("npc", static_cast<uint32_t>(key >> 32), alloc);
        entry.AddMember("spell", static_cast<uint32_t>(key & 0xFFFFFFFFu), alloc);
        entry.AddMember("shown", shown, alloc);
        list.PushBack(entry, alloc);
    }
    doc.AddMember("castChoices", list, alloc);

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    doc.Accept(writer);
    return buffer.GetString();
}

BossTimerSettings BossTimerSettings::deserializeFromJson(const std::string& json) {
    BossTimerSettings settings;
    if (json.empty()) return settings;

    rapidjson::Document doc;
    doc.Parse(json.c_str());
    if (doc.HasParseError() || !doc.IsObject()) {
        AWOW_LOG_INFO("SETTINGS", std::string("Boss timer settings JSON parse error: ") +
                                      rapidjson::GetParseError_En(doc.GetParseError()));
        return settings;
    }

    if (doc.HasMember("enabled") && doc["enabled"].IsBool()) settings.enabled = doc["enabled"].GetBool();
    if (doc.HasMember("showDeaths") && doc["showDeaths"].IsBool()) settings.showDeaths = doc["showDeaths"].GetBool();
    if (doc.HasMember("showPhases") && doc["showPhases"].IsBool()) settings.showPhases = doc["showPhases"].GetBool();
    if (doc.HasMember("groupingWindowMs") && doc["groupingWindowMs"].IsUint()) {
        settings.groupingWindowMs = doc["groupingWindowMs"].GetUint();
    }
    // The lookahead was the Upcoming boss casts panel's before version 3
    const char* within = doc.HasMember("nextWithinSeconds") ? "nextWithinSeconds" : "upcomingWindowSeconds";
    if (doc.HasMember(within) && doc[within].IsNumber()) settings.nextWithinSeconds = doc[within].GetFloat();

    if (doc.HasMember("castChoices") && doc["castChoices"].IsArray()) {
        for (const auto& entry : doc["castChoices"].GetArray()) {
            if (!entry.IsObject()) continue;
            if (!entry.HasMember("npc") || !entry["npc"].IsUint()) continue;
            if (!entry.HasMember("spell") || !entry["spell"].IsUint()) continue;
            if (!entry.HasMember("shown") || !entry["shown"].IsBool()) continue;
            if (entry["spell"].GetUint() <= 1) continue;
            settings.casts.setChoice(BossCastFilter::keyOf(entry["npc"].GetUint(), entry["spell"].GetUint()),
                                     entry["shown"].GetBool());
        }
    }
    return settings;
}

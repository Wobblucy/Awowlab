#include "ExportableSettingsAdapters.h"
#include "UI/ActorAppearanceSettings.h"
#include "UI/SpellPlaces.h"
#include "UI/SpellGroupSettings.h"
#include "UI/NameplateSettings.h"
#include "UI/FacingIndicatorSettings.h"
#include "UI/BossTimerSettings.h"
#include "UI/Panels/Frames/UIRaidFramePanel.h"
#include "UI/UISettings.h"
#include "Core/UnifiedSettings.h"
#include "Core/MobWeightSettings.h"

#include <cmath>

// ActorAppearanceExporter
rapidjson::Value ActorAppearanceExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->serializeToString();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

bool ActorAppearanceExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    const bool result = settings_->deserializeFromString(json["data"].GetString());
    if (result) settings_->saveToFile();
    return result;
}

int ActorAppearanceExporter::differencesFromDefault() const {
    return roleDefaultsDifferences(settings_->getRoleDefaults()) + settings_->classColourCount() +
           settings_->olderChangeCount() + static_cast<int>(settings_->getAllGuidOverrides().size()) +
           static_cast<int>(settings_->getAllNameGroupOverrides().size());
}

// SpellAssignmentExporter: where spells show. An export from before the
// places store reads the same way, through its carry-over.
rapidjson::Value SpellAssignmentExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = spell_places::SpellPlaces::instance().toJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

bool SpellAssignmentExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    auto& places = spell_places::SpellPlaces::instance();
    bool result = places.fromJson(json["data"].GetString());
    if (result) places.saveToSettings();
    return result;
}

int SpellAssignmentExporter::differencesFromDefault() const {
    return spell_places::SpellPlaces::instance().changeCount();
}

// MobWeightsExporter
rapidjson::Value MobWeightsExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = MobWeightSettings::instance().toJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

bool MobWeightsExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    auto& weights = MobWeightSettings::instance();
    weights.fromJson(json["data"].GetString());
    auto& cache = SettingsCache::instance();
    cache.get().mobWeightSettingsJson = weights.toJson();
    cache.markDirty();
    return true;
}

int MobWeightsExporter::differencesFromDefault() const {
    int count = 0;
    for (const auto& [npcId, weight] : MobWeightSettings::instance().weights) {
        count += std::fabs(weight - 1.0f) > 0.001f ? 1 : 0;
    }
    return count;
}

// SpellGroupExporter
rapidjson::Value SpellGroupExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->serializeToJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

bool SpellGroupExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    bool result = settings_->deserializeFromJson(json["data"].GetString());
    if (result) settings_->saveToSettings();
    return result;
}

// NameplateSettingsExporter
rapidjson::Value NameplateSettingsExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->toJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

int NameplateSettingsExporter::differencesFromDefault() const {
    return nameplateDifferences(*settings_);
}

bool NameplateSettingsExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    settings_->fromJson(json["data"].GetString());
    auto& cache = SettingsCache::instance();
    cache.get().nameplateSettingsJson = settings_->toJson();
    cache.markDirty();
    return true;
}

// FacingIndicatorExporter
rapidjson::Value FacingIndicatorExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->toJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

int FacingIndicatorExporter::differencesFromDefault() const {
    return facingDifferences(*settings_);
}

bool FacingIndicatorExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    settings_->fromJson(json["data"].GetString());
    auto& cache = SettingsCache::instance();
    cache.get().facingIndicatorSettingsJson = settings_->toJson();
    cache.markDirty();
    return true;
}

// BossTimerExporter
rapidjson::Value BossTimerExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->serializeToJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    // How boss abilities show on the map and in the Encounter Preview
    const auto& saved = SettingsCache::instance().get();
    obj.AddMember("noteIcons", saved.noteIcons, alloc);
    obj.AddMember("advancedSpellDetails", saved.advancedSpellDetails, alloc);
    return obj;
}

int BossTimerExporter::differencesFromDefault() const {
    const BossTimerSettings fresh;
    int count = static_cast<int>(settings_->casts.choices().size());
    count += settings_->enabled != fresh.enabled ? 1 : 0;
    count += settings_->showDeaths != fresh.showDeaths ? 1 : 0;
    count += settings_->showPhases != fresh.showPhases ? 1 : 0;
    const auto& saved = SettingsCache::instance().get();
    count += saved.noteIcons ? 0 : 1;
    count += saved.advancedSpellDetails ? 1 : 0;
    return count;
}

bool BossTimerExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    *settings_ = BossTimerSettings::deserializeFromJson(json["data"].GetString());
    auto& cache = SettingsCache::instance();
    cache.get().bossTimerSettingsJson = settings_->serializeToJson();
    // A backup from before these were there leaves them alone
    if (json.HasMember("noteIcons") && json["noteIcons"].IsBool()) cache.get().noteIcons = json["noteIcons"].GetBool();
    if (json.HasMember("advancedSpellDetails") && json["advancedSpellDetails"].IsBool()) {
        cache.get().advancedSpellDetails = json["advancedSpellDetails"].GetBool();
    }
    cache.markDirty();
    return true;
}

// RaidFrameConfigExporter
rapidjson::Value RaidFrameConfigExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->toJson();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

bool RaidFrameConfigExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    settings_->fromJson(json["data"].GetString());
    auto& cache = SettingsCache::instance();
    cache.get().raidFrameConfigJson = settings_->toJson();
    cache.markDirty();
    return true;
}

// UILayoutExporter
rapidjson::Value UILayoutExporter::exportToJson(rapidjson::Document::AllocatorType& alloc) const {
    rapidjson::Value obj(rapidjson::kObjectType);
    std::string data = settings_->serializeToString();
    rapidjson::Value dataVal;
    dataVal.SetString(data.c_str(), static_cast<rapidjson::SizeType>(data.length()), alloc);
    obj.AddMember("data", dataVal, alloc);
    return obj;
}

bool UILayoutExporter::importFromJson(const rapidjson::Value& json) {
    if (!json.HasMember("data") || !json["data"].IsString()) return false;
    bool result = settings_->deserializeFromString(json["data"].GetString());
    if (result) settings_->saveToFile();
    return result;
}

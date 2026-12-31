#include "UnifiedSettings.h"
#include "ErrorLogger.h"
#include "DefaultDefensives.h"
#include "Core/Utils/OldCodePage.h"

#include <rapidjson/document.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/error/en.h>

#include <cstdio>
#include <fstream>
#include <cstring>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace {

// Whether game version a ("12.1") comes before b ("12.2"), by number, so
// 12.9 comes before 12.10. Text that isn't a version counts as older.
bool isOlderGameVersion(const std::string& a, const std::string& b) {
    int aMajor = 0, aMinor = 0, bMajor = 0, bMinor = 0;
    if (std::sscanf(b.c_str(), "%d.%d", &bMajor, &bMinor) != 2) return false;
    if (std::sscanf(a.c_str(), "%d.%d", &aMajor, &aMinor) != 2) return true;
    return std::pair(aMajor, aMinor) < std::pair(bMajor, bMinor);
}

}  // namespace

std::filesystem::path UnifiedSettings::getFilePath() {
    return std::filesystem::path(FILENAME);
}

bool UnifiedSettings::exists() {
    return std::filesystem::exists(getFilePath());
}

std::string UnifiedSettings::serializeToJson(const AllSettings& settings) {
    rapidjson::Document doc;
    doc.SetObject();
    auto& alloc = doc.GetAllocator();

    // Window settings
    doc.AddMember("windowWidth", settings.windowWidth, alloc);
    doc.AddMember("windowHeight", settings.windowHeight, alloc);
    doc.AddMember("windowMaximized", settings.windowMaximized, alloc);

    // UI scaling
    doc.AddMember("fontScale", settings.fontScale, alloc);

    // Locale
    doc.AddMember("locale", rapidjson::Value(settings.locale.c_str(), alloc), alloc);
    doc.AddMember("recentFilters", rapidjson::Value(settings.recentFilters.c_str(), alloc), alloc);
    doc.AddMember("toolsFolder", rapidjson::Value(settings.toolsFolder.c_str(), alloc), alloc);
    doc.AddMember("gameFolder", rapidjson::Value(settings.gameFolder.c_str(), alloc), alloc);
    doc.AddMember("spellNamesDeclined", rapidjson::Value(settings.spellNamesDeclined.c_str(), alloc), alloc);
    doc.AddMember("wclAskBeforeSpending", settings.wclAskBeforeSpending, alloc);
    doc.AddMember("lookForUpdates", settings.lookForUpdates, alloc);
    doc.AddMember("updateNoticeClosed", rapidjson::Value(settings.updateNoticeClosed.c_str(), alloc), alloc);
    doc.AddMember("replayLayoutFree", settings.replayLayoutFree, alloc);
    doc.AddMember("baselineLast", rapidjson::Value(settings.baselineLast.c_str(), alloc), alloc);

    // UI Layout (stored as nested JSON string)
    doc.AddMember("uiLayoutJson", rapidjson::Value(settings.uiLayoutJson.c_str(), alloc), alloc);

    // Actor appearance (stored as nested JSON string)
    doc.AddMember("actorAppearanceJson", rapidjson::Value(settings.actorAppearanceJson.c_str(), alloc), alloc);

    // Spell grouping (stored as nested JSON string)
    doc.AddMember("spellGroupsJson", rapidjson::Value(settings.spellGroupsJson.c_str(), alloc), alloc);

    // The old spell display settings, until they are carried over
    if (!settings.spellAssignmentJson.empty()) {
        doc.AddMember("spellAssignmentJson", rapidjson::Value(settings.spellAssignmentJson.c_str(), alloc), alloc);
    }
    doc.AddMember("spellPlacesJson", rapidjson::Value(settings.spellPlacesJson.c_str(), alloc), alloc);

    // Spell data version
    doc.AddMember("spellDataVersion", rapidjson::Value(settings.spellDataVersion.c_str(), alloc), alloc);

    // Nameplate settings (stored as nested JSON string)
    doc.AddMember("nameplateSettingsJson", rapidjson::Value(settings.nameplateSettingsJson.c_str(), alloc), alloc);

    // Raid frame config (stored as nested JSON string)
    doc.AddMember("raidFrameConfigJson", rapidjson::Value(settings.raidFrameConfigJson.c_str(), alloc), alloc);

    // Boss timer settings (stored as nested JSON string)
    doc.AddMember("bossTimerSettingsJson", rapidjson::Value(settings.bossTimerSettingsJson.c_str(), alloc), alloc);

    // Facing indicator settings (stored as nested JSON string)
    doc.AddMember("facingIndicatorSettingsJson", rapidjson::Value(settings.facingIndicatorSettingsJson.c_str(), alloc), alloc);

    // Mob damage weighting (stored as nested JSON string)
    doc.AddMember("mobWeightSettingsJson", rapidjson::Value(settings.mobWeightSettingsJson.c_str(), alloc), alloc);

    // Boss phase rules (stored as nested JSON string)
    doc.AddMember("phaseSettingsJson", rapidjson::Value(settings.phaseSettingsJson.c_str(), alloc), alloc);

    // Meter bar coloring
    doc.AddMember("meterClassColors", settings.meterClassColors, alloc);
    doc.AddMember("meterShowRealms", settings.meterShowRealms, alloc);
    doc.AddMember("noteIcons", settings.noteIcons, alloc);
    doc.AddMember("advancedSpellDetails", settings.advancedSpellDetails, alloc);
    doc.AddMember("meterBreakdownsOpened", settings.meterBreakdownsOpened, alloc);
    doc.AddMember("plannerNames", settings.plannerNames, alloc);

    // Custom model rotations
    doc.AddMember("customModelRotationsJson", rapidjson::Value(settings.customModelRotationsJson.c_str(), alloc), alloc);

    // Overlay logs folder
    doc.AddMember("overlayLogsFolder", rapidjson::Value(settings.overlayLogsFolder.c_str(), alloc), alloc);
    doc.AddMember("overlayX", settings.overlayX, alloc);
    doc.AddMember("overlayY", settings.overlayY, alloc);
    doc.AddMember("overlayWidth", settings.overlayWidth, alloc);
    doc.AddMember("overlayHeight", settings.overlayHeight, alloc);

    // Tracked defensive spell ids (death-recap "did they press a defensive")
    {
        rapidjson::Value arr(rapidjson::kArrayType);
        for (uint32_t id : settings.trackedDefensiveSpellIds) {
            arr.PushBack(id, alloc);
        }
        doc.AddMember("trackedDefensiveSpellIds", arr, alloc);
    }

    // Entries this build doesn't handle itself - written back verbatim so
    // nothing another build stored here gets lost
    for (const auto& [name, jsonText] : settings.extraValues) {
        rapidjson::Document valueDoc(&alloc);
        if (valueDoc.Parse(jsonText.c_str()).HasParseError()) {
            continue;  // malformed entry - drop rather than corrupt the file
        }
        doc.AddMember(rapidjson::Value(name.c_str(), alloc),
                      rapidjson::Value(valueDoc, alloc), alloc);
    }

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    doc.Accept(writer);

    return buffer.GetString();
}

bool UnifiedSettings::deserializeFromJson(const std::string& json, AllSettings& settings) {
    rapidjson::Document doc;
    doc.Parse(json.c_str());

    if (doc.HasParseError()) {
        AWOW_LOG_WARNING("CONFIG", std::string("Settings file corrupted, using defaults: ") + rapidjson::GetParseError_En(doc.GetParseError()));
        return false;
    }

    if (!doc.IsObject()) {
        return false;
    }

    // Window settings
    if (doc.HasMember("windowWidth") && doc["windowWidth"].IsInt()) {
        settings.windowWidth = doc["windowWidth"].GetInt();
    }
    if (doc.HasMember("windowHeight") && doc["windowHeight"].IsInt()) {
        settings.windowHeight = doc["windowHeight"].GetInt();
    }
    if (doc.HasMember("windowMaximized") && doc["windowMaximized"].IsBool()) {
        settings.windowMaximized = doc["windowMaximized"].GetBool();
    }

    // UI scaling
    if (doc.HasMember("fontScale") && doc["fontScale"].IsFloat()) {
        settings.fontScale = doc["fontScale"].GetFloat();
        settings.fontScaleSaved = true;
        if (settings.fontScale < 0.5f) settings.fontScale = 0.5f;
        if (settings.fontScale > 2.0f) settings.fontScale = 2.0f;
    }

    // Locale
    if (doc.HasMember("locale") && doc["locale"].IsString()) {
        settings.locale = doc["locale"].GetString();
    }
    if (doc.HasMember("recentFilters") && doc["recentFilters"].IsString()) {
        settings.recentFilters = doc["recentFilters"].GetString();
    }
    if (doc.HasMember("replayLayoutFree") && doc["replayLayoutFree"].IsBool()) {
        settings.replayLayoutFree = doc["replayLayoutFree"].GetBool();
    }
    if (doc.HasMember("wclAskBeforeSpending") && doc["wclAskBeforeSpending"].IsBool()) {
        settings.wclAskBeforeSpending = doc["wclAskBeforeSpending"].GetBool();
    }
    if (doc.HasMember("lookForUpdates") && doc["lookForUpdates"].IsBool()) {
        settings.lookForUpdates = doc["lookForUpdates"].GetBool();
    }
    if (doc.HasMember("updateNoticeClosed") && doc["updateNoticeClosed"].IsString()) {
        settings.updateNoticeClosed = doc["updateNoticeClosed"].GetString();
    }
    if (doc.HasMember("gameFolder") && doc["gameFolder"].IsString()) {
        settings.gameFolder = doc["gameFolder"].GetString();
    }
    if (doc.HasMember("spellNamesDeclined") && doc["spellNamesDeclined"].IsString()) {
        settings.spellNamesDeclined = doc["spellNamesDeclined"].GetString();
    }
    if (doc.HasMember("toolsFolder") && doc["toolsFolder"].IsString()) {
        settings.toolsFolder = doc["toolsFolder"].GetString();
    }
    if (doc.HasMember("baselineLast") && doc["baselineLast"].IsString()) {
        settings.baselineLast = doc["baselineLast"].GetString();
    }

    // UI Layout
    if (doc.HasMember("uiLayoutJson") && doc["uiLayoutJson"].IsString()) {
        settings.uiLayoutJson = doc["uiLayoutJson"].GetString();
    }

    // Actor appearance
    if (doc.HasMember("actorAppearanceJson") && doc["actorAppearanceJson"].IsString()) {
        settings.actorAppearanceJson = doc["actorAppearanceJson"].GetString();
    }

    // Spell grouping
    if (doc.HasMember("spellGroupsJson") && doc["spellGroupsJson"].IsString()) {
        settings.spellGroupsJson = doc["spellGroupsJson"].GetString();
    }

    // Spell assignment
    if (doc.HasMember("spellAssignmentJson") && doc["spellAssignmentJson"].IsString()) {
        settings.spellAssignmentJson = doc["spellAssignmentJson"].GetString();
    }
    if (doc.HasMember("spellPlacesJson") && doc["spellPlacesJson"].IsString()) {
        settings.spellPlacesJson = doc["spellPlacesJson"].GetString();
    }

    // Spell data version
    if (doc.HasMember("spellDataVersion") && doc["spellDataVersion"].IsString()) {
        // Every save writes this, and nothing in the app changes it, so an older
        // version here is only the default of the build that saved it. Keeping
        // it would leave an updated install on the last patch's data.
        std::string saved = doc["spellDataVersion"].GetString();
        const std::string current = AllSettings{}.spellDataVersion;
        settings.spellDataVersion = isOlderGameVersion(saved, current) ? current : std::move(saved);
    }

    // Nameplate settings
    if (doc.HasMember("nameplateSettingsJson") && doc["nameplateSettingsJson"].IsString()) {
        settings.nameplateSettingsJson = doc["nameplateSettingsJson"].GetString();
    }

    // Raid frame config
    if (doc.HasMember("raidFrameConfigJson") && doc["raidFrameConfigJson"].IsString()) {
        settings.raidFrameConfigJson = doc["raidFrameConfigJson"].GetString();
    }

    // Boss timer settings
    if (doc.HasMember("bossTimerSettingsJson") && doc["bossTimerSettingsJson"].IsString()) {
        settings.bossTimerSettingsJson = doc["bossTimerSettingsJson"].GetString();
    }

    // Facing indicator settings
    if (doc.HasMember("facingIndicatorSettingsJson") && doc["facingIndicatorSettingsJson"].IsString()) {
        settings.facingIndicatorSettingsJson = doc["facingIndicatorSettingsJson"].GetString();
    }

    // Mob damage weighting
    if (doc.HasMember("mobWeightSettingsJson") && doc["mobWeightSettingsJson"].IsString()) {
        settings.mobWeightSettingsJson = doc["mobWeightSettingsJson"].GetString();
    }

    // Boss phase rules
    if (doc.HasMember("phaseSettingsJson") && doc["phaseSettingsJson"].IsString()) {
        settings.phaseSettingsJson = doc["phaseSettingsJson"].GetString();
    }

    // Meter bar coloring
    if (doc.HasMember("meterClassColors") && doc["meterClassColors"].IsBool()) {
        settings.meterClassColors = doc["meterClassColors"].GetBool();
    }
    if (doc.HasMember("noteIcons") && doc["noteIcons"].IsBool()) settings.noteIcons = doc["noteIcons"].GetBool();
    if (doc.HasMember("advancedSpellDetails") && doc["advancedSpellDetails"].IsBool()) {
        settings.advancedSpellDetails = doc["advancedSpellDetails"].GetBool();
    }
    if (doc.HasMember("meterShowRealms") && doc["meterShowRealms"].IsBool()) {
        settings.meterShowRealms = doc["meterShowRealms"].GetBool();
    }
    if (doc.HasMember("meterBreakdownsOpened") && doc["meterBreakdownsOpened"].IsInt()) {
        settings.meterBreakdownsOpened = doc["meterBreakdownsOpened"].GetInt();
    }
    if (doc.HasMember("plannerNames") && doc["plannerNames"].IsInt()) settings.plannerNames = doc["plannerNames"].GetInt();

    // Custom model rotations
    if (doc.HasMember("customModelRotationsJson") && doc["customModelRotationsJson"].IsString()) {
        settings.customModelRotationsJson = doc["customModelRotationsJson"].GetString();
    }

    // Overlay logs folder
    if (doc.HasMember("overlayLogsFolder") && doc["overlayLogsFolder"].IsString()) {
        settings.overlayLogsFolder = awow::oldcodepage::toUtf8(doc["overlayLogsFolder"].GetString());
    }
    const auto readInt = [&doc](const char* name, int& value) {
        if (doc.HasMember(name) && doc[name].IsInt()) value = doc[name].GetInt();
    };
    readInt("overlayX", settings.overlayX);
    readInt("overlayY", settings.overlayY);
    readInt("overlayWidth", settings.overlayWidth);
    readInt("overlayHeight", settings.overlayHeight);

    if (doc.HasMember("trackedDefensiveSpellIds") && doc["trackedDefensiveSpellIds"].IsArray()) {
        settings.trackedDefensiveSpellIds.clear();
        for (const auto& v : doc["trackedDefensiveSpellIds"].GetArray()) {
            if (v.IsUint()) settings.trackedDefensiveSpellIds.push_back(v.GetUint());
        }
    }

    // Keep every entry the fields above didn't claim, as raw JSON. This
    // carries values from optional features (and future versions) through
    // a load/save cycle untouched.
    static const std::unordered_set<std::string_view> knownEntries = {
        "windowWidth", "windowHeight", "windowMaximized",
        "fontScale", "locale", "recentFilters", "toolsFolder", "gameFolder", "spellNamesDeclined", "baselineLast", "wclAskBeforeSpending",
        "lookForUpdates", "updateNoticeClosed", "replayLayoutFree",
        "uiLayoutJson", "actorAppearanceJson",
        "spellGroupsJson", "spellAssignmentJson", "spellPlacesJson", "spellDataVersion",
        "nameplateSettingsJson", "raidFrameConfigJson",
        "bossTimerSettingsJson", "facingIndicatorSettingsJson",
        "mobWeightSettingsJson", "phaseSettingsJson", "meterClassColors",
        "meterShowRealms", "meterBreakdownsOpened", "noteIcons", "advancedSpellDetails", "plannerNames",
        "customModelRotationsJson", "overlayLogsFolder",
        "overlayX", "overlayY", "overlayWidth", "overlayHeight",
        "trackedDefensiveSpellIds",
    };

    settings.extraValues.clear();
    for (auto it = doc.MemberBegin(); it != doc.MemberEnd(); ++it) {
        std::string_view name(it->name.GetString(), it->name.GetStringLength());
        if (knownEntries.contains(name)) {
            continue;
        }
        rapidjson::StringBuffer valueBuffer;
        rapidjson::Writer<rapidjson::StringBuffer> valueWriter(valueBuffer);
        it->value.Accept(valueWriter);
        settings.extraValues[std::string(name)] = valueBuffer.GetString();
    }

    return true;
}

bool UnifiedSettings::load(AllSettings& settings) {
    std::string json;
    if (!readJson(json)) return false;
    // deserializeFromJson logs why when it fails
    return deserializeFromJson(json, settings);
}

bool UnifiedSettings::readJson(std::string& json) {
    auto filePath = getFilePath();

    if (!std::filesystem::exists(filePath)) {
        return false;
    }

    std::ifstream file(filePath, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    std::vector<uint8_t> fileData((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
    file.close();

    // Minimum size: magic(4) + version(4) + iv(16) + length(4) + at least 16 bytes encrypted
    if (fileData.size() < 4 + 4 + IV_SIZE + 4 + 16) {
        AWOW_LOG_WARNING("CONFIG", "Settings file corrupted (too small), using defaults");
        return false;
    }

    size_t offset = 0;

    uint32_t magic;
    std::memcpy(&magic, fileData.data() + offset, 4);
    offset += 4;

    if (magic != MAGIC) {
        AWOW_LOG_WARNING("CONFIG", "Settings file corrupted (invalid header), using defaults");
        return false;
    }

    uint32_t version;
    std::memcpy(&version, fileData.data() + offset, 4);
    offset += 4;

    if (version != VERSION) {
        // An older or newer format: start from defaults without warning
        return false;
    }

    std::vector<uint8_t> iv(IV_SIZE);
    std::memcpy(iv.data(), fileData.data() + offset, IV_SIZE);
    offset += IV_SIZE;

    uint32_t encryptedLen;
    std::memcpy(&encryptedLen, fileData.data() + offset, 4);
    offset += 4;

    if (offset + encryptedLen > fileData.size()) {
        AWOW_LOG_WARNING("CONFIG", "Settings file corrupted (truncated), using defaults");
        return false;
    }

    std::vector<uint8_t> ciphertext(fileData.begin() + offset, fileData.begin() + offset + encryptedLen);

    std::vector<uint8_t> plaintext = decrypt(ciphertext, iv);
    if (plaintext.empty()) {
        AWOW_LOG_WARNING("CONFIG", "Settings decryption failed, using defaults");
        return false;
    }

    json.assign(plaintext.begin(), plaintext.end());
    return true;
}

std::string UnifiedSettings::mergeJson(const std::string& base, const std::string& mine, const std::string& disk,
                                       std::vector<std::string>* fromDisk) {
    rapidjson::Document baseDoc;
    rapidjson::Document mineDoc;
    rapidjson::Document diskDoc;
    baseDoc.Parse(base.c_str());
    mineDoc.Parse(mine.c_str());
    diskDoc.Parse(disk.c_str());
    if (mineDoc.HasParseError() || !mineDoc.IsObject()) return disk;
    if (diskDoc.HasParseError() || !diskDoc.IsObject()) return mine;
    const bool haveBase = !baseDoc.HasParseError() && baseDoc.IsObject();

    rapidjson::Document merged;
    merged.SetObject();
    auto& alloc = merged.GetAllocator();
    // Start from disk, so entries only the other program knows survive
    for (auto it = diskDoc.MemberBegin(); it != diskDoc.MemberEnd(); ++it) {
        merged.AddMember(rapidjson::Value(it->name, alloc), rapidjson::Value(it->value, alloc), alloc);
    }
    for (auto it = mineDoc.MemberBegin(); it != mineDoc.MemberEnd(); ++it) {
        const char* name = it->name.GetString();
        const bool changedHere = !haveBase || !baseDoc.HasMember(name) || !(baseDoc[name] == it->value);
        auto onDisk = merged.FindMember(name);
        if (onDisk == merged.MemberEnd()) {
            merged.AddMember(rapidjson::Value(it->name, alloc), rapidjson::Value(it->value, alloc), alloc);
        } else if (changedHere) {
            onDisk->value.CopyFrom(it->value, alloc);
        } else if (fromDisk && !(onDisk->value == it->value)) {
            fromDisk->emplace_back(name);
        }
    }

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    merged.Accept(writer);
    return buffer.GetString();
}

bool UnifiedSettings::save(const AllSettings& settings) {
    return writeJson(serializeToJson(settings));
}

bool UnifiedSettings::writeJson(const std::string& json) {
    auto filePath = getFilePath();
    auto parentDir = filePath.parent_path();

    if (!parentDir.empty() && !std::filesystem::exists(parentDir)) {
        std::filesystem::create_directories(parentDir);
    }

    std::vector<uint8_t> plaintext(json.begin(), json.end());

    std::vector<uint8_t> iv;
    std::vector<uint8_t> ciphertext = encrypt(plaintext, iv);

    if (ciphertext.empty()) {
        AWOW_LOG_ERROR("CONFIG", "Failed to encrypt settings - settings will not be saved");
        return false;
    }

    std::vector<uint8_t> fileData;
    fileData.reserve(4 + 4 + IV_SIZE + 4 + ciphertext.size());

    // Appends a trivially copyable value's bytes
    auto appendPOD = [&fileData](const auto& value) {
        const auto* ptr = reinterpret_cast<const uint8_t*>(&value);
        fileData.insert(fileData.end(), ptr, ptr + sizeof(value));
    };

    appendPOD(MAGIC);

    appendPOD(VERSION);

    fileData.insert(fileData.end(), iv.begin(), iv.end());

    uint32_t encryptedLen = static_cast<uint32_t>(ciphertext.size());
    appendPOD(encryptedLen);

    fileData.insert(fileData.end(), ciphertext.begin(), ciphertext.end());

    std::filesystem::path tempPath = filePath;
    tempPath += ".tmp";
    {
        std::ofstream file(tempPath, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            AWOW_LOG_ERROR("CONFIG", "Failed to save settings - check file permissions");
            return false;
        }
        file.write(reinterpret_cast<const char*>(fileData.data()), fileData.size());
        if (!file) {
            AWOW_LOG_ERROR("CONFIG", "Failed to write settings");
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tempPath.c_str(), filePath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        AWOW_LOG_ERROR("CONFIG", "Failed to replace the settings file");
        return false;
    }
#else
    std::error_code error;
    std::filesystem::rename(tempPath, filePath, error);
    if (error) {
        AWOW_LOG_ERROR("CONFIG", "Failed to replace the settings file: " + error.message());
        return false;
    }
#endif
    return true;
}

void UnifiedSettings::clear() {
    auto filePath = getFilePath();
    if (std::filesystem::exists(filePath)) {
        std::filesystem::remove(filePath);
    }
}

SettingsCache& SettingsCache::instance() {
    static SettingsCache instance;
    return instance;
}

SettingsCache::~SettingsCache() {
    flush();
}

void SettingsCache::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);

    if (initialized_) {
        return;
    }

    std::string json;
    bool loadedFromFile = UnifiedSettings::readJson(json) && UnifiedSettings::deserializeFromJson(json, settings_);
    if (loadedFromFile) {
        baseJson_ = json;
        fileTime_ = fileTime();
    }

    // First run only (no settings file existed): seed the tracked-defensives
    // list with a starter set. A returning user who deliberately cleared the
    // list has a file on disk, so this never re-populates behind their back.
    if (!loadedFromFile && settings_.trackedDefensiveSpellIds.empty()) {
        settings_.trackedDefensiveSpellIds = awow::defaultDefensiveSpellIds();
        dirty_ = true;
    }

    lastSaveTime_ = std::chrono::steady_clock::now();
    dirty_ = false;
    initialized_ = true;
}

#if AWOWLAB_UI_CAPTURE
void SettingsCache::initializeWithoutFile() {
    std::lock_guard<std::mutex> lock(mutex_);

    settings_ = UnifiedSettings::AllSettings{};
    settings_.trackedDefensiveSpellIds = awow::defaultDefensiveSpellIds();
    // Captures come out at 100% whatever this monitor's scale is
    settings_.fontScaleSaved = true;
    lastSaveTime_ = std::chrono::steady_clock::now();
    dirty_ = false;
    neverSave_ = true;
    initialized_ = true;
}
#endif

void SettingsCache::markDirty() {
    dirty_ = true;
}

void SettingsCache::tick() {
    if (!initialized_) {
        return;
    }

    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<double>(now - lastReloadCheck_).count() >= 1.0) {
        lastReloadCheck_ = now;
        reloadIfChanged();
    }
    if (!dirty_) {
        return;
    }

    double elapsed = std::chrono::duration<double>(now - lastSaveTime_).count();

    if (elapsed >= AUTO_SAVE_INTERVAL_SECONDS) {
        flush();
    }
}

void SettingsCache::flush() {
    if (!dirty_ || !initialized_) {
        return;
    }
#if AWOWLAB_UI_CAPTURE
    if (neverSave_) {
        return;
    }
#endif

    std::lock_guard<std::mutex> lock(mutex_);

    if (saveMerged()) {
        dirty_ = false;
        lastSaveTime_ = std::chrono::steady_clock::now();
    } else {
        AWOW_LOG_WARNING("SETTINGS", "Failed to auto-save settings");
    }
}

void SettingsCache::forceSave() {
    std::lock_guard<std::mutex> lock(mutex_);

    if (!initialized_) {
        return;
    }
#if AWOWLAB_UI_CAPTURE
    if (neverSave_) {
        return;
    }
#endif

    if (saveMerged()) {
        dirty_ = false;
        lastSaveTime_ = std::chrono::steady_clock::now();
    } else {
        AWOW_LOG_WARNING("SETTINGS", "Failed to force-save settings");
    }
}

namespace {

// Held around reading, merging and writing the file, so the app and the
// overlay never interleave a save
class FileLock {
public:
    FileLock() {
#ifdef _WIN32
        handle_ = CreateMutexW(nullptr, FALSE, L"Local\\AwowLabSettingsFile");
        if (handle_) held_ = WaitForSingleObject(handle_, 2000) != WAIT_TIMEOUT;
#endif
    }
    ~FileLock() {
#ifdef _WIN32
        if (handle_) {
            if (held_) ReleaseMutex(handle_);
            CloseHandle(handle_);
        }
#endif
    }
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

private:
#ifdef _WIN32
    HANDLE handle_ = nullptr;
    bool held_ = false;
#endif
};

}  // namespace

std::filesystem::file_time_type SettingsCache::fileTime() const {
    std::error_code error;
    const auto time = std::filesystem::last_write_time(UnifiedSettings::getFilePath(), error);
    return error ? std::filesystem::file_time_type{} : time;
}

bool SettingsCache::saveMerged() {
    FileLock fileLock;
    std::string disk;
    if (!UnifiedSettings::readJson(disk)) disk = "{}";
    std::vector<std::string> fromDisk;
    const std::string merged =
        UnifiedSettings::mergeJson(baseJson_, UnifiedSettings::serializeToJson(settings_), disk, &fromDisk);
    if (!UnifiedSettings::writeJson(merged)) return false;
    if (!fromDisk.empty()) {
        UnifiedSettings::AllSettings updated;
        if (UnifiedSettings::deserializeFromJson(merged, updated)) {
            settings_ = std::move(updated);
            outsideChanges_.insert(outsideChanges_.end(), fromDisk.begin(), fromDisk.end());
        }
    }
    baseJson_ = merged;
    fileTime_ = fileTime();
    return true;
}

void SettingsCache::reloadIfChanged() {
    if (!initialized_) return;
#if AWOWLAB_UI_CAPTURE
    if (neverSave_) return;
#endif
    if (fileTime() == fileTime_) return;

    std::lock_guard<std::mutex> lock(mutex_);
    FileLock fileLock;
    std::string disk;
    if (!UnifiedSettings::readJson(disk)) return;
    std::vector<std::string> fromDisk;
    const std::string merged =
        UnifiedSettings::mergeJson(baseJson_, UnifiedSettings::serializeToJson(settings_), disk, &fromDisk);
    if (!fromDisk.empty()) {
        UnifiedSettings::AllSettings updated;
        if (UnifiedSettings::deserializeFromJson(merged, updated)) {
            settings_ = std::move(updated);
            outsideChanges_.insert(outsideChanges_.end(), fromDisk.begin(), fromDisk.end());
        }
    }
    // What this program changed and hasn't saved stays dirty and is merged
    // in on its next save
    baseJson_ = disk;
    fileTime_ = fileTime();
}

std::vector<std::string> SettingsCache::takeOutsideChanges() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(outsideChanges_, {});
}

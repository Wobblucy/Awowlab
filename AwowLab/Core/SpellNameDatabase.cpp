#include "SpellNameDatabase.h"
#include "LocalizationManager.h"
#include "ErrorLogger.h"
#include <fstream>
#include <sstream>
#include <vector>
#include <charconv>
#include <filesystem>
#include <zlib.h>

SpellNameDatabase& SpellNameDatabase::instance() {
    static SpellNameDatabase instance;
    return instance;
}

void SpellNameDatabase::setDataDirectory(const std::string& dirPath) {
    dataDir_ = dirPath;
}

void SpellNameDatabase::setSpellNameLocale(Locale locale) {
    AWOW_LOG_INFO("SPELLDB", std::string("setSpellNameLocale called with ") + getLocaleCode(locale)
                  + ", current=" + getLocaleCode(currentLocale_));

    // A language without a names file shows the English names, so it is the
    // same as asking for English
    if (!dataDir_.empty() && locale != Locale::en_US && !hasLocaleFile(locale)) {
        AWOW_LOG_WARNING("SPELLDB", std::string("Locale file not found for ")
                  + getLocaleCode(locale) + ", falling back to en_US");
        locale = Locale::en_US;
    }

    if (currentLocale_ == locale) {
        AWOW_LOG_INFO("SPELLDB", "No locale change needed");
        return;
    }

    currentLocale_ = locale;
    clearCache();
    ++revision_;

    // Read the names asked for so far again in the new language, so what is
    // on screen changes language at once rather than at the next pull
    if (!requestedIds_.empty()) {
        const std::unordered_set<uint32_t> ids = requestedIds_;
        loadSpellIds(ids);
    }

    AWOW_LOG_INFO("SPELLDB", std::string("Switched to locale ") + getLocaleCode(locale));
}

std::filesystem::path SpellNameDatabase::playerFile(Locale locale) const {
    if (playerDir_.empty()) return {};
    return playerDir_ / (std::string("spell_names_") + getLocaleCode(locale) + ".csv.gz");
}

void SpellNameDatabase::localeFileChanged(Locale locale) {
    if (currentLocale_ == locale) currentLocale_ = Locale::en_US;   // so it counts as a change
    setSpellNameLocale(locale);
}

bool SpellNameDatabase::hasLocaleFile(Locale locale) const {
    if (dataDir_.empty()) {
        return false;
    }

    return std::filesystem::exists(localeDataPath(locale));
}

bool SpellNameDatabase::hasPlayerFile(Locale locale) const {
    std::error_code error;
    const auto own = playerFile(locale);
    return !own.empty() && std::filesystem::exists(own, error);
}

std::string SpellNameDatabase::localeDataPath(Locale locale) const {
    if (locale == Locale::en_US) return englishDataPath();
    if (hasPlayerFile(locale)) return playerFile(locale).string();
    return dataDir_ + "/spell_names_" + getLocaleCode(locale) + ".csv.gz";
}

void SpellNameDatabase::clearCache() {
    spellNames_.clear();
    unknownIds_.clear();
    fallbackCache_.clear();
}

std::string SpellNameDatabase::englishDataPath() const {
    return dataDir_.empty() ? std::string() : dataDir_ + "/spell_names.csv.gz";
}

std::string SpellNameDatabase::getEffectiveDataPath() const {
    if (dataDir_.empty()) {
        return "";
    }

    std::string path = localeDataPath(currentLocale_);
    if (!hasLocaleFile(currentLocale_)) {
        AWOW_LOG_INFO("SPELLDB", std::string("getEffectiveDataPath() locale file not found: ") + path
                  + ", falling back to English");
        path = dataDir_ + "/spell_names.csv.gz";
    } else {
        AWOW_LOG_INFO("SPELLDB", std::string("getEffectiveDataPath() using: ") + path);
    }

    return path;
}

const char* SpellNameDatabase::getLocaleCode(Locale locale) {
    switch (locale) {
        case Locale::en_US: return "en_US";
        case Locale::es_MX: return "es_MX";
        case Locale::pt_BR: return "pt_BR";
        case Locale::de_DE: return "de_DE";
        case Locale::fr_FR: return "fr_FR";
        case Locale::ru_RU: return "ru_RU";
        case Locale::ko_KR: return "ko_KR";
        case Locale::zh_TW: return "zh_TW";
        case Locale::zh_CN: return "zh_CN";
        default: return "en_US";
    }
}

size_t SpellNameDatabase::loadSpellIds(const std::unordered_set<uint32_t>& spellIds) {
    std::string effectivePath = getEffectiveDataPath();
    if (effectivePath.empty()) {
        return 0;
    }

    // Kept so a language change can read the same ids again
    requestedIds_.insert(spellIds.begin(), spellIds.end());

    std::unordered_set<uint32_t> neededIds;
    for (uint32_t id : spellIds) {
        if (!spellNames_.contains(id) && !unknownIds_.contains(id)) {
            neededIds.insert(id);
        }
    }

    if (neededIds.empty()) {
        return 0;
    }

    size_t newCount = loadFromFile(effectivePath, neededIds);

    // A spell the translated file has no name for shows its English name
    const std::string englishPath = englishDataPath();
    if (effectivePath != englishPath) {
        std::erase_if(neededIds, [this](uint32_t id) { return spellNames_.contains(id); });
        if (!neededIds.empty()) {
            newCount += loadFromFile(englishPath, neededIds);
        }
    }
    for (const uint32_t id : neededIds) {
        if (!spellNames_.contains(id)) unknownIds_.insert(id);
    }

    return newCount;
}

size_t SpellNameDatabase::loadFromFile(const std::string& path, const std::unordered_set<uint32_t>& ids) {
    std::string decompressed;
    if (!decompressGzip(path, decompressed)) {
        AWOW_LOG_WARNING("SPELLDB", std::string("Failed to decompress ") + path);
        return 0;
    }
    AWOW_LOG_INFO("SPELLDB", std::string("Decompressed ") + std::to_string(decompressed.size()) + " bytes from " + path);
    return parseCSVForIds(decompressed, ids);
}

bool SpellNameDatabase::decompressGzip(const std::string& filepath, std::string& output) const {
    gzFile file = gzopen(filepath.c_str(), "rb");
    if (!file) {
        return false;
    }

    constexpr size_t CHUNK_SIZE = 65536;
    std::vector<char> buffer(CHUNK_SIZE);
    output.clear();
    output.reserve(15 * 1024 * 1024);  // Roughly the size of one decompressed file

    int bytesRead;
    while ((bytesRead = gzread(file, buffer.data(), static_cast<unsigned>(CHUNK_SIZE))) > 0) {
        output.append(buffer.data(), bytesRead);
    }

    int err;
    gzerror(file, &err);
    gzclose(file);

    if (err != Z_OK && err != Z_STREAM_END) {
        AWOW_LOG_WARNING("DATA", "Error decompressing spell name database - file may be corrupted");
        return false;
    }

    return true;
}

size_t SpellNameDatabase::parseCSVForIds(const std::string& content, const std::unordered_set<uint32_t>& targetIds) {
    size_t newCount = 0;

    std::istringstream stream(content);
    std::string line;
    bool isHeader = true;

    while (std::getline(stream, line)) {
        if (line.empty()) continue;

        if (isHeader) {
            isHeader = false;
            continue;
        }

        // spell_id,name
        size_t commaPos = line.find(',');
        if (commaPos == std::string::npos) continue;

        uint32_t spellId = 0;
        auto [ptr, ec] = std::from_chars(line.data(), line.data() + commaPos, spellId);
        if (ec != std::errc()) continue;

        if (targetIds.find(spellId) == targetIds.end()) {
            continue;
        }

        std::string name = line.substr(commaPos + 1);

        // Trailing \r from CRLF files, and stray spaces. Before the quotes,
        // which a \r behind them would hide.
        while (!name.empty() && (name.back() == '\r' || name.back() == '\n' || name.back() == ' ')) {
            name.pop_back();
        }

        // A name containing commas is quoted, with "" for a literal quote
        if (!name.empty() && name.front() == '"') {
            if (name.size() >= 2 && name.back() == '"') {
                name = name.substr(1, name.size() - 2);
            }
            size_t pos = 0;
            while ((pos = name.find("\"\"", pos)) != std::string::npos) {
                name.replace(pos, 2, "\"");
                pos += 1;
            }
        }

        if (!name.empty()) {
            auto [it, inserted] = spellNames_.emplace(spellId, std::move(name));
            if (inserted) {
                ++newCount;
            }
        }
    }

    return newCount;
}

// Logs use two low ids for things that aren't spells. The game's own spells
// with those ids are long retired ("Word of Recall (OLD)").
static const char* logOwnName(uint32_t spellId) {
    switch (spellId) {
        case 1:  return L("common.melee");
        case 3:  return L("progress.falling");
        default: return nullptr;
    }
}

const char* SpellNameDatabase::getSpellName(uint32_t spellId) const {
    if (const char* name = logOwnName(spellId)) return name;
    auto it = spellNames_.find(spellId);
    if (it != spellNames_.end()) {
        return it->second.c_str();
    }

    auto cacheIt = fallbackCache_.find(spellId);
    if (cacheIt != fallbackCache_.end()) {
        return cacheIt->second.c_str();
    }

    std::string fallback = "Spell " + std::to_string(spellId);
    auto [insertIt, _] = fallbackCache_.emplace(spellId, std::move(fallback));
    return insertIt->second.c_str();
}

bool SpellNameDatabase::hasSpellName(uint32_t spellId) const {
    return logOwnName(spellId) || spellNames_.find(spellId) != spellNames_.end();
}

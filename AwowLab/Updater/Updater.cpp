#include "Updater.h"
#include "HttpDownloader.h"
#include "HashVerifier.h"
#include "FileReplacer.h"
#include "ReleaseChecks.h"
#include "UpdateSigningKey.h"
#include "ZipExtractor.h"
#include "PathValidator.h"
#include <rapidjson/document.h>
#include <algorithm>
#include <cctype>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <fstream>
#include <sstream>
#include <filesystem>

namespace awow::updater {

namespace {

// The running updater can't overwrite itself, so a new copy is staged in
// updater/pending and AwowLab.exe swaps it in on its next launch.
constexpr const char* kUpdaterManifestPath = "updater/AwowLabUpdater.exe";

// How much of the progress bar the downloads fill; installing them is the rest.
constexpr float kDownloadShare = 0.8f;

DownloadHooks hooksFor(const UpdateProgressCallback& progress) {
    DownloadHooks hooks;
    hooks.get = [](const std::string& url, uint64_t firstByte,
                   const HttpDownloader::ReplyHandler& onReply,
                   const HttpDownloader::DataHandler& onData) {
        HttpDownloader downloader;
        return downloader.get(url, firstByte, onReply, onData) ? std::string() : downloader.getLastError();
    };
    hooks.report = [progress](const DownloadState& state) {
        const float arrived = state.total > 0
            ? static_cast<float>(static_cast<double>(state.arrived) / static_cast<double>(state.total))
            : 0.0f;
        return !progress || progress(describe(state), arrived * kDownloadShare);
    };
    hooks.sleepOneSecond = [] { Sleep(1000); };
    return hooks;
}

std::string toWindowsPath(std::string path) {
    std::replace(path.begin(), path.end(), '/', '\\');
    return path;
}

// A chunked archive's .archive_hashes file as part -> SHA256. Empty if the
// file is missing or unreadable, which re-downloads every chunk.
std::unordered_map<int, std::string> readChunkHashes(const std::string& hashFilePath) {
    std::ifstream hashFile(hashFilePath);
    if (!hashFile) {
        return {};
    }
    std::stringstream buffer;
    buffer << hashFile.rdbuf();
    return ManifestParser::parseChunkHashes(buffer.str());
}

void writeChunkHashes(const std::string& hashFilePath, const std::string& group,
                      const std::unordered_map<int, std::string>& hashes) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(hashFilePath).parent_path(), ec);

    std::ofstream hashOut(hashFilePath, std::ios::trunc);
    if (!hashOut) {
        return;
    }
    hashOut << "{\n  \"group\": \"" << group << "\",\n  \"chunks\": {\n";
    bool first = true;
    for (const auto& [part, hash] : hashes) {
        if (!first) hashOut << ",\n";
        hashOut << "    \"" << part << "\": \"" << hash << "\"";
        first = false;
    }
    hashOut << "\n  }\n}\n";
}

// A single-file archive's .archive_hash, or empty if there is none.
std::string readArchiveHash(const std::string& hashFilePath) {
    std::string hash;
    std::ifstream hashFile(hashFilePath);
    if (hashFile) {
        std::getline(hashFile, hash);
        while (!hash.empty() && (hash.back() == '\n' || hash.back() == '\r' || hash.back() == ' ')) {
            hash.pop_back();
        }
    }
    return hash;
}

std::vector<const ChunkEntry*> changedChunks(const ArchiveEntry& archive,
                                             const std::unordered_map<int, std::string>& installed) {
    std::vector<const ChunkEntry*> changed;
    for (const auto& chunk : archive.chunks) {
        auto it = installed.find(chunk.part);
        if (it == installed.end() || it->second != chunk.sha256) {
            changed.push_back(&chunk);
        }
    }
    return changed;
}

// Deletes a download. One that a virus scanner still holds stays; the folder is
// cleared another time.
void forget(const std::string& file) {
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}

// Renames from onto to, falling back to copy-and-delete when a rename isn't
// possible (another volume, or the target is briefly locked).
bool moveIntoPlace(const std::string& from, const std::string& to, std::error_code& ec) {
    std::filesystem::rename(from, to, ec);
    if (ec) {
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
        std::error_code ignored;
        if (!ec) std::filesystem::remove(from, ignored);
    }
    return !ec;
}

// Only these known archive destinations are ever replaced as a whole.
bool isReplaceableArchiveDir(const std::string& extractTo) {
    static const std::vector<std::string> knownDirs = {
        "PNG/Spell Icons", "PNG/Worldmaps", "PNG\\Spell Icons", "PNG\\Worldmaps",
        "PNG/Worldmaps/defaults", "PNG\\Worldmaps\\defaults",
        "PNG/EncounterMaps/defaults", "PNG\\EncounterMaps\\defaults",
        "shaders", "data", "PNG/EncounterMaps", "PNG\\EncounterMaps"
    };
    return std::find(knownDirs.begin(), knownDirs.end(), extractTo) != knownDirs.end();
}

} // namespace

Updater::Updater() {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::filesystem::path exePath(path);
    std::filesystem::path parentDir = exePath.parent_path();

    // An existing install keeps the updater in AwowLab/updater/. A fresh
    // download runs it standalone; main() asks where to install before
    // anything is written, and only an install already beside it is used as is.
    if (parentDir.filename() == "updater") {
        appDir_ = parentDir.parent_path().string();
        runsFromInstall_ = true;
    } else {
        appDir_ = parentDir.string();
    }
}

void Updater::setRepository(const std::string& owner, const std::string& repo) {
    repoOwner_ = owner;
    repoName_ = repo;
}

void Updater::setAppDirectory(const std::string& dir) {
    appDir_ = dir;
}

bool Updater::loadLocalVersion() {
    std::string versionPath = appDir_ + "/version.json";

    std::ifstream file(versionPath);
    if (!file) {
        localVersion_.version = "";
        return true;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    return ManifestParser::parseLocalVersion(buffer.str(), localVersion_);
}

bool Updater::saveLocalVersion() {
    std::string versionPath = appDir_ + "/version.json";
    std::string content = ManifestParser::generateLocalVersion(localVersion_);

    std::ofstream file(versionPath);
    if (!file) {
        lastError_ = "Failed to write version.json";
        return false;
    }

    file << content;
    return true;
}

bool Updater::fetchRemoteVersion(const DownloadHooks& hooks) {
    std::string apiUrl = "https://api.github.com/repos/" + repoOwner_ + "/" + repoName_ + "/releases/latest";

    std::string response;
    std::string error;

    if (!fetchText(apiUrl, hooks, response, error)) {
        lastError_ = "Failed to check for updates: " + error;
        return false;
    }

    rapidjson::Document doc;
    doc.Parse(response.c_str());

    if (doc.HasParseError() || !doc.IsObject()) {
        lastError_ = "Failed to parse GitHub API response";
        return false;
    }

    if (!doc.HasMember("tag_name") || !doc["tag_name"].IsString()) {
        lastError_ = "No tag_name in release";
        return false;
    }

    std::string tagName = doc["tag_name"].GetString();
    remoteVersion_.version = (!tagName.empty() && tagName[0] == 'v') ? tagName.substr(1) : tagName;

    if (doc.HasMember("assets") && doc["assets"].IsArray()) {
        for (const auto& asset : doc["assets"].GetArray()) {
            if (!asset.HasMember("name") || !asset["name"].IsString() ||
                std::string(asset["name"].GetString()) != "version.json" ||
                !asset.HasMember("browser_download_url") ||
                !asset["browser_download_url"].IsString()) {
                continue;
            }

            std::string versionUrl = asset["browser_download_url"].GetString();
            std::string versionContent;
            if (fetchText(versionUrl, hooks, versionContent, error)) {
                ManifestParser::parseVersionInfo(versionContent, remoteVersion_);
            }
        }
    }

    if (remoteVersion_.manifestUrl.empty()) {
        remoteVersion_.manifestUrl = "https://github.com/" + repoOwner_ + "/" + repoName_ +
                                      "/releases/download/" + tagName + "/manifest.json";
    }

    if (remoteVersion_.changelogUrl.empty()) {
        remoteVersion_.changelogUrl = "https://github.com/" + repoOwner_ + "/" + repoName_ +
                                       "/releases/tag/" + tagName;
    }

    return true;
}

bool Updater::fetchManifest(const DownloadHooks& hooks) {
    if (remoteVersion_.manifestUrl.empty()) {
        lastError_ = "No manifest URL available";
        return false;
    }

    // version.json is not signed, so its manifest_url could point anywhere.
    // Only fetch from this repository's own release assets.
    if (!ReleaseChecks::isReleaseAssetUrl(remoteVersion_.manifestUrl, repoOwner_, repoName_)) {
        lastError_ = "Manifest URL is not a release of " + repoOwner_ + "/" + repoName_ +
                     ": " + remoteVersion_.manifestUrl;
        return false;
    }

    std::string manifestContent;
    std::string error;

    if (!fetchText(remoteVersion_.manifestUrl, hooks, manifestContent, error)) {
        lastError_ = "Failed to download manifest: " + error;
        return false;
    }

    // Check the release signature before trusting anything in the manifest.
    // Every file is hash-checked against the manifest, so this one check
    // covers the whole release. A release without a .sig is refused: a
    // signature that can simply be left off protects nothing.
    if (kSigningKeyConfigured) {
        std::string signatureContent;
        bool haveSignature = fetchText(remoteVersion_.manifestUrl + ".sig", hooks, signatureContent, error);

        std::string signatureError;
        if (!ReleaseChecks::checkManifestSignature(
                manifestContent,
                haveSignature ? &signatureContent : nullptr,
                kReleasePublicKey,
                signatureError)) {
            lastError_ = signatureError;
            if (!haveSignature) {
                lastError_ = "Failed to download the release signature: " + error;
            }
            return false;
        }
    }

    if (!ManifestParser::parseManifest(manifestContent, manifest_)) {
        lastError_ = "Failed to parse manifest: " + ManifestParser::getLastError();
        return false;
    }

    // The earlier check used the tag name, which is not signed. Check the
    // version in the signed manifest too, so an old release can't be
    // replayed under a newer tag.
    if (isBlockedDowngrade(manifest_.version)) {
        return false;
    }

    manifestLoaded_ = true;
    return true;
}

std::string Updater::getInstalledVersion() const {
    return localVersion_.version;
}

bool Updater::isBlockedDowngrade(const std::string& availableVersion) {
    // Hash comparison alone would happily "update" to an older release if
    // someone replays an old manifest, so refuse to move backwards unless
    // support explicitly asked for it (--allow-downgrade).
    if (allowDowngrade_) {
        return false;
    }

    std::string error = ReleaseChecks::downgradeError(availableVersion, localVersion_.version);
    if (!error.empty()) {
        lastError_ = error;
        return true;
    }
    return false;
}

std::optional<std::string> Updater::checkForUpdate(const UpdateProgressCallback& progress) {
    const DownloadHooks hooks = hooksFor(progress);
    lastError_.clear();

    if (!loadLocalVersion()) {
        return std::nullopt;
    }

    if (!fetchRemoteVersion(hooks)) {
        return std::nullopt;
    }

    if (isBlockedDowngrade(remoteVersion_.version)) {
        lastError_.clear();     // what is installed is newer, which is no error
        return std::nullopt;
    }

    if (!fetchManifest(hooks)) {
        return std::nullopt;
    }

    if (!missingDownloads().empty()) {
        return remoteVersion_.version;
    }

    // Parts of a release that has since been installed some other way.
    downloadFolder(hooks).removeAllBut({});
    return std::nullopt;
}

std::vector<Download> Updater::missingDownloads() {
    std::vector<Download> missing;

    for (const auto& file : manifest_.files) {
        std::string localHash = calculateLocalFileHash(file.path);
        if (localHash.empty() || localHash != file.sha256) {
            missing.push_back({file.path, file.url, file.sha256, file.size});
        }
    }

    for (const auto& archive : manifest_.archives) {
        std::string archiveDir = toWindowsPath(appDir_ + "/" + archive.extractTo);

        if (archive.isChunked()) {
            auto installed = readChunkHashes(archiveDir + "\\.archive_hashes");
            for (const auto* chunk : changedChunks(archive, installed)) {
                missing.push_back({archive.group + " part " + std::to_string(chunk->part),
                                   chunk->url, chunk->sha256, chunk->size});
            }
        } else {
            std::string localHash = readArchiveHash(archiveDir + "\\.archive_hash");
            if (localHash.empty() || localHash != archive.sha256) {
                missing.push_back({archive.extractTo, archive.url, archive.sha256, archive.size});
            }
        }
    }

    return missing;
}

DownloadFolder Updater::downloadFolder(const DownloadHooks& hooks) const {
    return DownloadFolder(appDir_ + "\\updater\\downloads", hooks);
}

std::string Updater::calculateLocalFileHash(const std::string& relativePath) {
    std::string fullPath = toWindowsPath(appDir_ + "/" + relativePath);

    std::error_code ec;
    if (!std::filesystem::exists(fullPath, ec)) {
        return "";
    }

    return HashVerifier::hashFile(fullPath);
}

UpdateResult Updater::performUpdate(UpdateProgressCallback progress) {
    UpdateResult result;
    const DownloadHooks hooks = hooksFor(progress);

    if (remoteVersion_.manifestUrl.empty()) {
        if (!fetchRemoteVersion(hooks)) {
            result.errorMessage = lastError_;
            return result;
        }
    }

    // Fresh installs have no local version, so this only matters when an
    // old release is replayed.
    loadLocalVersion();
    if (isBlockedDowngrade(remoteVersion_.version)) {
        result.errorMessage = lastError_;
        return result;
    }

    if (!manifestLoaded_ && !fetchManifest(hooks)) {
        result.errorMessage = lastError_;
        return result;
    }

    if (checkAndPerformSelfUpdate(hooks, result)) {
        return result;
    }

    if (progress) {
        progress("Analyzing files...", 0.0f);
    }

    const std::vector<Download> missing = missingDownloads();
    DownloadFolder downloads = downloadFolder(hooks);
    downloads.removeAllBut(missing);
    removeOldTempFiles();

    // Everything is fetched before anything is replaced. A connection that
    // gives out leaves the installed version whole, not half of each.
    const bool haveAll = downloads.fetchAll(missing);
    result.bytesArrived = downloads.getArrived();
    result.bytesWanted = downloads.getTotal();
    if (!haveAll) {
        result.errorMessage = downloads.getLastError();
        return result;
    }

    createManifestFolders();
    installFiles(downloads, progress, result);
    if (result.filesFailed > 0 && result.filesUpdated == 0) {
        // Nothing replaced yet, so the old version is still whole.
        return result;
    }
    result.changedInstall = true;

    // Migrate legacy installs: if .archive_hash exists in root folders,
    // delete stale v2 assets so archives re-extract to defaults/
    migrateToDefaultsLayout(progress);

    for (const auto& archive : manifest_.archives) {
        std::string extractDir = PathValidator::validateAndCanonicalize(appDir_, archive.extractTo);
        if (extractDir.empty()) {
            result.filesFailed++;
            result.errorMessage = "Security: Invalid archive path: " + archive.extractTo;
            continue;
        }

        extractDir = toWindowsPath(extractDir);

        if (archive.isChunked()) {
            installChunkedArchive(archive, extractDir, downloads, progress, result);
        } else {
            installSingleArchive(archive, extractDir, downloads, progress, result);
        }
    }

    localVersion_.version = manifest_.version;
    saveLocalVersion();

    // Only what couldn't be installed is left there now, for the next run.
    downloads.removeAllBut(missing);

    result.success = (result.filesFailed == 0);

    if (progress) {
        if (result.filesUpdated == 0 && result.filesFailed == 0) {
            progress("Already up to date!", 1.0f);
        } else if (result.success) {
            progress("Update complete!", 1.0f);
        } else {
            progress("Update completed with errors", 1.0f);
        }
    }

    return result;
}

void Updater::createManifestFolders() {
    for (const auto& folder : manifest_.folders) {
        if (!PathValidator::isPathSafe(folder)) {
            continue;
        }

        std::string folderPath = PathValidator::validateAndCanonicalize(appDir_, folder);
        if (folderPath.empty()) {
            continue;
        }

        folderPath = toWindowsPath(folderPath);

        // Best effort; a missing folder is created again when a file lands in it.
        std::error_code ec;
        if (!std::filesystem::exists(folderPath)) {
            std::filesystem::create_directories(folderPath, ec);
        }
    }
}

void Updater::installFiles(const DownloadFolder& downloads,
                           const UpdateProgressCallback& progress,
                           UpdateResult& result) {
    std::vector<const FileEntry*> filesToUpdate;

    for (const auto& file : manifest_.files) {
        std::string localHash = calculateLocalFileHash(file.path);

        if (!localHash.empty() && localHash == file.sha256) {
            result.filesSkipped++;
            continue;
        }

        filesToUpdate.push_back(&file);
    }

    int totalFiles = static_cast<int>(filesToUpdate.size());
    int currentFile = 0;

    for (const auto* file : filesToUpdate) {
        // AwowLab.exe comes first. If it can't be replaced, leave the rest as well.
        if (result.filesFailed > 0 && result.filesUpdated == 0) {
            return;
        }
        currentFile++;

        // validateAndCanonicalize rejects paths that escape appDir_.
        std::string targetPath = PathValidator::validateAndCanonicalize(appDir_, file->path);
        if (targetPath.empty()) {
            result.filesFailed++;
            result.errorMessage = "Security: Invalid path in manifest: " + file->path;
            continue;
        }

        if (progress) {
            std::string status = "Installing " + file->path + " (" +
                                 std::to_string(currentFile) + "/" + std::to_string(totalFiles) + ")";
            progress(status, kDownloadShare);
        }

        std::string tempPath = downloads.pathOf(file->sha256);
        targetPath = toWindowsPath(targetPath);

        bool isUpdaterFile = (file->path == kUpdaterManifestPath);
        std::string pendingPath;
        if (isUpdaterFile) {
            pendingPath = appDir_ + "\\updater\\pending\\AwowLabUpdater.exe";
        }

        std::string dirToCreate = isUpdaterFile ? pendingPath : targetPath;
        if (!FileReplacer::ensureDirectoryExists(dirToCreate)) {
            result.filesFailed++;
            result.errorMessage = "Failed to create directory for " + file->path + ": " + FileReplacer::getLastError();
            continue;
        }

        if (isUpdaterFile) {
            if (HashVerifier::hashFile(tempPath) != file->sha256) {
                result.filesFailed++;
                result.errorMessage = "Hash mismatch for " + file->path;
                forget(tempPath);
                continue;
            }
            std::error_code ec;
            if (!moveIntoPlace(tempPath, pendingPath, ec)) {
                result.filesFailed++;
                result.errorMessage = "Failed to stage updater: " + ec.message();
                continue;
            }
        } else if (!FileReplacer::atomicReplace(targetPath, tempPath, file->sha256)) {
            result.filesFailed++;
            result.errorMessage = "Failed to install " + file->path + ": " + FileReplacer::getLastError();
            continue;
        }

        localVersion_.installedFiles[file->path] = file->sha256;
        result.filesUpdated++;
    }
}

void Updater::installChunkedArchive(const ArchiveEntry& archive,
                                    const std::string& extractDir,
                                    const DownloadFolder& downloads,
                                    const UpdateProgressCallback& progress,
                                    UpdateResult& result) {
    std::string hashFilePath = extractDir + "\\.archive_hashes";
    auto installedHashes = readChunkHashes(hashFilePath);

    std::vector<const ChunkEntry*> chunksToDownload = changedChunks(archive, installedHashes);
    if (chunksToDownload.empty()) {
        result.filesSkipped++;
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(extractDir, ec);

    int totalChunks = static_cast<int>(chunksToDownload.size());
    int currentChunk = 0;

    for (const auto* chunk : chunksToDownload) {
        currentChunk++;

        std::string tempZipPath = downloads.pathOf(chunk->sha256);

        if (HashVerifier::hashFile(tempZipPath) != chunk->sha256) {
            result.filesFailed++;
            result.errorMessage = "Hash mismatch for " + archive.group + " chunk " + std::to_string(chunk->part);
            forget(tempZipPath);
            continue;
        }

        bool extractSuccess = ZipExtractor::extract(tempZipPath, extractDir,
            [&progress, &archive, currentChunk, totalChunks](const std::string& /*currentFile*/, int fileIndex, int totalFiles) {
                if (progress && totalFiles > 0) {
                    float extractProgress = static_cast<float>(fileIndex) / totalFiles;
                    progress("Extracting " + archive.group + " chunk " + std::to_string(currentChunk) + "/" + std::to_string(totalChunks) +
                             " (" + std::to_string(fileIndex) + "/" + std::to_string(totalFiles) + ")",
                             0.85f + extractProgress * 0.1f);
                }
            }
        );

        if (!extractSuccess) {
            result.filesFailed++;
            result.errorMessage = "Failed to extract " + archive.group + " chunk: " + ZipExtractor::getLastError();
            continue;
        }

        // Saved after every chunk so an interrupted update resumes where it stopped.
        installedHashes[chunk->part] = chunk->sha256;
        writeChunkHashes(hashFilePath, archive.group, installedHashes);

        forget(tempZipPath);
    }

    result.filesUpdated++;
}

void Updater::installSingleArchive(const ArchiveEntry& archive,
                                   const std::string& extractDir,
                                   const DownloadFolder& downloads,
                                   const UpdateProgressCallback& progress,
                                   UpdateResult& result) {
    std::string hashFilePath = extractDir + "\\.archive_hash";

    std::string localHash = readArchiveHash(hashFilePath);
    if (!localHash.empty() && localHash == archive.sha256) {
        result.filesSkipped++;
        return;
    }

    std::string tempZipPath = downloads.pathOf(archive.sha256);

    if (HashVerifier::hashFile(tempZipPath) != archive.sha256) {
        result.filesFailed++;
        result.errorMessage = "Hash mismatch for " + archive.extractTo;
        forget(tempZipPath);
        return;
    }

    if (progress) {
        progress("Extracting " + archive.extractTo + "...", 0.9f);
    }

    const auto unpack = isReplaceableArchiveDir(archive.extractTo) ? ZipExtractor::replaceFolder : ZipExtractor::extract;
    bool extractSuccess = unpack(tempZipPath, extractDir,
        [&progress, &archive](const std::string& /*currentFile*/, int fileIndex, int totalFiles) {
            if (progress && totalFiles > 0) {
                float extractProgress = static_cast<float>(fileIndex) / totalFiles;
                progress("Extracting " + archive.extractTo + "... (" +
                         std::to_string(fileIndex) + "/" + std::to_string(totalFiles) + ")",
                         0.9f + extractProgress * 0.05f);
            }
        }
    );

    if (!extractSuccess) {
        result.filesFailed++;
        result.errorMessage = "Failed to extract " + archive.extractTo + ": " + ZipExtractor::getLastError();
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(hashFilePath).parent_path(), ec);
    std::ofstream hashOut(hashFilePath, std::ios::trunc);
    if (hashOut) {
        hashOut << archive.sha256;
        hashOut.close();
    }

    forget(tempZipPath);
    result.filesUpdated++;
}

bool Updater::launchMainApp() {
    std::string appPath = appDir_ + "\\AwowLab.exe";

    std::error_code ec;
    if (!std::filesystem::exists(appPath, ec)) {
        lastError_ = "AwowLab.exe not found at: " + appPath;
        return false;
    }

    // Removes the current directory from the DLL search path. The folder the
    // exe was loaded from is still searched first.
    SetDllDirectoryW(L"");

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};

    std::string cmdLine = "\"" + appPath + "\"";

    if (!CreateProcessA(
        nullptr,
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        appDir_.c_str(),
        &si,
        &pi
    )) {
        lastError_ = "Failed to launch AwowLab.exe";
        return false;
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    return true;
}

bool Updater::checkAndPerformSelfUpdate(const DownloadHooks& hooks, UpdateResult& result) {
    // updater_version 0 (or absent) means no self-update is required.
    if (manifest_.updaterVersion <= UPDATER_VERSION) {
        return false;
    }

    auto updaterEntry = std::find_if(manifest_.files.begin(), manifest_.files.end(),
        [](const FileEntry& file) { return file.path == kUpdaterManifestPath; });
    if (updaterEntry == manifest_.files.end()) {
        return false;
    }

    DownloadFolder downloads = downloadFolder(hooks);
    if (!downloads.fetchAll({{"the new updater", updaterEntry->url, updaterEntry->sha256, updaterEntry->size}})) {
        // The rest of the release would need this file as well.
        result.errorMessage = downloads.getLastError();
        return true;
    }

    std::string pendingDir = appDir_ + "\\updater\\pending";

    std::error_code ec;
    std::filesystem::create_directories(pendingDir, ec);
    if (!moveIntoPlace(downloads.pathOf(updaterEntry->sha256), pendingDir + "\\AwowLabUpdater.exe", ec)) {
        return false;
    }

    result.needsRestart = true;
    result.success = true;
    result.filesUpdated = 1;
    result.errorMessage = "Updater has been updated. Please close and check for updates again.";

    return true;
}

void Updater::migrateToDefaultsLayout(UpdateProgressCallback progress) {
    // Older installs extracted map assets straight into PNG/Worldmaps and
    // PNG/EncounterMaps, marked by an .archive_hash there. For those, delete the
    // loose .png files and the hash so the archive re-extracts into defaults/.
    // Files the user adds later are kept, because the hash is gone by then.

    const std::vector<std::string> dirsToMigrate = {
        "PNG\\Worldmaps",
        "PNG\\EncounterMaps"
    };

    if (progress) {
        progress("Checking for legacy asset layout...", 0.95f);
    }

    int filesRemoved = 0;

    for (const auto& relPath : dirsToMigrate) {
        std::string rootDir = appDir_ + "\\" + relPath;
        std::string hashFilePath = rootDir + "\\.archive_hash";

        // No hash file means a fresh install or one already migrated.
        if (!std::filesystem::exists(hashFilePath)) {
            continue;
        }

        if (progress) {
            progress("Migrating " + relPath + " to defaults layout...", 0.95f);
        }

        std::error_code ec;

        for (const auto& entry : std::filesystem::directory_iterator(rootDir, ec)) {
            if (ec) break;

            if (entry.is_directory()) {
                continue;
            }

            std::string filename = entry.path().filename().string();
            if (filename.length() < 4) {
                continue;
            }
            std::string ext = filename.substr(filename.length() - 4);
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".png") {
                continue;
            }

            std::filesystem::remove(entry.path(), ec);
            if (!ec) {
                filesRemoved++;
            }
        }

        // Retried in case something briefly holds the file open.
        std::error_code hashEc;
        for (int attempt = 0; attempt < 3; ++attempt) {
            hashEc.clear();
            std::filesystem::remove(hashFilePath, hashEc);
            if (!std::filesystem::exists(hashFilePath)) {
                break;
            }
            Sleep(100);
        }
    }

    if (progress && filesRemoved > 0) {
        progress("Cleaned up " + std::to_string(filesRemoved) + " legacy files", 0.96f);
    }
}

void Updater::removeOldTempFiles() {
    std::error_code ec;
    for (const char* name : {"temp_updater.exe", "temp_chunk.zip", "temp_archive.zip"}) {
        std::filesystem::remove(appDir_ + "\\" + name, ec);
    }
    for (const auto& file : manifest_.files) {
        std::string targetPath = PathValidator::validateAndCanonicalize(appDir_, file.path);
        if (!targetPath.empty()) {
            std::filesystem::remove(FileReplacer::getTempPath(targetPath), ec);
        }
    }
}

} // namespace awow::updater

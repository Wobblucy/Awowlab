#include "ZipExtractor.h"
#include "PathValidator.h"
#include "miniz.h"

#include <algorithm>
#include <filesystem>

namespace awow::updater {
namespace fs = std::filesystem;

thread_local std::string ZipExtractor::lastError_;

bool ZipExtractor::extract(const std::string& zipPath,
                           const std::string& destDir,
                           ZipProgressCallback progress) {
    std::error_code ec;
    fs::create_directories(destDir, ec);
    if (ec) {
        lastError_ = "Failed to create destination directory: " + ec.message();
        return false;
    }

    mz_zip_archive zip = {};
    if (!mz_zip_reader_init_file(&zip, zipPath.c_str(), 0)) {
        lastError_ = "Failed to open ZIP file: " + zipPath;
        return false;
    }

    mz_uint numFiles = mz_zip_reader_get_num_files(&zip);

    if (progress) {
        progress("Starting extraction...", 0, static_cast<int>(numFiles));
    }

    bool success = true;

    for (mz_uint i = 0; i < numFiles; i++) {
        mz_zip_archive_file_stat fileStat;
        if (!mz_zip_reader_file_stat(&zip, i, &fileStat)) {
            lastError_ = "Failed to get file info for index " + std::to_string(i);
            success = false;
            break;
        }

        std::string fileName = fileStat.m_filename;

        // Entry names come from the archive, so they get the same traversal
        // check as manifest paths.
        std::string destPath = PathValidator::validateAndCanonicalize(destDir, fileName);
        if (destPath.empty()) {
            lastError_ = "Security: Path traversal detected in ZIP entry: " + fileName;
            success = false;
            break;
        }

        std::replace(destPath.begin(), destPath.end(), '/', '\\');

        if (progress) {
            progress(fileName, static_cast<int>(i), static_cast<int>(numFiles));
        }

        if (mz_zip_reader_is_file_a_directory(&zip, i)) {
            fs::create_directories(destPath, ec);
            continue;
        }

        fs::path parentPath = fs::path(destPath).parent_path();
        if (!parentPath.empty()) {
            fs::create_directories(parentPath, ec);
        }

        if (!mz_zip_reader_extract_to_file(&zip, i, destPath.c_str(), 0)) {
            lastError_ = "Failed to extract: " + fileName;
            success = false;
            break;
        }
    }

    mz_zip_reader_end(&zip);

    if (success && progress) {
        progress("Extraction complete", static_cast<int>(numFiles), static_cast<int>(numFiles));
    }

    return success;
}

bool ZipExtractor::replaceFolder(const std::string& zipPath,
                                 const std::string& folder,
                                 ZipProgressCallback progress) {
    const std::string unpacked = folder + ".new";
    const std::string before = folder + ".old";
    std::error_code ec;
    fs::remove_all(unpacked, ec);
    fs::remove_all(before, ec);
    if (!extract(zipPath, unpacked, progress)) {
        fs::remove_all(unpacked, ec);
        return false;
    }
    if (fs::exists(folder, ec)) {
        fs::rename(folder, before, ec);
        if (ec) {
            // Something in it is open. File by file still works for the rest.
            fs::remove_all(unpacked, ec);
            return extract(zipPath, folder, progress);
        }
    }
    fs::rename(unpacked, folder, ec);
    if (ec) {
        lastError_ = "Failed to put " + folder + " in place: " + ec.message();
        std::error_code ignored;
        fs::rename(before, folder, ignored);
        fs::remove_all(unpacked, ignored);
        return false;
    }
    fs::remove_all(before, ec);
    return true;
}

const std::string& ZipExtractor::getLastError() {
    return lastError_;
}

} // namespace awow::updater

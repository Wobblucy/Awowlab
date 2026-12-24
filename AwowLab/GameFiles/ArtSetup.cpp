#include "ArtSetup.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>

namespace game_files {

namespace {

namespace fs = std::filesystem;

constexpr uint64_t kSpareRoom = 64ull << 20;   // left on the drive

std::vector<int> numbersOf(const std::string& version) {
    std::vector<int> out;
    std::istringstream s(version);
    for (std::string part; std::getline(s, part, '.');) out.push_back(std::atoi(part.c_str()));
    return out;
}

bool save(const fs::path& path, const std::vector<uint8_t>& bytes, std::string& why) {
    // Written beside it first, so stopping half way never leaves a broken pack
    fs::path half = path;
    half += ".new";
    std::error_code error;
    {
        std::ofstream f(half, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        f.close();
        if (!f) {
            why = "could not write " + half.string();
            fs::remove(half, error);
            return false;
        }
    }
    fs::rename(half, path, error);
    if (!error) return true;
    why = "could not replace " + path.string() + ": " + error.message();
    fs::remove(half, error);
    return false;
}

}  // namespace

fs::path installAround(fs::path picked) {
    std::error_code error;
    while (!picked.empty()) {
        if (fs::exists(picked / ".build.info", error)) return picked;
        const fs::path up = picked.parent_path();
        if (up == picked) break;
        picked = up;
    }
    return {};
}

fs::path likelyInstall() {
    wchar_t folder[MAX_PATH] = {};
    if (const DWORD length = GetEnvironmentVariableW(L"AWOWLAB_WOW_INSTALL", folder, MAX_PATH); length > 0) {
        return length < MAX_PATH ? installAround(folder) : fs::path{};
    }
    DWORD size = sizeof(folder);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Blizzard Entertainment\\World of Warcraft", L"InstallPath",
                     RRF_RT_REG_SZ, nullptr, folder, &size) == ERROR_SUCCESS) {
        if (const fs::path found = installAround(folder); !found.empty()) return found;
    }
    return installAround("C:\\Program Files (x86)\\World of Warcraft");
}

int bestProduct(const std::vector<Product>& products, const std::string& build) {
    int best = -1;
    for (int i = 0; i < static_cast<int>(products.size()); ++i) {
        if (products[i].version == build) return i;
        if (best < 0 || numbersOf(products[i].version) > numbersOf(products[best].version)) best = i;
    }
    return best;
}

ArtSetup::~ArtSetup() {
    stop_ = true;
    if (worker_.joinable()) worker_.join();
}

void ArtSetup::loadRecipes(const fs::path& folder) {
    recipes_.clear();
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (entry.path().extension() != ".awrc") continue;
        std::ifstream f(entry.path(), std::ios::binary);
        const std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        Recipe r;
        if (r.load({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}) && !r.qualities().empty()) {
            recipes_.push_back(std::move(r));
        }
    }
    std::ranges::sort(recipes_, {}, &Recipe::encounterId);
}

uint64_t ArtSetup::packBytes(size_t quality) const {
    uint64_t total = 0;
    for (const Recipe& r : recipes_) total += r.qualities()[std::min(quality, r.qualities().size() - 1)].packBytes;
    return total;
}

ArtSetup::Progress ArtSetup::progress() const {
    const std::lock_guard lock(mutex_);
    return progress_;
}

void ArtSetup::start(const fs::path& install, const Product& product, size_t quality, const fs::path& packs) {
    if (running_) return;
    if (worker_.joinable()) worker_.join();
    stop_ = false;
    report_ = {};
    progress_ = {};
    running_ = true;
    worker_ = std::thread([this, install, product, quality, packs] {
        // The page stays smooth, and so does the game if it is open
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        try {
            run(install, product, quality, packs);
        } catch (const std::exception& e) {
            report_.problem = Problem::Unreadable;
            report_.why = e.what();
        }
        running_ = false;
    });
}

void ArtSetup::run(const fs::path& install, const Product& product, size_t quality, const fs::path& packs) {
    std::error_code error;
    fs::create_directories(packs, error);
    const auto pathOf = [&](const Recipe& r) { return packs / (std::to_string(r.encounterId()) + ".awap"); };

    uint64_t replaced = 0;
    std::set<uint32_t> wanted;
    size_t total = 0;
    for (const Recipe& r : recipes_) {
        const uint64_t size = fs::file_size(pathOf(r), error);
        if (!error) replaced += size;
        const std::vector<uint32_t> files = r.files();
        wanted.insert(files.begin(), files.end());
        total += files.size();
    }
    const fs::space_info drive = fs::space(packs, error);
    if (!error && drive.available + replaced < packBytes(quality) + kSpareRoom) {
        report_.problem = Problem::NoRoom;
        report_.why = "not enough room in " + packs.string();
        return;
    }

    CascStorage game;
    const std::vector<uint32_t> all(wanted.begin(), wanted.end());
    if (!game.open(install, product, all)) {
        report_.problem = Problem::Unreadable;
        report_.why = game.error();
        return;
    }

    size_t before = 0;
    for (const Recipe& r : recipes_) {
        const auto tell = [&](size_t done) {
            const std::lock_guard lock(mutex_);
            progress_ = {before + done, total, r.name()};
        };
        tell(0);
        const Recipe::Quality& q = r.qualities()[std::min(quality, r.qualities().size() - 1)];
        const Extraction e = Extraction::run(r, q, game, stop_, [&](size_t done, size_t) { tell(done); });
        if (stop_) {
            report_.stopped = true;
            return;
        }
        const size_t files = r.files().size();
        before += files;
        // Some textures are older than the encounter, so a version from before it still has a few
        const auto count = [&](ReadResult result) { return size_t(e.files[static_cast<size_t>(result)]); };
        if (e.pack.empty() || (count(ReadResult::NotInGame) + count(ReadResult::Encrypted)) * 2 > files) {
            ++report_.notInGame;
            continue;
        }
        if (e.shouldBeExact() && !e.exact) {
            ++report_.wrong;
            continue;
        }
        if (!save(pathOf(r), e.pack, report_.why)) {
            report_.problem = Problem::CantSave;
            return;
        }
        ++report_.made;
        for (size_t i = 0; i < e.files.size(); ++i) report_.files[i] += e.files[i];
    }
}

}  // namespace game_files

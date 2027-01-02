#include "Core/Plan/PlanFile.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanNames.h"
#include "Core/Utils/FileNameUtils.h"

#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

namespace fight_plan {

namespace {

constexpr double kLookEvery = 0.2;       // seconds
constexpr double kPatience = 0.8;        // seconds a writer gets to finish before anything is said about the file
constexpr uintmax_t kMostBytes = 64 * 1024 * 1024;

}  // namespace

std::expected<std::string, std::string> readPlanFile(const std::filesystem::path& file) {
    std::error_code error;
    if (const uintmax_t bytes = std::filesystem::file_size(file, error); error || bytes > kMostBytes) {
        return std::unexpected(L("plan.unreadable"));
    }
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in) return std::unexpected(L("plan.unreadable"));
    if (text.starts_with("<!") || text.starts_with("<html")) {
        const size_t from = text.find(kPlanInPage), until = text.find("</script>", from);
        if (until == std::string::npos) return std::unexpected(L("plan.page_without"));
        return text.substr(from + kPlanInPage.size(), until - from - kPlanInPage.size());
    }
    return text;
}

std::expected<std::optional<std::filesystem::path>, std::string> writePlanFile(const std::filesystem::path& file, const std::string& text,
                                                                               const std::string& known, NameBook* names) {
    std::error_code error;
    std::optional<std::filesystem::path> kept;
    if (std::filesystem::exists(file, error)) {
        const auto there = readPlanFile(file);
        // Held by another program at the moment, or something else entirely
        if (!there) return std::unexpected(there.error());
        if (*there == text) return kept;
        if (*there != known) {
            const std::string stem = awow::files::utf8FromPath(file.stem());
            kept = planFileFor(file.parent_path(), LF("plan.other_version_fmt", (names ? names->clean(stem) : stem).c_str()));
            const auto copy = names ? names->copyOf(*there) : *there;
            if (!copy || !writeWhole(*kept, *copy)) return std::unexpected(L("plan.cant_save"));
        }
    }
    if (!writeWhole(file, text)) {
        // It is tried again, and then there would be one more of them
        if (kept) std::filesystem::remove(*kept, error);
        return std::unexpected(L("plan.cant_save"));
    }
    return kept;
}

std::optional<std::filesystem::path> rescuePlan(const std::filesystem::path& file, const std::string& text, const std::vector<std::filesystem::path>& folders,
                                                const NameBook* names) {
    const std::string stem = awow::files::utf8FromPath(file.stem());
    const std::string called = LF("plan.rescued_fmt", (names ? names->clean(stem) : stem).c_str());
    std::vector<std::filesystem::path> where{file.parent_path()};
    where.insert(where.end(), folders.begin(), folders.end());
    for (const std::filesystem::path& folder : where) {
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        const std::filesystem::path rescued = planFileFor(folder, called);
        if (writeWhole(rescued, text)) return rescued;
    }
    return std::nullopt;
}

bool writeWhole(const std::filesystem::path& file, const std::string& text) {
    std::error_code error;
    std::filesystem::path half = file;
    half += ".tmp";
    {
        std::ofstream out(half, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(half, error);
            return false;
        }
    }
    std::filesystem::rename(half, file, error);
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(half, ignored);
        return false;
    }
    return true;
}

std::filesystem::path planFileFor(const std::filesystem::path& folder, const std::string& name) {
    // What Windows doesn't take in a file name
    std::string plain;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) >= 0x20 && !std::string_view("<>:\"/\\|?*").contains(c)) plain += c;
    }
    while (plain.ends_with(' ') || plain.ends_with('.')) plain.pop_back();
    if (plain.empty()) plain = "plan";
    std::error_code error;
    std::filesystem::path file = folder / awow::files::pathFromUtf8(plain + ".awplan");
    for (int again = 2; std::filesystem::exists(file, error); ++again) {
        file = folder / awow::files::pathFromUtf8(plain + " " + std::to_string(again) + ".awplan");
    }
    return file;
}

PlanFollower::PlanFollower(std::filesystem::path file, std::string text)
    : file_(std::move(file)), good_(std::move(text)), seen_(stampOf(file_)), unread_(true) {
    // Read once more: it may have been written to since the text was taken
}

PlanFollower::Stamp PlanFollower::stampOf(const std::filesystem::path& file) {
    std::error_code error;
    Stamp stamp;
    stamp.bytes = std::filesystem::file_size(file, error);
    if (error) return {};
    stamp.written = std::filesystem::last_write_time(file, error);
    if (error) return {};
    stamp.there = true;
    return stamp;
}

void PlanFollower::saved(std::string text) {
    good_ = std::move(text);
    problem_.clear();
    seen_ = stampOf(file_);
    // Read once more, for it may have been written to right after
    unread_ = true;
    changed_ = next_;
}

std::optional<PlanFollower::News> PlanFollower::say(std::string problem) {
    if (problem == problem_) return std::nullopt;
    problem_ = std::move(problem);
    return News{std::nullopt, problem_};
}

std::optional<PlanFollower::News> PlanFollower::look(double now) {
    if (now < next_) return std::nullopt;
    next_ = now + kLookEvery;

    // Not while it is being written: it has to look the same twice
    if (const Stamp stamp = stampOf(file_); stamp != seen_) {
        seen_ = stamp;
        unread_ = true;
        changed_ = now;
        return std::nullopt;
    }
    if (!unread_) return std::nullopt;
    const bool waited = now - changed_ >= kPatience;
    // Some programs save by putting a new file in the old one's place, so for a moment there is none
    if (!seen_.there) {
        if (!waited) return std::nullopt;
        unread_ = false;
        return say(L("plan.gone"));
    }

    auto text = readPlanFile(file_);
    if (!text) {
        // Somebody may be holding on to it: tried again each time
        return waited ? say(std::move(text.error())) : std::nullopt;
    }
    if (*text == good_) {
        unread_ = false;
        return say({});
    }
    auto plan = readPlan(*text);
    if (!plan) {
        if (!waited) return std::nullopt;
        unread_ = false;
        return say(std::move(plan.error()));
    }
    unread_ = false;
    good_ = std::move(*text);
    problem_.clear();
    return News{std::move(*plan), {}};
}

}  // namespace fight_plan

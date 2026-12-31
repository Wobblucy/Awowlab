#include "Core/Plan/PlanShelf.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanNames.h"
#include "Core/Utils/FileNameUtils.h"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace fight_plan {

namespace {

constexpr size_t kMostFiles = 200;       // the last written of them
constexpr size_t kMostElsewhere = 30;

std::filesystem::path plain(const std::filesystem::path& file) {
    std::error_code error;
    std::filesystem::path full = std::filesystem::absolute(file, error);
    return (error ? file : full).lexically_normal();
}

}  // namespace

PlanShelf::PlanShelf(std::filesystem::path folder, NameBook* names) : folder_(plain(folder)), names_(names) {}

std::vector<std::filesystem::path> PlanShelf::elsewhere() const {
    std::vector<std::filesystem::path> files;
    std::ifstream in(listFile(), std::ios::binary);
    for (std::string line; files.size() < kMostElsewhere && std::getline(in, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (!line.empty()) files.push_back(awow::files::pathFromUtf8(line));
    }
    return files;
}

void PlanShelf::look() {
    std::vector<Entry> found;
    const auto add = [&](const std::filesystem::path& file) {
        std::error_code error;
        const auto written = std::filesystem::last_write_time(file, error);
        if (error || std::ranges::contains(found, file, &Entry::file)) return;
        found.push_back({file, written, std::nullopt, {}});
    };
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
        if (awow::files::isPlanPath(awow::files::utf8FromPath(it->path()))) add(it->path());
    }
    for (const std::filesystem::path& file : elsewhere()) add(file);
    std::ranges::stable_sort(found, std::ranges::greater{}, &Entry::written);
    if (found.size() > kMostFiles) found.resize(kMostFiles);

    for (Entry& entry : found) {
        const auto before = std::ranges::find(entries_, entry.file, &Entry::file);
        if (before != entries_.end() && before->written == entry.written && before->plan) {
            entry.plan = std::move(before->plan);
            continue;
        }
        const auto text = readPlanFile(entry.file);
        auto plan = text ? readPlan(*text) : std::unexpected(text.error());
        if (plan && names_) names_->dress(*plan);
        if (plan) entry.plan = std::move(*plan);
        else entry.problem = std::move(plan.error());
    }
    entries_ = std::move(found);
}

std::filesystem::path PlanShelf::bring(const std::filesystem::path& file, const std::vector<std::filesystem::path>& passing) {
    const std::filesystem::path full = plain(file);
    const auto within = [&](const std::filesystem::path& folder) {
        const std::filesystem::path outer = plain(folder);
        for (std::filesystem::path up = full.parent_path(); !folder.empty(); up = up.parent_path()) {
            if (up == outer || up / "" == outer) return true;
            if (up == up.parent_path()) break;
        }
        return false;
    };
    const bool page = awow::files::isPagePath(awow::files::utf8FromPath(full));
    if (full.parent_path() == folder_ || (!page && std::ranges::none_of(passing, within))) return full;
    const auto text = readPlanFile(full);
    const auto plan = text ? readPlan(*text) : std::unexpected(text.error());
    if (!plan) return full;              // whoever opens it says what is wrong
    const auto copy = names_ ? names_->copyOf(*text) : *text;
    if (!copy) return full;
    // The same one again
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
        if (!awow::files::isPlanPath(awow::files::utf8FromPath(it->path()))) continue;
        if (const auto there = readPlanFile(it->path()); there && *there == *copy) return it->path();
    }
    std::filesystem::create_directories(folder_, error);
    const std::string& name = plan->name.empty() ? plan->encounterName : plan->name;
    const std::filesystem::path mine = planFileFor(folder_, names_ ? names_->clean(name) : name);
    return writeWhole(mine, *copy) ? mine : full;
}

void PlanShelf::remember(const std::filesystem::path& file) {
    const std::filesystem::path full = plain(file);
    if (full.parent_path() == folder_ || !awow::files::isPlanPath(awow::files::utf8FromPath(full))) return;
    std::vector<std::filesystem::path> files = elsewhere();
    if (!files.empty() && files.front() == full) return;
    std::erase(files, full);
    files.insert(files.begin(), full);
    if (files.size() > kMostElsewhere) files.resize(kMostElsewhere);
    std::error_code error;
    std::filesystem::create_directories(folder_, error);
    std::ofstream out(listFile(), std::ios::binary | std::ios::trunc);
    for (const std::filesystem::path& f : files) out << awow::files::utf8FromPath(f) << '\n';
}

}  // namespace fight_plan

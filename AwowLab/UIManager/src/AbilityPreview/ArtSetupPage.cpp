#include "AbilityPreview/ArtSetupPage.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/Cleanup.h"
#include "Core/ErrorLogger.h"
#include "Core/FileDialog.h"
#include "Core/LocalizationManager.h"
#include "Core/UnifiedSettings.h"
#include <algorithm>
#include <array>
#include <utility>

namespace ability_preview {

namespace {

namespace T = awlui::theme;
using awlui::Status;
using awlui::TextRole;
using game_files::ArtSetup;
using game_files::ReadResult;

constexpr float kWidth = 640.0f;
constexpr std::array<const char*, 3> kQualityKeys = {"preview.setup_standard", "preview.setup_high", "preview.setup_full"};

std::string utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return {s.begin(), s.end()};
}

// The versions of the game that can have these encounters; not the Classic ones
const char* productKey(const std::string& name) {
    if (name == "wow") return "preview.setup_live";
    if (name == "wowt") return "preview.setup_ptr";
    if (name == "wowxptr") return "preview.setup_ptr2";
    if (name == "wow_beta") return "preview.setup_beta";
    return nullptr;
}

}  // namespace

void ArtSetupPage::open(const std::filesystem::path& recipes, const std::filesystem::path& packs) {
    packs_ = packs;
    job_.loadRecipes(recipes);
    if (!hasRecipes()) return;
    const std::string& chosen = SettingsCache::instance().get().gameFolder;
    useInstall(game_files::likelyInstall(std::filesystem::path(std::u8string(chosen.begin(), chosen.end()))));
}

int ArtSetupPage::missing(const std::vector<uint32_t>& have) const {
    return static_cast<int>(std::ranges::count_if(job_.recipes(), [&](const game_files::Recipe& r) {
        return std::ranges::find(have, r.encounterId()) == have.end();
    }));
}

void ArtSetupPage::useInstall(const std::filesystem::path& install) {
    install_ = install;
    installText_ = utf8(install);
    products_ = install.empty() ? std::vector<game_files::Product>{} : game_files::installedProducts(install);
    std::erase_if(products_, [](const game_files::Product& p) { return !productKey(p.name); });
    versions_.clear();
    for (const auto& p : products_) versions_.push_back(std::string(L(productKey(p.name))) + " · " + p.version);
    product_ = game_files::bestProduct(products_, job_.recipes().front().build());
}

void ArtSetupPage::chooseFolder() {
    const std::string picked = FileDialog::selectToolsFolder(L("preview.setup_pick_title"), installText_);
    if (picked.empty()) return;
    const std::filesystem::path install =
        game_files::installAround(std::filesystem::path(std::u8string(picked.begin(), picked.end())));
    notTheGame_ = install.empty();
    if (notTheGame_) return;
    useInstall(install);
    // The home page reads spell names from it too
    auto& cache = SettingsCache::instance();
    cache.get().gameFolder = installText_;
    cache.markDirty();
}

bool ArtSetupPage::render(ImVec2 min, ImVec2 max) {
    const float s = awlui::Scale();
    const float width = std::min(max.x - min.x, kWidth * s);
    awlui::MoveTo(ImVec2(min.x + (max.x - min.x - width) * 0.5f, min.y + 24.0f * s));
    awlui::BeginArea("##artsetup", ImVec2(width, max.y - min.y - 24.0f * s), ImVec2(0.0f, 0.0f), true);

    if (wasRunning_ && !job_.running()) {
        outcome_ = job_.report();
        if (!outcome_.why.empty()) AWOW_LOG_ERROR("PREVIEW", "Setting up: " + outcome_.why);
        if (outcome_.wrong) AWOW_LOG_ERROR("PREVIEW", "Setting up: " + std::to_string(outcome_.wrong) + " packs didn't match");
    }
    wasRunning_ = job_.running();

    bool leave = false;
    awlui::Heading(L("preview.setup_title"));
    awlui::Gap(T::SpaceS);
    if (wasRunning_) {
        const ArtSetup::Progress now = job_.progress();
        const std::string text = now.total == 0 ? L("preview.setup_reading") : LF("preview.setup_progress", now.encounter.c_str(), static_cast<int>(now.done), static_cast<int>(now.total));
        const float part = now.total == 0 ? -1.0f : static_cast<float>(now.done) / static_cast<float>(now.total);
        if (awlui::ProgressCard(L("preview.setup_working"), text.c_str(), part, L("preview.setup_stop"))) job_.stop();
    } else {
        if (started_) {
            leave = renderOutcome();
        } else {
            awlui::Hint(L("preview.setup_body"));
        }
        awlui::Gap(T::SpaceL);
        renderChoices(width - 12.0f * s);
    }
    awlui::EndArea();
    return leave;
}

std::string ArtSetupPage::room() const {
    return cleanup::formatBytes(job_.packBytes(static_cast<size_t>(quality_)));
}

void ArtSetupPage::renderChoices(float width) {
    const float s = awlui::Scale();
    awlui::PathRowSpec folder;
    folder.label = L("preview.setup_folder");
    folder.path = installText_.c_str();
    folder.emptyText = L("preview.setup_no_folder");
    folder.buttonLabel = L("preview.setup_choose");
    if (notTheGame_) {
        folder.detail = L("preview.setup_not_the_game");
        folder.detailColour = T::Danger;
    }
    if (awlui::PathRow("##game", folder, width)) chooseFolder();

    if (!install_.empty()) {
        const std::string& build = job_.recipes().front().build();
        const bool same = product_ >= 0 && products_[product_].version == build;
        const std::string hint = products_.empty() ? L("preview.setup_no_version") : LF("preview.setup_other_version", build.c_str());
        awlui::PushId("##version");
        awlui::FormRowSpec row;
        row.label = L("preview.setup_version");
        if (!same) row.hint = hint.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        if (!versions_.empty()) {
            std::vector<const char*> names;
            for (const std::string& v : versions_) names.push_back(v.c_str());
            awlui::Combo("##product", &product_, names.data(), static_cast<int>(names.size()));
        }
        awlui::EndRowValue();
        awlui::PopId();
    }

    {
        std::vector<const char*> names;
        const size_t count = std::min(job_.recipes().front().qualities().size(), kQualityKeys.size());
        for (size_t i = 0; i < count; ++i) names.push_back(L(kQualityKeys[i]));
        const std::string hint = LF("preview.setup_room", room().c_str());
        awlui::PushId("##quality");
        awlui::FormRowSpec row;
        row.label = L("preview.setup_quality");
        row.hint = hint.c_str();
        const awlui::FormRowFrame frame = awlui::FormRow(row, width);
        awlui::BeginRowValue(frame);
        awlui::SegmentedChoice("##size", names.data(), static_cast<int>(names.size()), &quality_);
        awlui::EndRowValue();
        awlui::PopId();
    }

    awlui::Gap(16.0f * s);
    awlui::BeginDisabled(product_ < 0);
    const bool again = started_ && outcome_.made > 0;
    if (awlui::Button(L(again ? "preview.setup_again" : "preview.setup_start"),
                      again ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Primary)) {
        started_ = wasRunning_ = true;
        job_.start(install_, products_[product_], static_cast<size_t>(quality_), packs_);
    }
    awlui::EndDisabled();
}

// What came of it, the worst first. True when the player goes on to the previews.
bool ArtSetupPage::renderOutcome() {
    const auto files = [&](ReadResult r) { return outcome_.files[static_cast<size_t>(r)]; };
    const auto say = [](Status status, const std::string& text) {
        awlui::Banner(status, text.c_str());
        awlui::Gap(T::SpaceS);
    };
    switch (outcome_.problem) {
        case ArtSetup::Problem::NoRoom:
            say(Status::Error, LF("preview.setup_no_room", room().c_str()));
            break;
        case ArtSetup::Problem::Unreadable: say(Status::Error, L("preview.setup_unreadable")); break;
        case ArtSetup::Problem::CantSave: say(Status::Error, LF("preview.setup_cant_save", utf8(packs_).c_str())); break;
        case ArtSetup::Problem::None: break;
    }
    if (outcome_.wrong) say(Status::Error, LF("preview.setup_wrong", outcome_.wrong));
    if (files(ReadResult::Damaged)) say(Status::Warning, LF("preview.setup_damaged", files(ReadResult::Damaged)));
    if (outcome_.notInGame) say(Status::Warning, LF("preview.setup_not_in_game", outcome_.notInGame));
    if (const uint32_t some = files(ReadResult::NotInGame) + files(ReadResult::NotInstalled) + files(ReadResult::Encrypted)) {
        say(Status::Info, LF("preview.setup_some_missing", some));
    }
    if (outcome_.stopped) say(Status::Info, LF("preview.setup_stopped", outcome_.made, static_cast<int>(job_.recipes().size())));
    else if (outcome_.made) say(Status::Success, LF("preview.setup_done", outcome_.made));
    return outcome_.made > 0 && awlui::Button(L("preview.setup_open"), awlui::ButtonVariant::Primary);
}

#if AWOWLAB_UI_CAPTURE
void ArtSetupPage::showForCapture(const game_files::ArtSetup::Report& report) {
    outcome_ = report;
    started_ = true;
}
#endif

}  // namespace ability_preview

#include "UI/Panels/WarcraftLogs/ReportStrip.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Auth/Site.h"
#include "Auth/UserOAuthClient.h"
#include "Core/UnifiedSettings.h"
#include "Core/LocalizationManager.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

namespace T = awlui::theme;
using awlui::TextRole;

struct ReportStrip::AuthTask {
    std::mutex mutex;
    bool done = false;
    warcraftlogs::AuthResult result;
};

namespace {

constexpr int kSignInSeconds = 120;

// User points per hour by Archon (WarcraftLogs) subscription tier. The tier
// names are Archon's own and stay in English.
struct PointsTier {
    const char* name;  // nullptr for no subscription
    int pointsPerHour;
};
constexpr PointsTier kPointsTiers[] = {
    {nullptr, 100},
    {"Silver", 250},
    {"Gold", 400},
    {"Platinum", 800},
};

}  // namespace

ReportStrip::ReportStrip() {
    loadPersistedToken();
}

ReportStrip::~ReportStrip() = default;

// --- Links ---------------------------------------------------------------------

void ReportStrip::setLink(const std::string& text) {
    text_ = awlui::format::trimmed(text);
    link_ = awow::parseReportLink(text_);
    if (link_.china) warcraftlogs::site::useChina();
    saved_ = !link_.code.empty() && isSaved_ && isSaved_(link_);
    fightText_[0] = '\0';
    if (link_.fight > 0) std::snprintf(fightText_, sizeof(fightText_), L("wcl.fight_n"), link_.fight);
}

bool ReportStrip::submit(const std::string& text) {
    const bool sameLink = isOpen() && awlui::format::trimmed(text) == text_;
    setLink(text);
    if (link_.problem != Problem::None) {
        state_ = State::Invalid;
        return false;
    }
    // Signed in, or Enter a second time on the signed-out strip: load, or sign in for it
    const bool again = sameLink && (state_ == State::SignedOut || state_ == State::Ready);
    if (signedIn() || (again && saved_)) {
        startLoad(signedIn());
        return true;
    }
    if (again) {
        startAuthentication();
        return false;
    }
    if (state_ != State::Waiting) state_ = State::SignedOut;
    return false;
}

void ReportStrip::edited(const std::string& text) {
    if (state_ != State::Invalid && state_ != State::Ready && state_ != State::SignedOut) return;
    setLink(text);
    if (link_.problem != Problem::None) {
        state_ = State::Invalid;
    } else {
        state_ = signedIn() ? State::Ready : State::SignedOut;
    }
}

void ReportStrip::openEmpty() {
    fieldBuffer_[0] = '\0';
    text_.clear();
    link_ = Link{};
    saved_ = false;
    state_ = State::Empty;
}

void ReportStrip::openFailed(const awow::WclLoadFailure& failure) {
    setLink(failure.url);
    message_ = failure.message;
    switch (failure.kind) {
        case awow::WclFailure::SignIn: state_ = State::SignInRefused; break;
        case awow::WclFailure::Points: state_ = State::PointsSpent; break;
        case awow::WclFailure::Report: state_ = State::ReportFailed; break;
        case awow::WclFailure::None: state_ = State::Closed; break;
    }
}

void ReportStrip::close() {
    state_ = State::Closed;
    message_.clear();
}

void ReportStrip::startLoad(bool withToken) {
    load_ = Load{};
    load_.url = text_;
    if (withToken && signedIn()) {
        load_.useUserAuth = true;
        load_.accessToken = accessToken_;
    }
    state_ = State::Closed;
}

// --- Drawing ---------------------------------------------------------------------

bool ReportStrip::render(ImVec2 min, ImVec2 max, float margin, float contentX) {
    pollAuthentication();
    if (pendingLoad_) {
        pendingLoad_ = false;
        return true;
    }
    if (state_ == State::Closed) return false;
    const float s = awlui::Scale();

    awlui::StripContent content;
    content.caption = L("wcl.strip_label");
    content.contentX = contentX;
    content.closeTooltip = L("btn.close");
    if (state_ != State::Empty && !link_.code.empty()) {
        content.code = link_.code.c_str();
        if (fightText_[0]) content.codeDetail = fightText_;
    } else if (state_ == State::Invalid && !text_.empty()) {
        // The text as pasted, so the reader can see what was wrong with it
        content.code = text_.c_str();
    }

    awlui::StripButton buttons[2];
    int primary = -1;    // the button Enter presses
    const ImVec4* edge = nullptr;
    std::string status;
    switch (state_) {
        case State::Empty:
        case State::Closed:
            break;
        case State::Ready:
            status = L("wcl.ready");
            buttons[0] = {L("wcl.load"), awlui::ButtonVariant::Primary, "Enter"};
            content.buttonCount = 1;
            primary = 0;
            break;
        case State::SignedOut:
            content.hint = L("common.points");
            if (saved_) {
                status = L("wcl.signed_out_saved");
                buttons[0] = {L("wcl.sign_in"), awlui::ButtonVariant::Secondary};
                buttons[1] = {L("wcl.load"), awlui::ButtonVariant::Primary, "Enter"};
                content.buttonCount = 2;
                primary = 1;
            } else {
                status = L("wcl.sign_in_to_load");
                buttons[0] = {L("wcl.sign_in"), awlui::ButtonVariant::Primary, "Enter"};
                content.buttonCount = 1;
                primary = 0;
            }
            break;
        case State::Waiting: {
            status = L("wcl.waiting");
            content.spinner = true;
            const int left = std::max(0, kSignInSeconds - static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(
                                                              std::chrono::steady_clock::now() - authStarted_).count()));
            if (left != countdownShown_) {
                countdownShown_ = left;
                std::snprintf(countdown_, sizeof(countdown_), "%d:%02d", left / 60, left % 60);
            }
            content.figure = countdown_;
            buttons[0] = {L("wcl.stop_waiting"), awlui::ButtonVariant::Ghost};
            buttons[1] = {L("wcl.load_public"), awlui::ButtonVariant::Secondary};
            content.buttonCount = saved_ ? 2 : 1;
            break;
        }
        case State::SignInRefused:
            status = L("wcl.err_sign_in");
            content.statusColour = T::Danger;
            edge = &T::Danger;
            buttons[0] = {L("wcl.sign_in_again"), awlui::ButtonVariant::Primary};
            content.buttonCount = 1;
            break;
        case State::PointsSpent:
            status = message_.empty() ? L("wcl.user_points_spent_unknown") : message_;
            content.statusColour = T::Warn;
            content.hint = L("common.points");
            edge = &T::Warn;
            buttons[0] = {L("wcl.load_anyway"), awlui::ButtonVariant::Secondary};
            content.buttonCount = 1;
            break;
        case State::ReportFailed:
            status = LF("wcl.err_report", message_.c_str());
            content.statusColour = T::Danger;
            edge = &T::Danger;
            buttons[0] = {L("common.try_again"), awlui::ButtonVariant::Secondary};
            content.buttonCount = 1;
            break;
        case State::SignInFailed:
            status = message_.empty() ? std::string(L("wcl.err_sign_in_timeout"))
                                      : LF("wcl.err_sign_in_failed", message_.c_str());
            content.statusColour = T::Danger;
            edge = &T::Danger;
            if (saved_) {
                buttons[0] = {L("wcl.load_public"), awlui::ButtonVariant::Secondary};
                buttons[1] = {L("wcl.sign_in"), awlui::ButtonVariant::Secondary};
                content.buttonCount = 2;
            } else {
                buttons[0] = {L("wcl.sign_in"), awlui::ButtonVariant::Secondary};
                content.buttonCount = 1;
            }
            break;
        case State::Invalid:
            content.statusColour = T::Warn;
            edge = &T::Warn;
            switch (link_.problem) {
                case Problem::Short: status = LF("wcl.err_short", link_.length); break;
                case Problem::Long: status = LF("wcl.err_long", link_.length); break;
                case Problem::BadChar: {
                    const char bad[2] = {link_.badChar, '\0'};
                    status = LF("wcl.err_char", bad);
                    break;
                }
                default: status = L("wcl.err_no_report"); break;
            }
            break;
    }
    content.buttons = buttons;
    if (!status.empty()) content.status = status.c_str();

    awlui::BarStrip(min, max, edge);
    const awlui::StripResult result = awlui::StripLine("##report_strip", min, max, margin, content);

    // The narrow window's strip holds the paste field itself
    bool loadNow = false;
    if (state_ == State::Empty) {
        const float right = max.x - margin - T::ControlHeight * s - 16.0f * s;
        awlui::MoveTo(ImVec2(contentX - 34.0f * s, (min.y + max.y) * 0.5f - T::ControlHeight * s * 0.5f));
        if (awlui::JustOpened() || fieldBuffer_[0] == '\0') awlui::FocusNext();
        if (awlui::PasteField("##strip_paste", fieldBuffer_, sizeof(fieldBuffer_), L("home.wcl_hint"),
                              std::max(right - (contentX - 34.0f * s), 120.0f * s))) {
            loadNow = submit(fieldBuffer_);
        }
    }

    if (result.hintHovered && awlui::BeginRichTooltipNow()) {
        pointsTooltipBody();
        awlui::EndRichTooltip();
    }

    const bool enter = primary >= 0 && awlui::EnterPressed();
    const int pressed = enter ? primary : result.pressed;
    if (result.closed) {
        // Closing doesn't stop a sign-in under way; it finishes in the background
        close();
        return false;
    }
    if (pressed < 0) return loadNow;

    switch (state_) {
        case State::Ready:
        case State::PointsSpent:
        case State::ReportFailed:
            startLoad(true);
            return true;
        case State::SignedOut:
            if (pressed == 0) {
                startAuthentication();
                return false;
            }
            startLoad(false);
            return true;
        case State::Waiting:
            if (pressed == 0) {
                // Stop listening; the browser tab can be closed
                authTask_.reset();
                state_ = link_.code.empty() ? State::Closed : State::SignedOut;
                return false;
            }
            authTask_.reset();
            startLoad(false);
            return true;
        case State::SignInRefused:
            startAuthentication();
            return false;
        case State::SignInFailed:
            if (content.buttonCount == 2 && pressed == 0) {
                startLoad(false);
                return true;
            }
            startAuthentication();
            return false;
        default:
            return false;
    }
}

void ReportStrip::pointsTooltipBody() {
    const float s = awlui::Scale();
    awlui::PushWrapWidth(360.0f * s);
    awlui::Text(TextRole::Body, "%s", L("wcl.points_intro"));
    awlui::Gap(8.0f * s);

    const float rowH = 22.0f * s;
    const awlui::MiniTableColumn perMinute[] = {{L("wcl.points_col_per_minute"), 300.0f * s}};
    awlui::MiniTableHeader(perMinute, 1, rowH);
    char value[32];
    std::snprintf(value, sizeof(value), "~%.0f", awow::kRaidPointsPerMinute);
    const char* raid[] = {value};
    awlui::MiniTableRow(L("common.raid"), raid, perMinute, 1, true, rowH);
    std::snprintf(value, sizeof(value), "~%.1f", awow::kMythicPlusPointsPerMinute);
    const char* mplus[] = {value};
    awlui::MiniTableRow(L("common.mythic_plus"), mplus, perMinute, 1, true, rowH);
    awlui::Gap(8.0f * s);

    const awlui::MiniTableColumn perHour[] = {{L("wcl.points_col_per_hour"), 300.0f * s}};
    awlui::MiniTableHeader(perHour, 1, rowH);
    for (const auto& tier : kPointsTiers) {
        std::snprintf(value, sizeof(value), "%d", tier.pointsPerHour);
        const char* values[] = {value};
        awlui::MiniTableRow(tier.name ? tier.name : L("wcl.points_tier_none"), values, perHour, 1, true, rowH);
    }
    awlui::Gap(8.0f * s);
    awlui::Text(TextRole::Body, "%s", L("wcl.points_shared"));
    awlui::Text(TextRole::Muted, "%s", L("wcl.points_third_party"));
    awlui::PopWrapWidth();
}

// --- Sign-in ---------------------------------------------------------------------

void ReportStrip::signIn() {
    if (text_.empty() || link_.problem != Problem::None) {
        link_ = Link{};
        saved_ = false;
        text_.clear();
    }
    startAuthentication();
}

void ReportStrip::signOut() {
    authTask_.reset();
    forgetToken();
    accessToken_.clear();
    if (state_ == State::Ready) state_ = State::SignedOut;
}

void ReportStrip::startAuthentication() {
    state_ = State::Waiting;
    message_.clear();
    authStarted_ = std::chrono::steady_clock::now();
    countdownShown_ = -1;
    if (authTask_) return;   // one already under way

    // The worker owns its own client and only touches the shared task, so
    // nothing here has to outlive the strip. The client has no way to abort
    // the wait, so stopping just stops listening for it.
    auto task = std::make_shared<AuthTask>();
    authTask_ = task;
    std::thread([task]() {
        warcraftlogs::UserOAuthClient client;
        auto result = client.authenticate([](const std::string&) {}, kSignInSeconds);
        std::lock_guard<std::mutex> lock(task->mutex);
        task->result = std::move(result);
        task->done = true;
    }).detach();
}

void ReportStrip::pollAuthentication() {
    if (!authTask_) return;
    warcraftlogs::AuthResult result;
    {
        std::lock_guard<std::mutex> lock(authTask_->mutex);
        if (!authTask_->done) return;
        result = std::move(authTask_->result);
    }
    authTask_.reset();

    if (result.success) {
        accessToken_ = result.accessToken;
        savePersistedToken(result.expiresAt);
        // Signing in was for this link: load it now
        if (state_ == State::Waiting && !link_.code.empty()) {
            startLoad(true);
            pendingLoad_ = true;
        } else if (state_ == State::Waiting) {
            state_ = State::Closed;
        }
        return;
    }
    accessToken_.clear();
    if (state_ != State::Waiting) return;   // nobody is looking at it
    const bool timedOut = std::chrono::steady_clock::now() - authStarted_ >=
                          std::chrono::seconds(kSignInSeconds - 2);
    message_ = timedOut                                     ? std::string()
               : awow::isConnectionError(result.errorMessage) ? std::string(L("wcl.err_no_answer"))
                                                              : result.errorMessage;
    state_ = State::SignInFailed;
}

void ReportStrip::loadPersistedToken() {
    const auto settings = WclSettings::readFrom(SettingsCache::instance().get());
    accessToken_ = settings.accessToken;
}

void ReportStrip::savePersistedToken(std::chrono::system_clock::time_point expiry) {
    if (accessToken_.empty()) return;
    auto& cache = SettingsCache::instance();
    auto settings = WclSettings::readFrom(cache.get());
    settings.accessToken = accessToken_;
    settings.tokenExpiresAt = static_cast<int64_t>(std::chrono::system_clock::to_time_t(expiry));
    settings.writeTo(cache.get());
    cache.markDirty();
    // A sign-in is worth saving at once
    cache.forceSave();
}

void ReportStrip::forgetToken() {
    auto& cache = SettingsCache::instance();
    auto settings = WclSettings::readFrom(cache.get());
    settings.accessToken.clear();
    settings.tokenExpiresAt = 0;
    settings.writeTo(cache.get());
    cache.markDirty();
}

#if AWOWLAB_UI_CAPTURE
void ReportStrip::showForCapture(State state, const std::string& text, const std::string& message) {
    if (state == State::Empty) {
        openEmpty();
        return;
    }
    setLink(text);
    message_ = message;
    state_ = state;
    if (state == State::Waiting) {
        authStarted_ = std::chrono::steady_clock::now() - std::chrono::seconds(18);
        countdownShown_ = -1;
    }
}
#endif

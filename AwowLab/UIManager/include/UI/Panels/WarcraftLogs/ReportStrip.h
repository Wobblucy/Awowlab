#pragma once

#include <imgui.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include "Core/ReportLink.h"
#include "Core/Settings/WclSettings.h"

// The WarcraftLogs report strip under the home page's command bar. A pasted
// link opens it when there is something to say before loading: not signed
// in, waiting on the browser sign-in, a link that isn't a report, or why the
// last load failed. A valid link while signed in loads at once without it.
class ReportStrip {
public:
    enum class State {
        Closed,
        Empty,          // narrow window: the strip holds the paste field
        Ready,          // signed in, Enter or the button loads
        SignedOut,
        Waiting,        // the browser sign-in is open
        SignInRefused,  // WarcraftLogs turned the stored sign-in down
        PointsSpent,
        ReportFailed,
        SignInFailed,   // the browser round trip didn't finish
        Invalid,
    };

    using Link = awow::ReportLink;
    using Problem = awow::ReportLink::Problem;

    // A load the page should start
    struct Load {
        std::string url;
        std::string accessToken;
        bool useUserAuth = false;
    };

    ReportStrip();
    ~ReportStrip();
    ReportStrip(const ReportStrip&) = delete;
    ReportStrip& operator=(const ReportStrip&) = delete;

    // Whether a link's report, and its fight if it names one, is on this PC.
    // Only those load without a sign-in: WarcraftLogs answers nobody else.
    void setSavedReports(std::function<bool(const Link&)> isSaved) { isSaved_ = std::move(isSaved); }

    // A link from the paste field, on Enter or paste. Returns true when it
    // should load now; load() has it.
    bool submit(const std::string& text);
    // The paste field changed while the strip is open
    void edited(const std::string& text);
    // The narrow window's link button: the strip with a field in it
    void openEmpty();
    // The last load failed; say why, with the link put back
    void openFailed(const awow::WclLoadFailure& failure);
    void close();

    [[nodiscard]] bool isOpen() const noexcept { return state_ != State::Closed; }
    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const Load& load() const noexcept { return load_; }

    // Draws the strip in [min, max] while it is open; call it every frame, as
    // it also finishes a sign-in. contentX is where the report code starts
    // (under the pasted link's text). Returns true when it should load now.
    bool render(ImVec2 min, ImVec2 max, float margin, float contentX);

    // Account state, for the footer
    [[nodiscard]] bool signedIn() const noexcept { return !accessToken_.empty(); }
    [[nodiscard]] bool waiting() const noexcept { return authTask_ != nullptr; }
    void signIn();
    void signOut();

    // Called after a WarcraftLogs query is refused for its sign-in
    static void forgetToken();

    // The points table, inside a tooltip the caller has begun
    static void pointsTooltipBody();

#if AWOWLAB_UI_CAPTURE
    // Shows a state with made-up content, for the capture tool
    void showForCapture(State state, const std::string& text, const std::string& message);
#endif

private:
    void setLink(const std::string& text);
    void startLoad(bool withToken);
    void startAuthentication();
    void pollAuthentication();
    void loadPersistedToken();
    void savePersistedToken(std::chrono::system_clock::time_point expiry);

    State state_ = State::Closed;
    std::string text_;          // the link as pasted
    Link link_;
    std::function<bool(const Link&)> isSaved_;
    bool saved_ = false;        // isSaved_ for the link
    std::string message_;       // a failure's own text, shown in quotes
    char fieldBuffer_[512] = {};
    char fightText_[32] = {};
    Load load_;
    std::string accessToken_;

    // Sign-in in flight on a worker thread. The browser round trip can take
    // up to two minutes, so it must not run on the UI thread. Shared with
    // the worker so the strip can go away while it is still waiting.
    struct AuthTask;
    std::shared_ptr<AuthTask> authTask_;
    std::chrono::steady_clock::time_point authStarted_;
    int countdownShown_ = -1;
    char countdown_[8] = {};
    bool pendingLoad_ = false;   // a sign-in finished for the link; load it
};

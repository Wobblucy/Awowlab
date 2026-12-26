#pragma once

#include <cstdint>
#include <string>

#include "../UnifiedSettings.h"

/**
 * WarcraftLogs values stored in the shared settings file.
 *
 * The shared UnifiedSettings code has no fields for these; they ride in
 * AllSettings::extraValues under the same entry names older builds wrote
 * ("wclTokenExpiresAt", ...), so existing settings files keep working and
 * overlay-only builds carry the values through untouched.
 *
 * The OAuth access token gets extra care: the settings file key ships in
 * the open-source overlay, so anything in the file is readable. The token
 * is therefore wrapped with the Windows user-account key (DPAPI) before it
 * goes into the file, under the "wclAccessTokenProtected" entry. Older
 * builds wrote it as plain text under "wclAccessToken"; readFrom still
 * accepts that, and writeTo drops the plain entry once the protected one
 * exists. The expiry timestamp is not a secret and stays an ordinary entry.
 *
 * Main-app only - none of this compiles into the standalone overlay.
 */
struct WclSettings {
    // OAuth token
    std::string accessToken;
    int64_t tokenExpiresAt = 0;

    /** Parse the WCL entries out of a loaded settings snapshot. */
    static WclSettings readFrom(const UnifiedSettings::AllSettings& settings);

    /** Write these values into the settings snapshot for the next save. */
    void writeTo(UnifiedSettings::AllSettings& settings) const;
};

namespace awow {

/**
 * Why the last WarcraftLogs load failed, set where it failed and read once by
 * the home page, which reopens its report strip with the link put back.
 * Runtime-only.
 */
enum class WclFailure { None, SignIn, Points, Report };
struct WclLoadFailure {
    WclFailure kind = WclFailure::None;
    std::string url;       // the link or report code that was being loaded
    std::string message;   // the points notice, or the server's own words
};
WclLoadFailure& wclLoadFailure();

/**
 * What a failed WarcraftLogs request's error says. Report queries carry
 * @onlySpendUserPoints, so WarcraftLogs refuses them once the signed-in user's
 * points for the hour are spent; a 429 from its per-second throttle looks the
 * same, but on a report query spent points are far likelier. A sign-in error
 * is a 401 or a refused token.
 */
bool isUserPointsError(const std::string& error);
bool isSignInError(const std::string& error);

// Whether WarcraftLogs couldn't be reached or stopped answering.
bool isConnectionError(const std::string& error);

/**
 * Estimated user points to load a whole fight from WarcraftLogs, at least 1.
 * Cost follows the number of events, so it is charged per minute: about 7 a
 * minute for raids and 1.5 for Mythic+ (measured 2026-10-31 on a 10-minute
 * 20-player Mythic kill and a 29-minute +24 key).
 */
inline constexpr double kRaidPointsPerMinute = 7.0;
inline constexpr double kMythicPlusPointsPerMinute = 1.5;
int estimateFightPoints(int64_t durationMs, bool mythicPlus);

/**
 * Points spent this hour as far as AwowLab knows. WarcraftLogs only says
 * whether a user has points left, never how many, so this adds up the
 * estimates of what AwowLab loaded; other sites the user signs in to spend
 * from the same pool. Zero once the reset time has passed.
 */
struct WclPointUsage {
    int used = 0;
    int64_t resetsAt = 0;  // unix seconds, 0 when not known
};
WclPointUsage wclPointUsage(int64_t now);

/** Add a load's estimate. Starts an hour-long window if none is known. */
void addWclPointUsage(int points, int64_t now);

/** Record WarcraftLogs' own reset time for the user's points (unix seconds). */
void setWclPointsResetAt(int64_t resetAt, int64_t now);

/**
 * One-time upgrade for settings files written by older builds: if a
 * plain-text WCL token is still in the cached settings, rewrite it
 * DPAPI-protected and save so the plain entry leaves the file for good.
 * Call once at startup, right after the settings cache loads.
 */
void moveWclTokenToProtectedStorage();

} // namespace awow

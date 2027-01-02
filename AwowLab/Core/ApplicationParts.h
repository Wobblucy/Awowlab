#pragma once
// What the application's flows share: Application.cpp, Application_WarcraftLogs.cpp and Application_Planner.cpp
#include <cstdint>
#include <string>

#include "Core/ReplayNavigation.h"
#include "UIManager/include/Core/UIManager.h"

struct ExtractedData;

namespace app_parts {

// Report data cached on disk, relative to the working directory
constexpr const char* kWclCacheDir = "./wcl_cache";

// Home wins if more than one was asked for in the same frame
awow::ReplayExit replayExitReason(const UIManager& ui);

std::string reportFightUrl(const std::string& reportCode, int32_t fightId);

// No expiry check: a stale token surfaces as a failed request, which is
// where the sign-in prompt belongs.
std::string storedWclAccessToken();

// Snapshot export, the same from every view that can save one
SnapshotSaveResult exportSnapshot(const ExtractedData* data,
                                  const std::vector<Annotation>& annotations,
                                  const std::vector<AutoAnnotationTrigger>& triggers,
                                  const std::vector<CachedAnnotationEvent>& cachedEvents,
                                  int32_t startTimeMs,
                                  int32_t endTimeMs);

}  // namespace app_parts

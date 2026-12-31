#pragma once

#include <string>

namespace awow {

// Where the tools (season baselines, packages for AI) write their files, as
// UTF-8: the folder the user chose, else Documents\AwowLab. Not created here;
// a run makes it when it first writes.
std::string toolsFolder();

// Where the snapshot save dialog first opens: Documents\AwowLab\Snapshots,
// made if it isn't there yet. UTF-8.
std::string snapshotsFolder();

// Where settings files are saved and first looked for:
// Documents\AwowLab\Settings, made if it isn't there yet. UTF-8.
std::string settingsBackupFolder();

// Where browsers put what is downloaded. UTF-8, empty when Windows doesn't say.
std::string downloadsFolder();

}  // namespace awow

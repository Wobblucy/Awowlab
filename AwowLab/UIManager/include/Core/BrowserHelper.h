#pragma once

#include <cstdint>
#include <string>

namespace BrowserHelper {
    // Open a URL in the default browser
    void openUrl(const std::string& url);

    // Open Wowhead spell page in the default browser
    void openWowheadSpell(uint32_t spellId);

    // Open the folder holding a file, with the file selected. `path` is UTF-8.
    void showInFolder(const std::string& path);

    // Open a file with whatever this PC opens its kind with. `path` is UTF-8.
    void openFile(const std::string& path);
}

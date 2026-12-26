#pragma once

#include <string>

namespace awow {

// A WarcraftLogs report link or bare code, as pasted. Either the code is
// set, or problem says what is wrong with it.
struct ReportLink {
    enum class Problem { None, NoReport, Short, Long, BadChar };

    std::string code;      // the 16-character report code
    int fight = 0;         // a fight the link names ("?fight=12"), 0 when none
    bool china = false;    // copied from cn.warcraftlogs.com
    Problem problem = Problem::None;
    int length = 0;        // the code's length, for Short and Long
    char badChar = 0;      // for BadChar
};

ReportLink parseReportLink(const std::string& text);

}  // namespace awow

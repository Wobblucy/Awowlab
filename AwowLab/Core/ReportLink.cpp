#include "Core/ReportLink.h"

#include <cctype>
#include <cstdlib>

namespace awow {

ReportLink parseReportLink(const std::string& text) {
    ReportLink link;
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        link.problem = ReportLink::Problem::NoReport;
        return link;
    }
    const std::string input = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);

    std::string code;
    const bool isUrl = input.find("warcraftlogs.com") != std::string::npos || input.rfind("http://", 0) == 0 ||
                       input.rfind("https://", 0) == 0;
    if (isUrl) {
        const size_t reports = input.find("/reports/");
        if (reports == std::string::npos || reports + 9 >= input.size()) {
            link.problem = ReportLink::Problem::NoReport;
            return link;
        }
        const size_t start = reports + 9;
        size_t end = input.find_first_of("?#/", start);
        if (end == std::string::npos) end = input.size();
        code = input.substr(start, end - start);
        link.china = input.find("cn.warcraftlogs.com") < reports;
        // "?fight=12" or "#fight=12" names a fight
        const size_t fight = input.find("fight=", end);
        if (fight != std::string::npos) link.fight = std::atoi(input.c_str() + fight + 6);
    } else {
        code = input;
    }

    if (code.empty()) {
        link.problem = ReportLink::Problem::NoReport;
        return link;
    }
    for (char c : code) {
        // Words, or another alphabet: no code with a slip in it, and nothing one could show of it
        if (c <= ' ' || c > '~') {
            link.problem = ReportLink::Problem::NoReport;
            return link;
        }
    }
    for (char c : code) {
        if (!std::isalnum(static_cast<unsigned char>(c))) {
            link.problem = ReportLink::Problem::BadChar;
            link.badChar = c;
            return link;
        }
    }
    link.length = static_cast<int>(code.size());
    if (code.size() < 16) {
        link.problem = ReportLink::Problem::Short;
    } else if (code.size() > 16) {
        link.problem = ReportLink::Problem::Long;
    } else {
        link.code = code;
    }
    return link;
}

}  // namespace awow

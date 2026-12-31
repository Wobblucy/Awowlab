#include <catch2/catch_test_macros.hpp>

#include "Core/ReportLink.h"

using awow::parseReportLink;
using Problem = awow::ReportLink::Problem;

TEST_CASE("A report link gives its code and fight", "[report_link]") {
    const auto link = parseReportLink("  https://www.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p?fight=12&type=damage-done\n");
    CHECK(link.problem == Problem::None);
    CHECK(link.code == "aB3dE6gH9jK2mN4p");
    CHECK(link.fight == 12);

    const auto hash = parseReportLink("https://www.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p#fight=3");
    CHECK(hash.code == "aB3dE6gH9jK2mN4p");
    CHECK(hash.fight == 3);

    const auto plain = parseReportLink("https://www.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p");
    CHECK(plain.code == "aB3dE6gH9jK2mN4p");
    CHECK(plain.fight == 0);
}

TEST_CASE("A link from the Chinese site is known as one", "[report_link]") {
    const auto cn = parseReportLink("https://cn.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p?fight=12");
    CHECK(cn.china);
    CHECK(cn.code == "aB3dE6gH9jK2mN4p");
    CHECK(cn.fight == 12);
    CHECK_FALSE(parseReportLink("https://www.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p").china);
    CHECK_FALSE(parseReportLink("https://ko.warcraftlogs.com/reports/aB3dE6gH9jK2mN4p").china);
    CHECK_FALSE(parseReportLink("aB3dE6gH9jK2mN4p").china);
}

TEST_CASE("A bare report code is taken as is", "[report_link]") {
    const auto link = parseReportLink("aB3dE6gH9jK2mN4p");
    CHECK(link.problem == Problem::None);
    CHECK(link.code == "aB3dE6gH9jK2mN4p");
}

TEST_CASE("Report links that can't load say why", "[report_link]") {
    CHECK(parseReportLink("").problem == Problem::NoReport);
    CHECK(parseReportLink("https://www.warcraftlogs.com/character/eu/silvermoon/kirrow").problem == Problem::NoReport);
    CHECK(parseReportLink("https://www.warcraftlogs.com/reports/").problem == Problem::NoReport);

    const auto shortCode = parseReportLink("https://www.warcraftlogs.com/reports/aB3dE6gH9jK");
    CHECK(shortCode.problem == Problem::Short);
    CHECK(shortCode.length == 11);

    const auto longCode = parseReportLink("aB3dE6gH9jK2mN4pX");
    CHECK(longCode.problem == Problem::Long);
    CHECK(longCode.length == 17);

    const auto bad = parseReportLink("aB3dE6gH9-K2mN4p");
    CHECK(bad.problem == Problem::BadChar);
    CHECK(bad.badChar == '-');
    CHECK(bad.code.empty());

    // Words and other alphabets hold no single wrong character one could point at
    CHECK(parseReportLink("hello there").problem == Problem::NoReport);
    CHECK(parseReportLink("\xEB\xA1\x9C\xEA\xB7\xB8").problem == Problem::NoReport);
}

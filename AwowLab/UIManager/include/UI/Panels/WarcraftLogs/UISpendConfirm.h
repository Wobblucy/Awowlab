#pragma once

#include <string>

namespace awow {

// Asked before a fight is downloaded from WarcraftLogs: what it costs from the
// user's points for the hour, with Download, Back and "Don't ask again". A
// fight already saved on this PC costs nothing and never asks.
class UISpendConfirm {
public:
    enum class Result { Waiting, Download, Back };

    UISpendConfirm(std::string fightName, int points, int usedThisHour);

    Result render();

    // Whether "Don't ask again" was ticked when Download was chosen
    bool dontAskAgain() const { return dontAsk_; }

private:
    std::string fightName_;
    int points_ = 0;
    int usedThisHour_ = 0;   // the app's own running estimate; 0 when unknown
    bool dontAsk_ = false;
};

} // namespace awow

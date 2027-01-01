#pragma once
#include <cmath>
#include <string>

// What the results screen says of the singer without a controller
// (src/Hooks/auto_singer.cpp).

namespace band3::auto_singer {

// "Vocals: 41,200 (93%)", or "" when nobody sang. The accuracy is floored, as
// the game's own is: 100 only for every phrase.
inline std::string ResultText(int score, double accuracy) {
    if (score <= 0) return {};
    std::string digits = std::to_string(score);
    for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) digits.insert(i, ",");
    return "Vocals: " + digits + " (" + std::to_string(static_cast<int>(std::floor(accuracy * 100))) + "%)";
}

}

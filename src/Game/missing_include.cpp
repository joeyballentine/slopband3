#include "src/Game/missing_include.h"

namespace band3::missing_include {

std::string Message(std::string_view included, std::string_view including, std::string_view game_data) {
    std::string text = "Rock Band 3 couldn't read ";
    text += included.empty() ? std::string_view("a data file") : included;
    if (!including.empty()) {
        text += ", which ";
        text += including;
        text += " includes";
    }
    text += ".\n\nThe game data folder";
    if (!game_data.empty()) {
        text += " (";
        text += game_data;
        text += ")";
    }
    text +=
        " is missing some files. Extract the whole disc image into it again, then copy the files "
        "from Title Update 5 or Rock Band 3 Deluxe over it.\n\nband3 will now close. These "
        "details are also in its log.";
    return text;
}

}  // namespace band3::missing_include

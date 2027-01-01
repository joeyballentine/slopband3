#include <doctest/doctest.h>
#include "src/Hooks/auto_singer_model.h"

using band3::auto_singer::ResultText;

TEST_CASE("the added singer's line on the results screen") {
    CHECK(ResultText(41200, 0.9375) == "Vocals: 41,200 (93%)");
    CHECK(ResultText(1234567, 1.0) == "Vocals: 1,234,567 (100%)");
    CHECK(ResultText(999, 0.9999) == "Vocals: 999 (99%)");
}

TEST_CASE("no line when nobody sang") {
    CHECK(ResultText(0, 0.0).empty());
}

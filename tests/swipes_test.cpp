// Checks the songs guests swipe on (src/Party/swipes.cpp): what makes a match,
// and who plays what in it.

#include <doctest/doctest.h>
#include <optional>
#include "src/Net/json.h"
#include "src/Party/swipes.h"

using namespace band3;
using namespace band3::party_queue;

namespace {
const auto kAnyone = [](int) { return true; };
}

TEST_CASE("A match takes enough yeses and two players on different parts") {
    Swipes s;
    s.Set("one", {1, false, Part::kGuitar});
    s.Set("one", {2, true, std::nullopt});
    CHECK_FALSE(s.Match("one", 2, 2, kAnyone));
    CHECK(s.Match("one", 2, 0, kAnyone));
    s.Set("one", {3, false, Part::kGuitar});  // the same guitar
    CHECK_FALSE(s.Match("one", 3, 2, kAnyone));
    s.Set("one", {4, false, Part::kDrums});
    CHECK(s.Match("one", 4, 2, kAnyone));
    CHECK_FALSE(s.Match("one", 5, 2, kAnyone));
    // someone who went home
    CHECK_FALSE(s.Match("one", 3, 2, [](int guest) { return guest != 4; }));
    // a change of mind
    s.Set("one", {4, false, std::nullopt});
    CHECK_FALSE(s.Match("one", 3, 2, kAnyone));
    s.SetDone("one");
    CHECK_FALSE(s.Match("one", 1, 0, kAnyone));
    CHECK_FALSE(s.Set("one", {5, true, std::nullopt}));
    CHECK_FALSE(s.Undo("one", 5));
}

TEST_CASE("What others like comes first, without what one has seen") {
    Swipes s;
    s.Set("a", {1, true, std::nullopt});
    s.Set("b", {1, true, std::nullopt});
    s.Set("b", {2, true, std::nullopt});
    s.Set("no", {1, false, std::nullopt});
    CHECK(s.Liked(3, kAnyone) == std::vector<std::string>{"b", "a"});
    CHECK(s.Liked(2, kAnyone) == std::vector<std::string>{"a"});
    CHECK(s.Undo("b", 2));
    CHECK_FALSE(s.Undo("b", 2));
    CHECK(s.Liked(2, kAnyone).size() == 2);
    s.SetDone("a");
    CHECK(s.Liked(3, kAnyone) == std::vector<std::string>{"b"});
    const auto read = json::Parse(s.ToJson());
    REQUIRE(read);
    Swipes again;
    again.Read(*read);
    CHECK(again.ToJson() == s.ToJson());
    CHECK(again.Done("a"));
    again.RemoveBy(1);
    CHECK(again.Liked(3, kAnyone).empty());
}

TEST_CASE("Parts go to whoever said so first, and singers share the harmonies") {
    const std::vector<Swipe> yes{{1, true, Part::kVocals}, {2, true, Part::kGuitar}, {3, true, Part::kVocals},
                                 {4, true, std::nullopt},  {5, true, Part::kGuitar}, {6, true, Part::kVocals}};
    const auto got = ShareParts(yes, kAllParts & ~Bit(Part::kHarm3));
    REQUIRE(got.size() == 3);
    CHECK(got[0].part == Part::kVocals);
    CHECK(got[2].guest == 3);
    CHECK(got[2].part == Part::kHarm2);
}

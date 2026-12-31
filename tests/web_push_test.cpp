// Checks the notifications band3 sends to phones (src/Net/web_push.cpp): which
// services it will send to, and its encryption against RFC 8291's example.

#include <doctest/doctest.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include "src/Net/web_push.h"

using namespace band3::net::web_push;

namespace {

// RFC 8291's appendix A, its receiver at a service band3 sends to
const Subscription kReceiver{
    "https://fcm.googleapis.com/fcm/send/abc:DEF-1",
    "BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4",
    "BTBZMqHH6r4Tts7J_aSIgg"};

template <size_t kSize>
std::array<uint8_t, kSize> Key(std::string_view text) {
    const auto bytes = FromBase64Url(text);
    REQUIRE(bytes);
    REQUIRE(bytes->size() == kSize);
    std::array<uint8_t, kSize> out;
    std::ranges::transform(*bytes, out.begin(), [](char c) { return static_cast<uint8_t>(c); });
    return out;
}

KeyPair Sender() {
    return {Key<65>("BP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A8"),
            Key<32>("yfWPiYE-n46HLnH0KqZOF1fJJU3MYrct3AELtAQ-oRw")};
}

}  // namespace

TEST_CASE("Base64url both ways") {
    const auto encode = [](std::string_view text) {
        return Base64Url({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    };
    CHECK(encode("").empty());
    CHECK(encode("f") == "Zg");
    CHECK(encode("fo") == "Zm8");
    CHECK(encode("foo") == "Zm9v");
    CHECK(encode("\xfb\xff\xfe") == "-__-");
    for (const std::string_view text : {"", "f", "fo", "foo", "foobar", "\xfb\xff\xfe"}) CHECK(FromBase64Url(encode(text)) == text);
    CHECK(FromBase64Url("Zg==") == "f");
    CHECK_FALSE(FromBase64Url("Z"));
    CHECK_FALSE(FromBase64Url("Zm+v"));
    CHECK_FALSE(FromBase64Url("Zm 9v"));
}

TEST_CASE("Only the browsers' own services are sent to") {
    const auto at = [](std::string endpoint) {
        Subscription s = kReceiver;
        s.endpoint = std::move(endpoint);
        return Valid(s);
    };
    CHECK(Valid(kReceiver));
    CHECK(at("https://updates.push.services.mozilla.com/wpush/v2/x"));
    CHECK(at("https://web.push.apple.com/QGuQ"));
    CHECK(at("https://wns2-by3p.notify.windows.com/w/?token=BQ%3d"));
    CHECK_FALSE(at("http://fcm.googleapis.com/fcm/send/x"));
    CHECK_FALSE(at("https://192.168.1.1/admin"));
    CHECK_FALSE(at("https://fcm.googleapis.com.evil.example/x"));
    CHECK_FALSE(at("https://fcm.googleapis.com@evil.example/x"));
    CHECK_FALSE(at("https://fcm.googleapis.com:8080/x"));
    CHECK_FALSE(at("https://evil.example/https://fcm.googleapis.com/"));
    CHECK_FALSE(at("https://fcm.googleapis.com/x\r\nHost: evil.example"));
    CHECK_FALSE(at(""));

    Subscription s = kReceiver;
    s.auth = "BTBZMqHH6r4Tts7J";
    CHECK_FALSE(Valid(s));
    s = kReceiver;
    s.p256dh.clear();
    CHECK_FALSE(Valid(s));
}

#ifdef _WIN32

TEST_CASE("A message is encrypted as RFC 8291's example is") {
    const auto body = Encrypt(kReceiver, "When I grow up, I want to be a watermelon", Sender(),
                              Key<16>("DGv6ra1nlYgDCS1FRnbzlw"));
    REQUIRE(body);
    CHECK(Base64Url({reinterpret_cast<const uint8_t*>(body->data()), body->size()}) ==
          "DGv6ra1nlYgDCS1FRnbzlwAAEABBBP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A_yl95bQpu6cVPTpK4Mqgkf1CXztLVBSt2Ks3oZwbuwXPXLWyouBWLVWGNWQexSgSxsj_Qulcy4a-fN");
    CHECK_FALSE(Encrypt(kReceiver, std::string(3001, 'x'), Sender(), Key<16>("DGv6ra1nlYgDCS1FRnbzlw")));
    // a point that isn't on the curve
    Subscription bad = kReceiver;
    bad.p256dh[10] = bad.p256dh[10] == 'A' ? 'B' : 'A';
    CHECK_FALSE(Encrypt(bad, "x", Sender(), Key<16>("DGv6ra1nlYgDCS1FRnbzlw")));
}

TEST_CASE("A request is signed for the service it goes to") {
    const auto value = Authorization(kReceiver.endpoint, Sender(), 1'000'000);
    REQUIRE(value);
    REQUIRE(value->starts_with("vapid t="));
    const std::string token = value->substr(8, value->find(',') - 8);
    const size_t dot = token.find('.'), last = token.rfind('.');
    CHECK(FromBase64Url(token.substr(0, dot)) == R"({"typ":"JWT","alg":"ES256"})");
    CHECK(FromBase64Url(token.substr(dot + 1, last - dot - 1)) ==
          R"({"aud":"https://fcm.googleapis.com","exp":1043200,"sub":"https://github.com/joeyballentine/slopband3"})");
    CHECK(FromBase64Url(token.substr(last + 1))->size() == 64);
    CHECK(value->ends_with(", k=" + Base64Url(Sender().public_key)));
}

TEST_CASE("The signing key is made once") {
    const auto file = std::filesystem::temp_directory_path() / "band3_web_push_test.bin";
    std::filesystem::remove(file);
    const auto made = OpenKey(file), kept = OpenKey(file);
    REQUIRE(made);
    REQUIRE(kept);
    CHECK(made->public_key == kept->public_key);
    CHECK(made->private_key == kept->private_key);
    CHECK(made->public_key[0] == 4);
    // and works
    CHECK(Authorization(kReceiver.endpoint, *made, 0));
    std::filesystem::remove(file);
}

#endif

#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Notifications to phones whose browser has given band3 leave to send them
// (Web Push, RFC 8030): each goes encrypted (RFC 8291) to the browser maker's
// service, which wakes the phone, locked or not. band3 signs its requests with
// a key of its own (VAPID, RFC 8292). The cryptography is Windows' own;
// elsewhere Open returns nothing.

namespace band3::net::web_push {

// a browser's, as its PushSubscription gives them
struct Subscription {
    std::string endpoint;  // the service's URL for this browser, which is a secret
    std::string p256dh;    // its public key, base64url
    std::string auth;      // and its secret, base64url
    bool operator==(const Subscription&) const = default;
};

// Whether band3 will send to it: an https URL of Google's, Mozilla's, Apple's or
// Microsoft's service, and keys of the right size. The endpoint comes from a
// phone, so without this it could have band3 post anywhere.
bool Valid(const Subscription& subscription);

using PublicKey = std::array<uint8_t, 65>;   // 0x04, x, y
using PrivateKey = std::array<uint8_t, 32>;
struct KeyPair {
    PublicKey public_key{};
    PrivateKey private_key{};
};

// The key band3 signs with, kept in `file` and made when there's none: a phone's
// subscription is only good for the key it was made with. It isn't tied to this
// PC, so that a game on a USB drive keeps its phones. nullopt when it can't be.
std::optional<KeyPair> OpenKey(const std::filesystem::path& file);

// the request's body (Content-Encoding: aes128gcm) for a message of up to 3000
// bytes, with a new key and salt
std::optional<std::string> Encrypt(const Subscription& to, std::string_view message);
// or with these, for a test
std::optional<std::string> Encrypt(const Subscription& to, std::string_view message, const KeyPair& sender,
                                   std::span<const uint8_t, 16> salt);
// the Authorization header's value for a request to `endpoint`
std::optional<std::string> Authorization(std::string_view endpoint, const KeyPair& key, int64_t unix_now);

enum class Result {
    kSent,
    kGone,    // the browser has taken its leave back: forget the subscription
    kFailed,
};
// Sends and waits for the service's answer. Dropped if the phone can't be
// reached in `ttl_s` seconds; `error` says why it failed.
Result Send(const Subscription& to, std::string_view message, const KeyPair& key, int ttl_s, std::string& error);

std::string Base64Url(std::span<const uint8_t> bytes);
// nullopt for anything else; padding is allowed
std::optional<std::string> FromBase64Url(std::string_view text);

}

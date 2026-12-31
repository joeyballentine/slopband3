#include "web_push.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif
#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <vector>
#include "sha256.h"

namespace band3::net::web_push {

namespace {

constexpr size_t kMaxMessage = 3000;
constexpr size_t kTagSize = 16;
// the services turn down more than a day
constexpr int64_t kSignedFor = 12 * 3600;
// who to ask about band3's requests; Apple's service needs a real https or mailto address
constexpr std::string_view kContact = "https://github.com/joeyballentine/slopband3";

constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::span<const uint8_t> Bytes(std::string_view text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}
std::string_view Text(std::span<const uint8_t> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// "https://host" of a URL; empty for any other kind, or one with a user name or port
std::string_view Origin(std::string_view url) {
    constexpr std::string_view kScheme = "https://";
    if (!url.starts_with(kScheme)) return {};
    const std::string_view origin = url.substr(0, std::min(url.find('/', kScheme.size()), url.size()));
    const std::string_view host = origin.substr(kScheme.size());
    const bool plain = !host.empty() && std::ranges::all_of(host, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
    });
    return plain ? origin : std::string_view();
}

}  // namespace

std::string Base64Url(std::span<const uint8_t> bytes) {
    std::string out;
    uint32_t bits = 0;
    int held = 0;
    for (const uint8_t byte : bytes) {
        bits = bits << 8 | byte;
        for (held += 8; held >= 6; held -= 6) out += kAlphabet[bits >> (held - 6) & 63];
    }
    if (held) out += kAlphabet[bits << (6 - held) & 63];
    return out;
}

std::optional<std::string> FromBase64Url(std::string_view text) {
    while (text.ends_with('=')) text.remove_suffix(1);
    if (text.size() % 4 == 1) return std::nullopt;
    std::string out;
    uint32_t bits = 0;
    int held = 0;
    for (const char c : text) {
        const size_t value = kAlphabet.find(c);
        if (value == std::string_view::npos) return std::nullopt;
        bits = bits << 6 | static_cast<uint32_t>(value);
        held += 6;
        if (held >= 8) out += static_cast<char>(bits >> (held -= 8));
    }
    return out;
}

bool Valid(const Subscription& subscription) {
    if (subscription.endpoint.size() > 1024) return false;
    // it goes in a request's first line
    if (!std::ranges::all_of(subscription.endpoint, [](char c) { return c > ' ' && c < 0x7F; })) return false;
    const std::string_view origin = Origin(subscription.endpoint);
    const bool known = origin == "https://fcm.googleapis.com" || origin == "https://updates.push.services.mozilla.com" ||
                       origin == "https://web.push.apple.com" || origin.ends_with(".push.apple.com") ||
                       origin.ends_with(".notify.windows.com");
    if (!known) return false;
    const auto key = FromBase64Url(subscription.p256dh), auth = FromBase64Url(subscription.auth);
    return key && key->size() == std::tuple_size_v<PublicKey> && key->front() == 4 && auth && auth->size() == 16;
}

#ifdef _WIN32

namespace {

using Digest = std::array<uint8_t, 32>;

template <typename Handle, auto kClose>
struct Owned {
    Handle handle{};
    Owned() = default;
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    ~Owned() {
        if (handle) kClose(handle);
    }
};
using Algorithm = Owned<BCRYPT_ALG_HANDLE, [](BCRYPT_ALG_HANDLE h) { BCryptCloseAlgorithmProvider(h, 0); }>;
using Key = Owned<BCRYPT_KEY_HANDLE, [](BCRYPT_KEY_HANDLE h) { BCryptDestroyKey(h); }>;
using Secret = Owned<BCRYPT_SECRET_HANDLE, [](BCRYPT_SECRET_HANDLE h) { BCryptDestroySecret(h); }>;

bool Random(std::span<uint8_t> out) {
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

Digest Hmac(std::string_view key, std::string_view data) {
    std::array<uint8_t, 64> inner{}, outer{};  // the key is never longer
    std::ranges::copy(Bytes(key), inner.begin());
    outer = inner;
    for (uint8_t& b : inner) b ^= 0x36;
    for (uint8_t& b : outer) b ^= 0x5C;
    Sha256 hash;
    hash.Update(std::span<const uint8_t>(inner));
    hash.Update(data);
    const Digest first = hash.Finish();
    hash.Update(std::span<const uint8_t>(outer));
    hash.Update(std::span<const uint8_t>(first));
    return hash.Finish();
}

// HKDF (RFC 5869) for up to one digest of output
std::string Derive(std::string_view salt, std::string_view secret, std::string_view info, size_t size) {
    const Digest key = Hmac(salt, secret);
    const Digest out = Hmac(Text(key), std::string(info) + '\x01');
    return std::string(Text(out).substr(0, size));
}

// `algorithm` ECDSA's or ECDH's for P-256
bool Import(const Algorithm& algorithm, ULONG magic, const PublicKey& point, const PrivateKey* scalar, Key& key) {
    const BCRYPT_ECCKEY_BLOB header{magic, 32};
    const auto* head = reinterpret_cast<const uint8_t*>(&header);
    std::vector<uint8_t> blob(head, head + sizeof(header));
    blob.insert(blob.end(), point.begin() + 1, point.end());
    if (scalar) blob.insert(blob.end(), scalar->begin(), scalar->end());
    return BCryptImportKeyPair(algorithm.handle, nullptr, scalar ? BCRYPT_ECCPRIVATE_BLOB : BCRYPT_ECCPUBLIC_BLOB,
                               &key.handle, blob.data(), static_cast<ULONG>(blob.size()), 0) == 0;
}

std::optional<KeyPair> MakeKey() {
    Algorithm algorithm;
    Key key;
    std::array<uint8_t, sizeof(BCRYPT_ECCKEY_BLOB) + 96> blob;
    ULONG size = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptGenerateKeyPair(algorithm.handle, &key.handle, 256, 0) != 0 ||
        BCryptFinalizeKeyPair(key.handle, 0) != 0 ||
        BCryptExportKey(key.handle, nullptr, BCRYPT_ECCPRIVATE_BLOB, blob.data(), static_cast<ULONG>(blob.size()),
                        &size, 0) != 0 ||
        size != blob.size()) {
        return std::nullopt;
    }
    KeyPair out;
    out.public_key[0] = 4;
    const auto from = blob.begin() + sizeof(BCRYPT_ECCKEY_BLOB);
    std::copy_n(from, 64, out.public_key.begin() + 1);
    std::copy_n(from + 64, 32, out.private_key.begin());
    return out;
}

std::optional<std::string> SharedSecret(const PublicKey& theirs, const KeyPair& ours) {
    Algorithm algorithm;
    Key public_key, private_key;
    Secret secret;
    std::string out(32, '\0');
    ULONG size = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0) != 0 ||
        !Import(algorithm, BCRYPT_ECDH_PUBLIC_P256_MAGIC, theirs, nullptr, public_key) ||
        !Import(algorithm, BCRYPT_ECDH_PRIVATE_P256_MAGIC, ours.public_key, &ours.private_key, private_key) ||
        BCryptSecretAgreement(private_key.handle, public_key.handle, &secret.handle, 0) != 0 ||
        BCryptDeriveKey(secret.handle, BCRYPT_KDF_RAW_SECRET, nullptr, reinterpret_cast<PUCHAR>(out.data()), 32, &size, 0) != 0 ||
        size != 32) {
        return std::nullopt;
    }
    std::ranges::reverse(out);  // Windows gives it little-endian
    return out;
}

// AES-128-GCM, the tag after the text
std::optional<std::string> Seal(std::string_view key_bytes, std::string_view nonce, std::string_view text) {
    Algorithm algorithm;
    Key key;
    if (BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0 ||
        BCryptSetProperty(algorithm.handle, BCRYPT_CHAINING_MODE,
                          reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                          sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0 ||
        BCryptGenerateSymmetricKey(algorithm.handle, &key.handle, nullptr, 0,
                                   reinterpret_cast<PUCHAR>(const_cast<char*>(key_bytes.data())),
                                   static_cast<ULONG>(key_bytes.size()), 0) != 0) {
        return std::nullopt;
    }
    std::string out(text.size() + kTagSize, '\0');
    auto* const to = reinterpret_cast<PUCHAR>(out.data());
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = reinterpret_cast<PUCHAR>(const_cast<char*>(nonce.data()));
    info.cbNonce = static_cast<ULONG>(nonce.size());
    info.pbTag = to + text.size();
    info.cbTag = kTagSize;
    ULONG size = 0;
    if (BCryptEncrypt(key.handle, reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),
                      static_cast<ULONG>(text.size()), &info, nullptr, 0, to, static_cast<ULONG>(text.size()), &size,
                      0) != 0) {
        return std::nullopt;
    }
    return out;
}

}  // namespace

std::optional<KeyPair> OpenKey(const std::filesystem::path& file) {
    KeyPair key;
    constexpr size_t kSize = std::tuple_size_v<PublicKey> + std::tuple_size_v<PrivateKey>;
    if (std::ifstream in(file, std::ios::binary); in) {
        const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (kept.size() == kSize && kept[0] == 4) {
            std::copy_n(kept.begin(), key.public_key.size(), key.public_key.begin());
            std::copy_n(kept.begin() + key.public_key.size(), key.private_key.size(), key.private_key.begin());
            return key;
        }
    }
    const auto made = MakeKey();
    if (!made) return std::nullopt;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << Text(made->public_key) << Text(made->private_key);
    out.close();
    return out ? made : std::nullopt;
}

std::optional<std::string> Encrypt(const Subscription& to, std::string_view message, const KeyPair& sender,
                                   std::span<const uint8_t, 16> salt) {
    if (!Valid(to) || message.size() > kMaxMessage) return std::nullopt;
    const std::string their_key = *FromBase64Url(to.p256dh), auth = *FromBase64Url(to.auth);
    PublicKey theirs;
    std::ranges::copy(Bytes(their_key), theirs.begin());
    const auto shared = SharedSecret(theirs, sender);
    if (!shared) return std::nullopt;

    const std::string our_key(Text(sender.public_key));
    using namespace std::string_literals;
    const std::string secret = Derive(auth, *shared, "WebPush: info\0"s + their_key + our_key, 32);
    const std::string key = Derive(Text(salt), secret, "Content-Encoding: aes128gcm\0"s, 16);
    const std::string nonce = Derive(Text(salt), secret, "Content-Encoding: nonce\0"s, 12);
    // one record, which 0x02 marks as the last
    const auto sealed = Seal(key, nonce, std::string(message) + '\x02');
    if (!sealed) return std::nullopt;
    // the header: the salt, the record size (4096), and the sender's key and its length
    return std::string(Text(salt)) + "\0\0\x10\0"s + static_cast<char>(our_key.size()) + our_key + *sealed;
}

std::optional<std::string> Authorization(std::string_view endpoint, const KeyPair& key, int64_t unix_now) {
    const std::string head = R"({"typ":"JWT","alg":"ES256"})";
    const std::string claims =
        std::format(R"({{"aud":"{}","exp":{},"sub":"{}"}})", Origin(endpoint), unix_now + kSignedFor, kContact);
    const std::string token = Base64Url(Bytes(head)) + '.' + Base64Url(Bytes(claims));
    Sha256 hash;
    hash.Update(token);
    Digest digest = hash.Finish();

    Algorithm algorithm;
    Key signer;
    std::array<uint8_t, 64> signature;
    ULONG size = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0 ||
        !Import(algorithm, BCRYPT_ECDSA_PRIVATE_P256_MAGIC, key.public_key, &key.private_key, signer) ||
        BCryptSignHash(signer.handle, nullptr, digest.data(), static_cast<ULONG>(digest.size()), signature.data(),
                       static_cast<ULONG>(signature.size()), &size, 0) != 0 ||
        size != signature.size()) {
        return std::nullopt;
    }
    return "vapid t=" + token + '.' + Base64Url(signature) + ", k=" + Base64Url(key.public_key);
}

std::optional<std::string> Encrypt(const Subscription& to, std::string_view message) {
    std::array<uint8_t, 16> salt;
    const auto sender = MakeKey();
    return sender && Random(salt) ? Encrypt(to, message, *sender, salt) : std::nullopt;
}

#else

std::optional<KeyPair> OpenKey(const std::filesystem::path&) { return std::nullopt; }
std::optional<std::string> Encrypt(const Subscription&, std::string_view, const KeyPair&, std::span<const uint8_t, 16>) {
    return std::nullopt;
}
std::optional<std::string> Authorization(std::string_view, const KeyPair&, int64_t) { return std::nullopt; }
std::optional<std::string> Encrypt(const Subscription&, std::string_view) { return std::nullopt; }

#endif

}  // namespace band3::net::web_push

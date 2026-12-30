#include "tls_server.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define SECURITY_WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <ncrypt.h>
#include <schannel.h>
#include <security.h>
#include <wincrypt.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <vector>
#include <fmt/format.h>
#include "sha256.h"
#endif

namespace band3::net::tls {

#ifdef _WIN32

namespace {

using Bytes = std::vector<uint8_t>;

// iPhones turn down certificates good for more than 825 days, warning or not
constexpr int kDaysValid = 397;
// made again this long before it runs out
constexpr int kDaysLeft = 30;
constexpr uint64_t kFiletimePerDay = 24ull * 3600 * 10'000'000;
// more than a TLS record, its header and trailer included
constexpr size_t kMaxRecord = 18 * 1024;
// a ClientHello and what follows it are far smaller
constexpr size_t kMaxHandshake = 64 * 1024;

std::string Win32Error(const char* what, DWORD code) { return fmt::format("{} failed ({:#x})", what, code); }

uint64_t Now() {
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    return uint64_t{time.dwHighDateTime} << 32 | time.dwLowDateTime;
}
uint64_t Ticks(const FILETIME& t) { return uint64_t{t.dwHighDateTime} << 32 | t.dwLowDateTime; }
FILETIME ToFiletime(uint64_t ticks) {
    return {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
}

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
using NcryptProvider = Owned<NCRYPT_PROV_HANDLE, [](NCRYPT_PROV_HANDLE h) { NCryptFreeObject(h); }>;
using NcryptKey = Owned<NCRYPT_KEY_HANDLE, [](NCRYPT_KEY_HANDLE h) { NCryptFreeObject(h); }>;
using BcryptAlgorithm = Owned<BCRYPT_ALG_HANDLE, [](BCRYPT_ALG_HANDLE h) { BCryptCloseAlgorithmProvider(h, 0); }>;
using BcryptKey = Owned<BCRYPT_KEY_HANDLE, [](BCRYPT_KEY_HANDLE h) { BCryptDestroyKey(h); }>;
using Certificate = Owned<PCCERT_CONTEXT, [](PCCERT_CONTEXT c) { CertFreeCertificateContext(c); }>;

// a new P-256 key, as BCRYPT_ECCPRIVATE_BLOB
std::optional<Bytes> MakeKey() {
    BcryptAlgorithm algorithm;
    BcryptKey key;
    ULONG size = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptGenerateKeyPair(algorithm.handle, &key.handle, 256, 0) != 0 ||
        BCryptFinalizeKeyPair(key.handle, 0) != 0 ||
        BCryptExportKey(key.handle, nullptr, BCRYPT_ECCPRIVATE_BLOB, nullptr, 0, &size, 0) != 0) {
        return std::nullopt;
    }
    Bytes blob(size);
    if (BCryptExportKey(key.handle, nullptr, BCRYPT_ECCPRIVATE_BLOB, blob.data(), size, &size, 0) != 0) {
        return std::nullopt;
    }
    return blob;
}

// Schannel signs in another process (LSASS), which finds keys by name in the
// user's key store. The name comes from the public half, so each start uses
// the same one.
std::wstring KeyName(const Bytes& blob) {
    const size_t public_size = sizeof(BCRYPT_ECCKEY_BLOB) + 64;
    const std::string_view bytes(reinterpret_cast<const char*>(blob.data()), std::min(blob.size(), public_size));
    const std::string hash = Sha256Hex(bytes).substr(0, 16);
    return L"band3 web server " + std::wstring(hash.begin(), hash.end());
}

DWORD InstallKey(const Bytes& blob, NcryptKey& key) {
    NcryptProvider provider;
    SECURITY_STATUS status = NCryptOpenStorageProvider(&provider.handle, MS_KEY_STORAGE_PROVIDER, 0);
    if (status == ERROR_SUCCESS) {
        status = NCryptCreatePersistedKey(provider.handle, &key.handle, NCRYPT_ECDSA_P256_ALGORITHM,
                                          KeyName(blob).c_str(), 0, NCRYPT_OVERWRITE_KEY_FLAG);
    }
    if (status == ERROR_SUCCESS) {
        status = NCryptSetProperty(key.handle, BCRYPT_ECCPRIVATE_BLOB, const_cast<PBYTE>(blob.data()),
                                   static_cast<DWORD>(blob.size()), 0);
    }
    if (status == ERROR_SUCCESS) status = NCryptFinalizeKey(key.handle, NCRYPT_SILENT_FLAG);
    return static_cast<DWORD>(status);
}

std::optional<Bytes> Encode(const char* type, const void* value) {
    DWORD size = 0;
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, type, value, 0, nullptr, nullptr, &size)) return std::nullopt;
    Bytes out(size);
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING, type, value, 0, nullptr, out.data(), &size)) return std::nullopt;
    out.resize(size);
    return out;
}

// a self-signed certificate for a web server at `address`
DWORD MakeCertificate(const NcryptKey& key, const Bytes& blob, in_addr address, Certificate& certificate) {
    wchar_t common_name[] = L"band3";
    CERT_RDN_ATTR name_attr{const_cast<char*>(szOID_COMMON_NAME), CERT_RDN_UNICODE_STRING,
                            {sizeof(common_name) - sizeof(wchar_t), reinterpret_cast<BYTE*>(common_name)}};
    CERT_RDN rdn{1, &name_attr};
    CERT_NAME_INFO name_info{1, &rdn};

    std::array<CERT_ALT_NAME_ENTRY, 3> names{};
    names[0].dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
    names[0].IPAddress = {sizeof(address), reinterpret_cast<BYTE*>(&address)};
    in_addr loopback{};
    loopback.s_addr = htonl(INADDR_LOOPBACK);
    names[1].dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
    names[1].IPAddress = {sizeof(loopback), reinterpret_cast<BYTE*>(&loopback)};
    wchar_t localhost[] = L"localhost";
    names[2].dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
    names[2].pwszDNSName = localhost;
    CERT_ALT_NAME_INFO alt_names{static_cast<DWORD>(names.size()), names.data()};
    char* server_auth[] = {const_cast<char*>(szOID_PKIX_KP_SERVER_AUTH)};
    CERT_ENHKEY_USAGE usage{1, server_auth};
    BYTE signature_bits = CERT_DIGITAL_SIGNATURE_KEY_USAGE;
    CRYPT_BIT_BLOB key_usage{1, &signature_bits, 0};

    auto subject = Encode(X509_NAME, &name_info);
    auto encoded_names = Encode(X509_ALTERNATE_NAME, &alt_names);
    auto encoded_usage = Encode(X509_ENHANCED_KEY_USAGE, &usage);
    auto encoded_key_usage = Encode(X509_KEY_USAGE, &key_usage);
    if (!subject || !encoded_names || !encoded_usage || !encoded_key_usage) return GetLastError();
    auto extension = [](const char* oid, Bytes& value) {
        return CERT_EXTENSION{const_cast<char*>(oid), FALSE, {static_cast<DWORD>(value.size()), value.data()}};
    };
    CERT_EXTENSION extensions[] = {extension(szOID_SUBJECT_ALT_NAME2, *encoded_names),
                                   extension(szOID_ENHANCED_KEY_USAGE, *encoded_usage),
                                   extension(szOID_KEY_USAGE, *encoded_key_usage)};
    CERT_EXTENSIONS all{static_cast<DWORD>(std::size(extensions)), extensions};

    std::wstring key_name = KeyName(blob);
    wchar_t provider[] = MS_KEY_STORAGE_PROVIDER;
    CRYPT_KEY_PROV_INFO key_info{};
    key_info.pwszContainerName = key_name.data();
    key_info.pwszProvName = provider;
    CRYPT_ALGORITHM_IDENTIFIER algorithm{const_cast<char*>(szOID_ECDSA_SHA256), {}};
    // a day early, for a phone whose clock is behind
    SYSTEMTIME start, end;
    const FILETIME from = ToFiletime(Now() - kFiletimePerDay);
    const FILETIME to = ToFiletime(Now() + kDaysValid * kFiletimePerDay);
    FileTimeToSystemTime(&from, &start);
    FileTimeToSystemTime(&to, &end);
    CERT_NAME_BLOB subject_blob{static_cast<DWORD>(subject->size()), subject->data()};
    certificate.handle =
        CertCreateSelfSignCertificate(key.handle, &subject_blob, 0, &key_info, &algorithm, &start, &end, &all);
    return certificate.handle ? ERROR_SUCCESS : GetLastError();
}

// whether the certificate names `address` and is good for a while yet
bool GoodFor(PCCERT_CONTEXT certificate, in_addr address) {
    if (Ticks(certificate->pCertInfo->NotAfter) < Now() + kDaysLeft * kFiletimePerDay) return false;
    const CERT_EXTENSION* extension = CertFindExtension(
        szOID_SUBJECT_ALT_NAME2, certificate->pCertInfo->cExtension, certificate->pCertInfo->rgExtension);
    if (!extension) return false;
    CERT_ALT_NAME_INFO* names = nullptr;
    DWORD size = 0;
    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, X509_ALTERNATE_NAME, extension->Value.pbData,
                             extension->Value.cbData, CRYPT_DECODE_ALLOC_FLAG, nullptr, &names, &size)) {
        return false;
    }
    const bool found = std::any_of(names->rgAltEntry, names->rgAltEntry + names->cAltEntry, [&](const auto& n) {
        return n.dwAltNameChoice == CERT_ALT_NAME_IP_ADDRESS && n.IPAddress.cbData == sizeof(address) &&
               std::memcmp(n.IPAddress.pbData, &address, sizeof(address)) == 0;
    });
    LocalFree(names);
    return found;
}

// the certificate and key together, encrypted for this Windows user (DPAPI):
// the certificate's size as four little-endian bytes, it, then the key
std::optional<Bytes> Protect(std::span<const uint8_t> certificate, const Bytes& key) {
    Bytes plain;
    const auto size = static_cast<uint32_t>(certificate.size());
    for (int shift = 0; shift < 32; shift += 8) plain.push_back(static_cast<uint8_t>(size >> shift));
    plain.insert(plain.end(), certificate.begin(), certificate.end());
    plain.insert(plain.end(), key.begin(), key.end());
    DATA_BLOB in{static_cast<DWORD>(plain.size()), plain.data()}, out{};
    const BOOL ok = CryptProtectData(&in, L"band3 web server", nullptr, nullptr, nullptr,
                                     CRYPTPROTECT_UI_FORBIDDEN, &out);
    SecureZeroMemory(plain.data(), plain.size());
    if (!ok) return std::nullopt;
    Bytes file(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return file;
}

struct Kept {
    Bytes certificate, key;
};
std::optional<Kept> Unprotect(Bytes file) {
    DATA_BLOB in{static_cast<DWORD>(file.size()), file.data()}, out{};
    if (file.empty() ||
        !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return std::nullopt;
    }
    const std::span<const uint8_t> plain(out.pbData, out.cbData);
    std::optional<Kept> kept;
    if (plain.size() > 4) {
        const size_t size = plain[0] | plain[1] << 8 | plain[2] << 16 | static_cast<size_t>(plain[3]) << 24;
        if (size < plain.size() - 4) {
            const auto body = plain.subspan(4);
            kept = Kept{Bytes(body.begin(), body.begin() + static_cast<ptrdiff_t>(size)),
                        Bytes(body.begin() + static_cast<ptrdiff_t>(size), body.end())};
        }
    }
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return kept;
}

Bytes ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

bool WriteFile(const std::filesystem::path& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return !out.fail();
}

class SchannelConnection final : public Connection {
public:
    SchannelConnection(SOCKET socket, CredHandle& credentials) : socket_(socket), credentials_(credentials) {}
    void SetDeadline(std::chrono::steady_clock::time_point deadline) override { deadline_ = deadline; }
    ~SchannelConnection() override {
        if (!have_context_) return;
        if (open_) SayGoodbye();
        DeleteSecurityContext(&context_);
    }
    SchannelConnection(const SchannelConnection&) = delete;
    SchannelConnection& operator=(const SchannelConnection&) = delete;

    bool Handshake() {
        // Schannel wants more of the client's message, or has none yet
        bool need_more = true;
        while (true) {
            if (need_more && !Receive(kMaxHandshake)) return false;
            SecBuffer in[2] = {{static_cast<ULONG>(received_.size()), SECBUFFER_TOKEN, received_.data()},
                               {0, SECBUFFER_EMPTY, nullptr}};
            SecBuffer out[2] = {{0, SECBUFFER_TOKEN, nullptr}, {0, SECBUFFER_ALERT, nullptr}};
            SecBufferDesc in_desc{SECBUFFER_VERSION, 2, in}, out_desc{SECBUFFER_VERSION, 2, out};
            ULONG got = 0;
            const SECURITY_STATUS status = AcceptSecurityContext(
                &credentials_, have_context_ ? &context_ : nullptr, &in_desc,
                ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                    ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM,
                0, have_context_ ? nullptr : &context_, &out_desc, &got, nullptr);
            if (status == SEC_E_INCOMPLETE_MESSAGE) {
                need_more = true;
                continue;
            }
            if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) have_context_ = true;
            bool sent = true;
            for (SecBuffer& buffer : out) {
                if (!buffer.pvBuffer) continue;
                // an alert too, which tells the client why it failed
                if (buffer.cbBuffer) sent = SendRaw(static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer) && sent;
                FreeContextBuffer(buffer.pvBuffer);
            }
            if (!sent || (status != SEC_E_OK && status != SEC_I_CONTINUE_NEEDED)) return false;
            KeepExtra(in[1]);
            if (status == SEC_E_OK) break;
            need_more = received_.empty();
        }
        open_ = QueryContextAttributesW(&context_, SECPKG_ATTR_STREAM_SIZES, &sizes_) == SEC_E_OK;
        return open_;
    }

    size_t Read(char* out, size_t size) override {
        while (open_ && plain_at_ == plain_.size()) {
            if (!Decrypt()) open_ = false;
        }
        const size_t count = std::min(size, plain_.size() - plain_at_);
        std::memcpy(out, plain_.data() + plain_at_, count);
        plain_at_ += count;
        return count;
    }

    bool Pending() const override { return plain_at_ < plain_.size() || !received_.empty(); }

    bool Write(std::string_view data) override {
        while (open_ && !data.empty()) {
            const size_t count = std::min<size_t>(data.size(), sizes_.cbMaximumMessage);
            record_.resize(sizes_.cbHeader + count + sizes_.cbTrailer);
            std::memcpy(record_.data() + sizes_.cbHeader, data.data(), count);
            SecBuffer buffers[4] = {
                {sizes_.cbHeader, SECBUFFER_STREAM_HEADER, record_.data()},
                {static_cast<ULONG>(count), SECBUFFER_DATA, record_.data() + sizes_.cbHeader},
                {sizes_.cbTrailer, SECBUFFER_STREAM_TRAILER, record_.data() + sizes_.cbHeader + count},
                {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
            open_ = EncryptMessage(&context_, 0, &desc, 0) == SEC_E_OK &&
                    SendRaw(record_.data(), buffers[0].cbBuffer + buffers[1].cbBuffer + buffers[2].cbBuffer);
            data.remove_prefix(count);
        }
        return open_;
    }

private:
    // more bytes into received_; false once there are `most`, or none came
    bool Receive(size_t most) {
        if (received_.size() >= most || std::chrono::steady_clock::now() > deadline_) return false;
        const size_t had = received_.size();
        received_.resize(had + 4096);
        const int got = recv(socket_, received_.data() + had, 4096, 0);
        received_.resize(had + static_cast<size_t>(std::max(got, 0)));
        return got > 0;
    }

    bool SendRaw(const char* data, size_t size) {
        while (size > 0) {
            const int sent = send(socket_, data, static_cast<int>(size), 0);
            if (sent <= 0) return false;
            data += sent;
            size -= static_cast<size_t>(sent);
        }
        return true;
    }

    // drops from received_ what Schannel used: all but what it left over
    void KeepExtra(const SecBuffer& extra) {
        const size_t left = extra.BufferType == SECBUFFER_EXTRA ? extra.cbBuffer : 0;
        received_.erase(received_.begin(), received_.end() - static_cast<ptrdiff_t>(left));
    }

    // the next record into plain_
    bool Decrypt() {
        plain_.clear();
        plain_at_ = 0;
        while (true) {
            if (received_.empty() && !Receive(kMaxRecord)) return false;
            SecBuffer buffers[4] = {{static_cast<ULONG>(received_.size()), SECBUFFER_DATA, received_.data()},
                                    {0, SECBUFFER_EMPTY, nullptr},
                                    {0, SECBUFFER_EMPTY, nullptr},
                                    {0, SECBUFFER_EMPTY, nullptr}};
            SecBufferDesc desc{SECBUFFER_VERSION, 4, buffers};
            const SECURITY_STATUS status = DecryptMessage(&context_, &desc, 0, nullptr);
            if (status == SEC_E_INCOMPLETE_MESSAGE) {
                if (!Receive(kMaxRecord)) return false;
                continue;
            }
            // the client closing, or asking to renegotiate, which no browser does
            if (status != SEC_E_OK) return false;
            SecBuffer extra{};
            for (const SecBuffer& buffer : buffers) {
                if (buffer.BufferType == SECBUFFER_DATA) {
                    const auto* data = static_cast<const char*>(buffer.pvBuffer);
                    plain_.assign(data, data + buffer.cbBuffer);
                } else if (buffer.BufferType == SECBUFFER_EXTRA) {
                    extra = buffer;
                }
            }
            KeepExtra(extra);
            return true;
        }
    }

    void SayGoodbye() {
        DWORD shutdown = SCHANNEL_SHUTDOWN;
        SecBuffer control{sizeof(shutdown), SECBUFFER_TOKEN, &shutdown};
        SecBufferDesc control_desc{SECBUFFER_VERSION, 1, &control};
        if (ApplyControlToken(&context_, &control_desc) != SEC_E_OK) return;
        SecBuffer out{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc out_desc{SECBUFFER_VERSION, 1, &out};
        ULONG got = 0;
        AcceptSecurityContext(&credentials_, &context_, nullptr, ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM, 0,
                              nullptr, &out_desc, &got, nullptr);
        if (!out.pvBuffer) return;
        SendRaw(static_cast<const char*>(out.pvBuffer), out.cbBuffer);
        FreeContextBuffer(out.pvBuffer);
    }

    SOCKET socket_;
    CredHandle& credentials_;
    std::chrono::steady_clock::time_point deadline_{};
    CtxtHandle context_{};
    bool have_context_ = false;
    bool open_ = false;
    SecPkgContext_StreamSizes sizes_{};
    std::vector<char> received_;  // from the socket, not decrypted yet
    std::vector<char> plain_;     // decrypted, read up to plain_at_
    size_t plain_at_ = 0;
    std::vector<char> record_;
};

class SchannelServer final : public Server {
public:
    ~SchannelServer() override {
        if (have_credentials_) FreeCredentialsHandle(&credentials_);
    }

    // empty when it's ready
    std::string Open(const std::filesystem::path& file, in_addr address) {
        if (auto kept = Unprotect(ReadFile(file))) {
            certificate_.handle = CertCreateCertificateContext(
                X509_ASN_ENCODING, kept->certificate.data(), static_cast<DWORD>(kept->certificate.size()));
            const bool installed = InstallKey(kept->key, key_) == ERROR_SUCCESS;
            if (installed && certificate_.handle && GoodFor(certificate_.handle, address)) {
                std::wstring key_name = KeyName(kept->key);
                wchar_t provider[] = MS_KEY_STORAGE_PROVIDER;
                CRYPT_KEY_PROV_INFO key_info{};
                key_info.pwszContainerName = key_name.data();
                key_info.pwszProvName = provider;
                CertSetCertificateContextProperty(certificate_.handle, CERT_KEY_PROV_INFO_PROP_ID, 0, &key_info);
                return Acquire();
            }
            if (certificate_.handle) CertFreeCertificateContext(certificate_.handle);
            certificate_.handle = nullptr;
            // out of the key store, where the next one would only join it;
            // deleting frees the handle
            if (installed && NCryptDeleteKey(key_.handle, NCRYPT_SILENT_FLAG) == ERROR_SUCCESS) key_.handle = 0;
            if (key_.handle) NCryptFreeObject(key_.handle);
            key_.handle = 0;
        }
        const auto key = MakeKey();
        if (!key) return "making a key failed";
        if (const DWORD code = InstallKey(*key, key_)) return Win32Error("keeping the key", code);
        if (const DWORD code = MakeCertificate(key_, *key, address, certificate_)) {
            return Win32Error("making the certificate", code);
        }
        const auto protect =
            Protect({certificate_.handle->pbCertEncoded, certificate_.handle->cbCertEncoded}, *key);
        if (!protect) return Win32Error("encrypting the key", GetLastError());
        // without the file, phones would be warned of a new certificate every start
        if (!WriteFile(file, *protect)) return "couldn't write " + file.filename().string();
        return Acquire();
    }

    std::unique_ptr<Connection> Accept(uint64_t socket,
                                       std::chrono::steady_clock::time_point deadline) override {
        auto connection = std::make_unique<SchannelConnection>(static_cast<SOCKET>(socket), credentials_);
        connection->SetDeadline(deadline);
        if (!connection->Handshake()) return nullptr;
        return connection;
    }

private:
    std::string Acquire() {
        SCHANNEL_CRED wanted{};
        wanted.dwVersion = SCHANNEL_CRED_VERSION;
        wanted.cCreds = 1;
        wanted.paCred = &certificate_.handle;
        // every phone that lets a page record speaks it, and 1.3 needs Windows 11
        wanted.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        wanted.dwFlags = SCH_USE_STRONG_CRYPTO | SCH_CRED_NO_SYSTEM_MAPPER;
        wchar_t package[] = UNISP_NAME_W;
        const SECURITY_STATUS status =
            AcquireCredentialsHandleW(nullptr, package, SECPKG_CRED_INBOUND, nullptr, &wanted, nullptr,
                                      nullptr, &credentials_, nullptr);
        if (status != SEC_E_OK) return Win32Error("AcquireCredentialsHandle", static_cast<DWORD>(status));
        have_credentials_ = true;
        return {};
    }

    NcryptKey key_;
    Certificate certificate_;
    CredHandle credentials_{};
    bool have_credentials_ = false;
};

}

std::unique_ptr<Server> Open(const std::filesystem::path& file, const std::string& address, std::string& error) {
    in_addr parsed{};
    if (inet_pton(AF_INET, address.c_str(), &parsed) != 1) {
        error = "no address on the local network";
        return nullptr;
    }
    auto server = std::make_unique<SchannelServer>();
    error = server->Open(file, parsed);
    if (!error.empty()) return nullptr;
    return server;
}

#else

std::unique_ptr<Server> Open(const std::filesystem::path&, const std::string&, std::string& error) {
    error = "band3 has HTTPS only on Windows";
    return nullptr;
}

#endif

}

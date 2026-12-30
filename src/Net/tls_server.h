#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

// The server's side of TLS, for the web server's page that needs a phone's
// microphone (web/sing.html): browsers give a page the microphone only over
// HTTPS. Windows' own TLS (Schannel) does the work, with a certificate band3
// makes for itself, which the phone's browser warns about once. Elsewhere
// Open fails, saying so.

namespace band3::net::tls {

class Connection {
public:
    virtual ~Connection() = default;
    // a Read still waiting then fails; the same goes for the next ones
    virtual void SetDeadline(std::chrono::steady_clock::time_point deadline) = 0;
    // up to `size` bytes; 0 once the other side has closed, or on any error,
    // the socket's receive timeout included
    virtual size_t Read(char* out, size_t size) = 0;
    // bytes read from the socket already, which waiting on it won't show
    virtual bool Pending() const = 0;
    virtual bool Write(std::string_view data) = 0;
};

class Server {
public:
    virtual ~Server() = default;
    // The handshake with a client that has just connected, on its thread. Null when it fails. The socket stays the caller's,
    // and open until the connection is gone; its timeouts bound each wait on it.
    virtual std::unique_ptr<Connection> Accept(uint64_t socket,
                                               std::chrono::steady_clock::time_point deadline) = 0;
};

// With the certificate kept in `file`, made when there's none there for
// `address` (an IPv4 address, as phones open the page) or it's about to run
// out. The private key is in the file, encrypted for this Windows user. Null
// when it can't be, with `error` saying why.
std::unique_ptr<Server> Open(const std::filesystem::path& file, const std::string& address,
                             std::string& error);

// whether a connection's first byte is a TLS client's, not a plain request's
constexpr bool IsClientHello(uint8_t first) { return first == 0x16; }

}

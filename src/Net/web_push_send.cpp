#include <chrono>
#include <format>
#include "web_client.h"
#include "web_push.h"

namespace band3::net::web_push {

namespace {

constexpr int kTimeoutMs = 10000;

}  // namespace

Result Send(const Subscription& to, std::string_view message, const KeyPair& key, int ttl_s, std::string& error) {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto authorization =
        Authorization(to.endpoint, key, std::chrono::duration_cast<std::chrono::seconds>(now).count());
    const auto body = Encrypt(to, message);
    if (!authorization || !body) {
        error = "couldn't encrypt it";
        return Result::kFailed;
    }
    web::Call call;
    call.method = "POST";
    call.url = to.endpoint;
    call.headers = {"Authorization: " + *authorization, "Content-Type: application/octet-stream",
                    "Content-Encoding: aes128gcm", std::format("TTL: {}", ttl_s), "Urgency: high"};
    call.body = *body;
    call.timeout_ms = kTimeoutMs;
    const web::Reply reply = web::Send(call);
    if (reply.status >= 200 && reply.status < 300) return Result::kSent;
    if (reply.status == 404 || reply.status == 410) return Result::kGone;
    error = reply.error.empty() ? std::format("error {}: {:.200}", reply.status, reply.body) : reply.error;
    return Result::kFailed;
}

}  // namespace band3::net::web_push

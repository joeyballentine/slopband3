#include "file_hosts.h"

#include "http_request.h"
#include "web_client.h"

// file_hosts.h's Resolve, apart from the rest, which needs no network

namespace band3::file_hosts {

std::string Resolve(const std::string& url, std::string& direct, int depth) {
    // a page, an API's list, or a file's first bytes to tell which it is
    constexpr size_t kPageBytes = 4 << 20;
    constexpr size_t kPeekBytes = 64 << 10;
    if (depth > 3) return "the download link keeps redirecting";
    switch (HostOf(url)) {
        case Host::kRhythmVerse:
            direct = url;
            return {};
        case Host::kDropbox: {
            // Dropbox sends the file from a dropboxusercontent.com link it
            // redirects to, which answers WinHTTP's following of the redirect
            // with 400 but gives the file when asked anew (a link that lasts
            // hours)
            const std::string link = DropboxDirect(url);
            const web::Reply reply = web::Get(link, kPeekBytes);
            if (!reply.error.empty()) return "couldn't reach Dropbox: " + reply.error;
            if (reply.status == 200 && LooksLikePackage(reply.body)) {
                direct = link;
                return {};
            }
            const size_t scheme = reply.url.find("://");
            const std::string host = scheme == std::string::npos
                                         ? std::string()
                                         : reply.url.substr(scheme + 3, reply.url.find('/', scheme + 3) - scheme - 3);
            if (host.ends_with(".dropboxusercontent.com")) {
                direct = reply.url;
                return {};
            }
            return "couldn't download from Dropbox. The file may have been removed (error " + std::to_string(reply.status) + ")";
        }
        case Host::kDrive: {
            const std::string file = DriveDownloadUrl(DriveFileId(url));
            const web::Reply reply = web::Get(file, kPeekBytes);
            if (!reply.error.empty()) return "couldn't reach Google Drive: " + reply.error;
            if (reply.status != 200) return "Google Drive returned error " + std::to_string(reply.status);
            if (LooksLikePackage(reply.body)) {
                direct = file;
                return {};
            }
            if (const auto form = DriveFormUrl(reply.body)) {
                direct = *form;
                return {};
            }
            return "couldn't download from Google Drive. The file may be private or removed";
        }
        case Host::kMediaFire: {
            const web::Reply reply = web::Get(url, kPageBytes);
            if (!reply.error.empty()) return "couldn't reach MediaFire: " + reply.error;
            if (reply.status != 200) return "MediaFire returned error " + std::to_string(reply.status);
            const auto link = MediaFireLink(reply.body);
            if (!link) return "no download link on MediaFire. The file may have been removed";
            direct = *link;
            return {};
        }
        case Host::kDingo: {
            const web::Reply reply = web::Get(kDingoSongs, kPageBytes);
            if (!reply.error.empty()) return "couldn't reach dingorb: " + reply.error;
            if (reply.status != 200) return "dingorb returned error " + std::to_string(reply.status);
            const auto id = http::QueryParam(url, "id");
            const auto drive = DingoDriveUrl(reply.body, id.value_or(""));
            if (!drive) return "the song isn't on dingorb";
            return Resolve(*drive, direct, depth + 1);
        }
        case Host::kShortLink: {
            const web::Reply reply = web::Get(url, kPeekBytes);
            if (!reply.error.empty()) return "couldn't open the download link: " + reply.error;
            if (reply.url == url || HostOf(reply.url) == Host::kShortLink) {
                return "couldn't open the short link";
            }
            if (!CanDownload(reply.url)) {
                return "it's hosted on a site that isn't supported. Download it from its RhythmVerse page";
            }
            return Resolve(reply.url, direct, depth + 1);
        }
        case Host::kNone:
            break;
    }
    return "it's hosted on a site that isn't supported. Download it from its RhythmVerse page";
}

}

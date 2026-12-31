// The music's reads of its files, handed to a thread that reads on ahead of
// them (src/Audio/music_readahead.h says why).
//
// VorbisReader::Poll, on the game's main thread, is where a mogg is read from:
// itself through the file's ReadAsync, and, for one in the disc's archives,
// through BlockMgr::Poll, which reads the archive's next wanted block. Both
// end in XAPI's ReadFile, so a ReadFile during VorbisReader::Poll is the
// music's, or at worst another archive read the music's Poll got to.

#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_entry.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xfile.h>
#include <rex/types.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "generated/band3_init.h"
#include "src/Audio/music_readahead.h"
#include "src/Content/stfs_device.h"
#include "src/settings.h"

extern "C" void __imp__VorbisReader__Poll(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__rex_sub_8283FC58(PPCContext& ctx, uint8_t* base);

namespace {

using band3::audio::ReadAheadPlan;
using band3::content::HostBytes;

// OVERLAPPED: {Internal, InternalHigh, Offset, OffsetHigh, hEvent}
constexpr uint32_t kOverlapped_Offset = 8, kOverlapped_OffsetHigh = 12;

// Reads files on this PC, not the game's view of them: a package can be
// unmounted while the thread is in one.
class Reader {
public:
    ~Reader() { Stop(); }

    void Ask(HostBytes bytes) {
        std::lock_guard lock(mutex_);
        if (stop_) return;
        // far behind (a drive slower than the music): the oldest are of no use
        if (asked_.size() >= kMostAsked) asked_.pop_front();
        asked_.push_back(std::move(bytes));
        if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
        wake_.notify_one();
    }

    void Stop() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_one();
        if (thread_.joinable()) thread_.join();
    }

private:
    static constexpr size_t kMostAsked = 8;
    static constexpr uint64_t kPiece = 256 << 10;

    void Run() {
        std::vector<char> scratch(kPiece);
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return stop_ || !asked_.empty(); });
            if (stop_) return;
            const HostBytes next = std::move(asked_.front());
            asked_.pop_front();
            lock.unlock();
            ReadOne(next, scratch);
            lock.lock();
        }
    }

    // Opened for each range and closed after it, so a package can be replaced
    // or removed as ever once its song is done.
    void ReadOne(const HostBytes& asked, std::vector<char>& scratch) {
        std::ifstream file(asked.file, std::ios::binary);
        if (!file) {
            if (!said_) REXLOG_WARN("music read-ahead: can't open {}", rex::path_to_utf8(asked.file));
            said_ = true;
            return;
        }
        for (const auto& run : asked.runs) {
            file.seekg(std::streamoff(run.offset));
            for (uint64_t done = 0; done < run.size;) {
                const uint64_t size = std::min(kPiece, run.size - done);
                if (!file.read(scratch.data(), std::streamsize(size))) return;  // the file's end
                done += size;
                std::lock_guard lock(mutex_);
                if (stop_) return;
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<HostBytes> asked_;
    std::thread thread_;
    bool stop_ = false;
    bool said_ = false;  // the reader's thread only
};

Reader& TheReader() {
    static Reader reader;
    return reader;
}

thread_local int t_music_polls = 0;  // in VorbisReader::Poll

// where bytes of one of the game's files are on this PC; no runs when the file
// is in a package the SDK reads
HostBytes BytesOf(rex::filesystem::Entry& entry, ReadAheadPlan::Range range) {
    if (const auto* host = dynamic_cast<const rex::filesystem::HostPathEntry*>(&entry)) {
        return {host->host_path(), {{range.begin, range.end - range.begin}}};
    }
    return band3::content::FindHostBytes(entry, range.begin, range.end - range.begin);
}

// before the read itself, so a drive asleep starts waking for both
void NoteRead(uint8_t* base, uint32_t handle, uint32_t size, uint32_t overlapped) {
    const auto file = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XFile>(handle);
    if (!file) return;
    const uint64_t offset =
        overlapped ? uint64_t(REX_LOAD_U32(overlapped + kOverlapped_OffsetHigh)) << 32 |
                         REX_LOAD_U32(overlapped + kOverlapped_Offset)
                   : file->position();
    const double now =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    static std::mutex mutex;
    static ReadAheadPlan plan;
    std::optional<ReadAheadPlan::Range> range;
    {
        std::lock_guard lock(mutex);
        range = plan.Read(file->entry()->absolute_path(), offset, size, now);
    }
    if (!range) return;
    HostBytes bytes = BytesOf(*file->entry(), *range);
    if (!bytes.runs.empty()) TheReader().Ask(std::move(bytes));
}

}  // namespace

namespace band3::audio {
void StopMusicReadAhead() { TheReader().Stop(); }
}  // namespace band3::audio

extern "C" REX_FUNC(VorbisReader__Poll) {
    t_music_polls++;
    __imp__VorbisReader__Poll(ctx, base);
    t_music_polls--;
}

// ReadFile(handle, buffer, size, size_read, overlapped)
extern "C" REX_FUNC(rex_sub_8283FC58) {
    if (t_music_polls && REXCVAR_GET(music_read_ahead))
        NoteRead(base, ctx.r3.u32, ctx.r5.u32, ctx.r7.u32);
    __imp__rex_sub_8283FC58(ctx, base);
}

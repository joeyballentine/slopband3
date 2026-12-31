#include "content_hooks.h"
#include <chrono>
#include <cstddef>
#include <cstring>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/content_device.h>
#include <rex/system/xam/content_manager.h>
#include <rex/system/xenumerator.h>
#include <rex/system/xio.h>
#include <rex/types.h>
#include "generated/band3_init.h"
#include "live_content.h"
#include "profiles.h"
#include "src/Game/song_cache_files.h"
#include "src/sdk_export.h"

// RB3 lists DLC and custom songs through XContentCreateCrossTitleEnumerator,
// opens them through XContentCrossTitleCreate, and opens its saves and closes
// both through these XAM exports. band3 takes them
// over so it can serve packages from content folders (live_content.cpp) and
// hands everything else to the SDK's own.

extern "C" void __imp__XContentCreateCrossTitleEnumerator(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XContentCrossTitleCreate(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XboxContent__Poll(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__rex_sub_8283F340(PPCContext& ctx, uint8_t* base);
REX_EXTERN(IsCurrentTitleId);
REX_EXTERN(IsAlternateTitleId);

namespace {

using band3::SdkFunction;

// set before the game makes a content call: OnPostSetup aborts if any is missing
SdkFunction* g_sdk_create_ex = nullptr;
SdkFunction* g_sdk_close = nullptr;
SdkFunction* g_sdk_get_creator = nullptr;
SdkFunction* g_sdk_create_enumerator = nullptr;
SdkFunction* g_sdk_delete = nullptr;

}  // namespace

namespace band3::content {

bool ResolveSdkContentExports() {
    auto find = [](const char* name, SdkFunction*& out) {
        out = band3::SdkExport(name);
        return out != nullptr;
    };
    bool ok = find("__imp__XamContentCreateEx", g_sdk_create_ex);
    ok &= find("__imp__XamContentClose", g_sdk_close);
    ok &= find("__imp__XamContentGetCreator", g_sdk_get_creator);
    ok &= find("__imp__XamContentCreateEnumerator", g_sdk_create_enumerator);
    ok &= find("__imp__XamContentDelete", g_sdk_delete);
    return ok;
}

}  // namespace band3::content

extern "C" REX_FUNC(XContentCreateCrossTitleEnumerator) {
    const uint32_t user = ctx.r3.u32, device = ctx.r4.u32, type = ctx.r5.u32;
    const uint32_t handle_out = ctx.r9.u32;
    __imp__XContentCreateCrossTitleEnumerator(ctx, base);
    REXLOG_DEBUG("content: cross-title enumerator user {} device {} type {} -> {:#x}", user, device,
                 type, ctx.r3.u32);
    // RB3 asks for each type as user 0 and again as any user (0xFF); band3's
    // packages belong to no user, so they go in the second, once each
    using rex::system::xam::DummyDeviceId;
    using rex::system::xam::XCONTENT_AGGREGATE_DATA;
    if (ctx.r3.u32 != 0 || user != 0xFF || handle_out == 0) return;
    if (device != 0 && device != static_cast<uint32_t>(DummyDeviceId::HDD)) return;
    using Enumerator = rex::system::XStaticEnumerator<XCONTENT_AGGREGATE_DATA>;
    auto e = REX_KERNEL_OBJECTS()->LookupObject<Enumerator>(REX_LOAD_U32(handle_out));
    if (!e || e->item_size() != sizeof(XCONTENT_AGGREGATE_DATA)) return;
    size_t n = 0;
    for (const auto& package : band3::content::LivePackages()) {
        if (package.header.content_type != type) continue;
        auto* item = e->AppendItem();
        item->device_id = static_cast<uint32_t>(DummyDeviceId::HDD);
        item->content_type = static_cast<rex::system::XContentType>(type);
        item->title_id = package.header.title_id;  // RB3's, or Rock Band's or Rock Band 2's
        item->xuid = 0;
        item->set_display_name(package.header.display_name);
        item->set_file_name(package.header.content_id);
        n++;
    }
    if (n > 0) REXLOG_INFO("content: listed {} packages of type {}", n, type);
}

// XContentEnumerateCrossTitle(enumerator, XCONTENT_CROSS_TITLE_DATA* item, size,
// DWORD* returned, overlapped): the next item of a cross-title list. It asks
// XAM for each from a XAM task, a new thread for every item, and RB3 lists its
// content again at the start and each time songs are added: nearly 3 s of that
// for 1,700 packages. The items are in the SDK's enumerator already, so it's
// answered at once, as the task (0x8283F238) answers it. RB3 always gives an
// overlapped, and looks at it the next time it polls.
extern "C" REX_FUNC(rex_sub_8283F340) {
    using rex::X_HRESULT;
    using rex::X_RESULT;
    using rex::system::xam::XCONTENT_AGGREGATE_DATA;
    using Enumerator = rex::system::XStaticEnumerator<XCONTENT_AGGREGATE_DATA>;
    // XCONTENT_CROSS_TITLE_DATA: an XCONTENT_DATA, then the title it's for
    constexpr uint32_t kItemSize = 312, kItemTitleId = 308;
    constexpr uint32_t kNotDone = 0x0000065B;  // ERROR_FUNCTION_FAILED
    const uint32_t handle = ctx.r3.u32, buffer = ctx.r4.u32, size = ctx.r5.u32;
    const uint32_t returned = ctx.r6.u32, overlapped = ctx.r7.u32;
    auto items = buffer && size == kItemSize && overlapped
                     ? REX_KERNEL_OBJECTS()->LookupObject<Enumerator>(handle)
                     : nullptr;
    if (!items || items->item_size() != sizeof(XCONTENT_AGGREGATE_DATA) || items->items_per_enumerate() != 1) {
        __imp__rex_sub_8283F340(ctx, base);
        return;
    }
    XCONTENT_AGGREGATE_DATA item;
    uint32_t count = 0;
    bool found = false;
    while (!found && items->WriteItems(0, reinterpret_cast<uint8_t*>(&item), &count) == X_ERROR_SUCCESS) {
        // only titles the game says it reads, as the task has it
        PPCContext call = ctx;
        call.r3.u64 = item.title_id;
        IsCurrentTitleId(call, base);
        found = call.r3.u32 != 0;
        if (found) break;
        call.r3.u64 = item.title_id;
        IsAlternateTitleId(call, base);
        found = call.r3.u32 != 0;
    }
    if (found) {
        std::memcpy(base + buffer, &item, kItemTitleId);
        REX_STORE_U32(buffer + kItemTitleId, item.title_id);
        if (returned) REX_STORE_U32(returned, 1);
    }
    REX_KERNEL_STATE()->CompleteOverlappedImmediateEx(overlapped, found ? X_ERROR_SUCCESS : kNotDone,
                                                      found ? X_ERROR_SUCCESS : X_E_NO_MORE_FILES, found ? 1 : 0);
    ctx.r3.u64 = X_ERROR_IO_PENDING;
}

namespace {

using rex::X_HRESULT;
using rex::X_RESULT;
using rex::system::xam::XCONTENT_DATA;

const XCONTENT_DATA* ContentData(uint8_t* base, uint32_t addr) {
    return addr ? reinterpret_cast<const XCONTENT_DATA*>(REX_RAW_ADDR(addr)) : nullptr;
}

std::string GuestString(uint8_t* base, uint32_t addr) {
    return addr ? std::string(reinterpret_cast<const char*>(REX_RAW_ADDR(addr))) : std::string();
}

// the package data names, if it is one of band3's
const band3::content::Package* LivePackage(const XCONTENT_DATA* data) {
    if (!data) return nullptr;
    const auto* package = band3::content::FindLivePackage(data->file_name());
    if (!package) return nullptr;
    return package->header.content_type == static_cast<uint32_t>(data->content_type.get()) ? package
                                                                                             : nullptr;
}

// completes a call as the SDK does: through the overlapped if there is one
u32 Complete(mapped_void overlapped_ptr, X_RESULT result) {
    if (!overlapped_ptr) return result;
    REX_KERNEL_STATE()->CompleteOverlappedImmediateEx(overlapped_ptr.guest_address(), result,
                                                      X_HRESULT_FROM_WIN32(result), 0);
    return X_ERROR_IO_PENDING;
}

// what opening one of band3's packages gives the call that asked
struct Opened {
    X_RESULT result = X_ERROR_ACCESS_DENIED;
    uint32_t disposition = 0;
};

// packages are read-only, so only the modes that open what's there
Opened OpenLive(const band3::content::Package& package, uint32_t mode, const std::string& root) {
    constexpr X_RESULT kErrorFileCorrupt = X_RESULT_FROM_WIN32(0x00000570L);
    constexpr uint32_t kOpen = 2;
    Opened opened;
    if (mode == 3 || mode == 4) {  // OPEN_EXISTING, OPEN_ALWAYS
        if (band3::content::MountLivePackage(package, root)) {
            opened = {X_ERROR_SUCCESS, kOpen};
        } else {
            opened.result = kErrorFileCorrupt;
        }
    }
    REXLOG_DEBUG("content: opened {} as {}: -> {:#x}", package.header.content_id, root, opened.result);
    return opened;
}

// XamContentCreateEx for one of band3's packages
u32 CreateLive(u32 user_index, mapped_string root_name, mapped_void content_data_ptr, u32 flags,
               mapped_u32 disposition_ptr, mapped_u32 license_mask_ptr, u32 cache_size,
               u64 content_size, mapped_void overlapped_ptr) {
    const auto* package = LivePackage(content_data_ptr.as<const XCONTENT_DATA*>());
    auto run = [package, mode = flags & 0xF, root = std::string(root_name.value()), disposition_ptr,
                license_mask_ptr](uint32_t& extended_error, uint32_t& length) -> X_RESULT {
        const Opened opened = OpenLive(*package, mode, root);
        if (license_mask_ptr && opened.result == X_ERROR_SUCCESS) {
            *license_mask_ptr = package->header.license_mask;
        }
        if (disposition_ptr) *disposition_ptr = opened.disposition;
        extended_error = X_HRESULT_FROM_WIN32(opened.result);
        length = opened.disposition;
        return opened.result;
    };
    if (!overlapped_ptr) {
        uint32_t extended_error, length;
        return run(extended_error, length);
    }
    if (disposition_ptr) *disposition_ptr = 0;
    REX_KERNEL_STATE()->CompleteOverlappedDeferredEx(run, overlapped_ptr.guest_address());
    return X_ERROR_IO_PENDING;
}

// RB3 opens its packages one after another, each once the last is open, and the
// SDK's deferred completion waits 100 ms before it starts: over a minute for a
// folder of 650. So band3 opens them on a thread of its own, and XboxContent::Poll
// completes the call. It can't complete as it's made: RB3 only tells its song
// manager about a mount it saw pending first, and without that a song's files are
// looked for in the game's own archive instead of the package.
struct PendingOpen {
    std::future<Opened> opened;
    mapped_u32 license_mask;
    uint32_t license = 0;
};
// by overlapped; the game's thread alone makes these calls and polls them
std::unordered_map<uint32_t, PendingOpen> g_pending_opens;

// XContentCrossTitleCreate for one of band3's packages, as XboxContent::Poll
// calls it: always with an overlapped, and for no disposition
u32 CrossTitleCreateLive(u32 user_index, mapped_string root_name, mapped_void content_data_ptr,
                         u32 flags, mapped_u32 disposition_ptr, mapped_u32 license_mask_ptr,
                         u32 cache_size, u64 content_size, mapped_void overlapped_ptr) {
    const auto* package = LivePackage(content_data_ptr.as<const XCONTENT_DATA*>());
    std::packaged_task<Opened()> open([package, mode = flags & 0xF, root = std::string(root_name.value())] {
        return OpenLive(*package, mode, root);
    });
    rex::system::XOverlappedSetResult(overlapped_ptr.as<void*>(), X_ERROR_IO_PENDING);
    g_pending_opens.insert_or_assign(
        overlapped_ptr.guest_address(),
        PendingOpen{open.get_future(), license_mask_ptr, package->header.license_mask});
    std::thread(std::move(open)).detach();
    return X_ERROR_IO_PENDING;
}

// completes the call made with this overlapped, if its package is open by now
void CompleteOpen(uint32_t overlapped) {
    const auto it = g_pending_opens.find(overlapped);
    if (it == g_pending_opens.end()) return;
    if (it->second.opened.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const Opened opened = it->second.opened.get();
    if (it->second.license_mask && opened.result == X_ERROR_SUCCESS) {
        *it->second.license_mask = it->second.license;
    }
    g_pending_opens.erase(it);
    REX_KERNEL_STATE()->CompleteOverlappedImmediateEx(
        overlapped, opened.result, X_HRESULT_FROM_WIN32(opened.result), opened.disposition);
}

u32 CloseLive(mapped_string root_name, mapped_void overlapped_ptr) {
    return Complete(overlapped_ptr, X_ERROR_SUCCESS);
}

u32 GetCreatorLive(u32 user_index, mapped_void content_data_ptr, mapped_u32 is_creator_ptr,
                   mapped_u64 creator_xuid_ptr, mapped_void overlapped_ptr) {
    if (is_creator_ptr) *is_creator_ptr = 0;
    if (creator_xuid_ptr) *creator_xuid_ptr = 0;
    return Complete(overlapped_ptr, X_ERROR_SUCCESS);
}

// Content per profile. The SDK keeps one profile's content (its XUID's
// folder) whatever pad asks, so for a pad signed in with another of band3's
// profiles (src/Content/profiles.h) these answer under that profile's XUID,
// through the SDK's ContentManager, as the SDK's own exports do for its XUID
// (adapted from ReXGlue v0.10.1, src/kernel/xam/xam_content.cpp, BSD). The
// song cache and the game's global options are everyone's: they stay in the
// SDK profile's folder, whoever is player 1.

using rex::system::XContentType;
using rex::system::xam::XCONTENT_AGGREGATE_DATA;

// the pad's profile's XUID, when it isn't the SDK's; 0 for the SDK to answer
uint64_t PadXuid(uint32_t user) {
    if (user >= uint32_t(band3::profiles::kPads)) return 0;
    const auto profile = band3::profiles::Live().OnPad(int(user));
    if (!profile || profile->xuid == band3::profiles::kSdkXuid) return 0;
    return profile->xuid;
}

// content every profile shares, kept in the SDK profile's folder
bool Shared(std::string_view file_name) {
    return band3::song_cache::IsSongCache(file_name) || file_name == "globaloptions";
}

// the XUID band3 answers `data` under for `user`, 0 for the SDK to answer
uint64_t ContentXuid(uint32_t user, const XCONTENT_DATA* data) {
    if (!data) return 0;
    if (data->content_type == XContentType::kMarketplaceContent) return 0;
    if (Shared(data->file_name())) return 0;
    return PadXuid(user);
}

enum class Disposition : uint32_t { kUnknown = 0, kCreate = 1, kOpen = 2 };

// XamContentCreateEx under the pad's profile
u32 CreateForProfile(u32 user_index, mapped_string root_name, mapped_void content_data_ptr, u32 flags,
                     mapped_u32 disposition_ptr, mapped_u32 license_mask_ptr, u32 cache_size,
                     u64 content_size, mapped_void overlapped_ptr) {
    const uint64_t xuid = ContentXuid(user_index, content_data_ptr.as<const XCONTENT_DATA*>());
    XCONTENT_AGGREGATE_DATA content_data;
    content_data = *content_data_ptr.as<XCONTENT_DATA*>();
    auto* content_manager = REX_KERNEL_STATE()->content_manager();
    if (overlapped_ptr && disposition_ptr) *disposition_ptr = 0;
    auto run = [content_manager, xuid, root = std::string(root_name.value()), flags, content_data,
                disposition_ptr, license_mask_ptr](uint32_t& extended_error, uint32_t& length) -> X_RESULT {
        X_RESULT result = X_ERROR_INVALID_PARAMETER;
        Disposition disposition = Disposition::kUnknown;
        switch (flags & 0xF) {
        case 1:  // CREATE_NEW
            if (content_manager->ContentExists(xuid, content_data)) {
                result = X_ERROR_ALREADY_EXISTS;
            } else {
                disposition = Disposition::kCreate;
            }
            break;
        case 2:  // CREATE_ALWAYS
            content_manager->CloseContent(root);
            if (content_manager->ContentExists(xuid, content_data) &&
                content_manager->DeleteContent(xuid, content_data) != X_ERROR_SUCCESS) {
                result = X_ERROR_ACCESS_DENIED;
                break;
            }
            disposition = Disposition::kCreate;
            break;
        case 3:  // OPEN_EXISTING
            if (!content_manager->ContentExists(xuid, content_data)) {
                result = X_ERROR_PATH_NOT_FOUND;
            } else {
                disposition = Disposition::kOpen;
            }
            break;
        case 4:  // OPEN_ALWAYS
            disposition = content_manager->ContentExists(xuid, content_data) ? Disposition::kOpen
                                                                             : Disposition::kCreate;
            break;
        case 5:  // TRUNCATE_EXISTING
            if (!content_manager->ContentExists(xuid, content_data)) {
                result = X_ERROR_PATH_NOT_FOUND;
            } else {
                content_manager->CloseContent(root);
                if (content_manager->DeleteContent(xuid, content_data) != X_ERROR_SUCCESS) {
                    result = X_ERROR_ACCESS_DENIED;
                } else {
                    disposition = Disposition::kCreate;
                }
            }
            break;
        default: break;
        }
        uint32_t license = 0;
        if (disposition == Disposition::kCreate) {
            result = content_manager->CreateContent(root, xuid, content_data);
            if (result == X_ERROR_SUCCESS) content_manager->WriteContentHeaderFile(xuid, content_data);
        } else if (disposition == Disposition::kOpen) {
            result = content_manager->OpenContent(root, xuid, content_data, license);
        }
        if (license_mask_ptr && result == X_ERROR_SUCCESS) *license_mask_ptr = license;
        if (disposition_ptr) *disposition_ptr = static_cast<uint32_t>(disposition);
        REXLOG_INFO("content: {} {} as {} for profile {}: -> {:#x}",
                    disposition == Disposition::kCreate ? "made" : "opened", content_data.file_name(), root,
                    band3::profiles::XuidText(xuid), result);
        extended_error = X_HRESULT_FROM_WIN32(result);
        length = static_cast<uint32_t>(disposition);
        return result;
    };
    if (!overlapped_ptr) {
        uint32_t extended_error, length;
        return run(extended_error, length);
    }
    REX_KERNEL_STATE()->CompleteOverlappedDeferredEx(run, overlapped_ptr.guest_address());
    return X_ERROR_IO_PENDING;
}

// XamContentCreateEnumerator for the pad's profile: its content, the shared
// content (the SDK profile's), then the common content (XUID 0), as the SDK
// lists its own
u32 EnumerateForProfile(u32 user_index, u32 device_id, u32 content_type, u32 content_flags,
                        u32 items_per_enumerate, mapped_u32 buffer_size_ptr, mapped_u32 handle_out) {
    using rex::system::xam::DummyDeviceId;
    const uint64_t xuid = PadXuid(user_index);
    const auto* device_info = device_id == 0 ? nullptr : rex::system::xam::GetDummyDeviceInfo(device_id);
    if ((device_id && device_info == nullptr) || !handle_out) {
        if (buffer_size_ptr) *buffer_size_ptr = 0;
        return X_E_INVALIDARG;
    }
    if (buffer_size_ptr) *buffer_size_ptr = sizeof(XCONTENT_DATA) * items_per_enumerate;
    auto e = rex::system::make_object<rex::system::XStaticEnumerator<XCONTENT_DATA>>(REX_KERNEL_STATE(),
                                                                                     items_per_enumerate);
    const auto init = e->Initialize(0xFF, 0xFE, 0x20005, 0x20007, 0);
    if (XFAILED(init)) return init;
    if (!device_info || device_info->device_id == DummyDeviceId::HDD) {
        auto* content_manager = REX_KERNEL_STATE()->content_manager();
        const auto hdd = static_cast<uint32_t>(DummyDeviceId::HDD);
        const auto type = XContentType(content_type);
        for (const auto& item : content_manager->ListContent(hdd, xuid, type)) {
            if (!Shared(item.file_name())) *e->AppendItem() = item;
        }
        for (const auto& item : content_manager->ListContent(hdd, band3::profiles::kSdkXuid, type)) {
            if (Shared(item.file_name())) *e->AppendItem() = item;
        }
        for (const auto& item : content_manager->ListContent(hdd, 0, type)) *e->AppendItem() = item;
    }
    REXLOG_DEBUG("content: listed {} items of type {} for profile {}", e->item_count(), content_type,
                 band3::profiles::XuidText(xuid));
    *handle_out = e->handle();
    return X_ERROR_SUCCESS;
}

// XamContentGetCreator under the pad's profile: a profile makes its own saves
u32 GetCreatorForProfile(u32 user_index, mapped_void content_data_ptr, mapped_u32 is_creator_ptr,
                         mapped_u64 creator_xuid_ptr, mapped_void overlapped_ptr) {
    const uint64_t xuid = ContentXuid(user_index, content_data_ptr.as<const XCONTENT_DATA*>());
    XCONTENT_AGGREGATE_DATA content_data;
    content_data = *content_data_ptr.as<XCONTENT_DATA*>();
    X_RESULT result = X_ERROR_SUCCESS;
    if (REX_KERNEL_STATE()->content_manager()->ContentExists(xuid, content_data)) {
        const bool save = content_data.content_type == XContentType::kSavedGame;
        if (is_creator_ptr) *is_creator_ptr = save ? 1 : 0;
        if (creator_xuid_ptr) *creator_xuid_ptr = save ? xuid : 0;
    } else {
        result = X_ERROR_PATH_NOT_FOUND;
    }
    return Complete(overlapped_ptr, result);
}

// XamContentDelete under the pad's profile
u32 DeleteForProfile(u32 user_index, mapped_void content_data_ptr, mapped_void overlapped_ptr) {
    const uint64_t xuid = ContentXuid(user_index, content_data_ptr.as<const XCONTENT_DATA*>());
    XCONTENT_AGGREGATE_DATA content_data;
    content_data = *content_data_ptr.as<XCONTENT_DATA*>();
    return Complete(overlapped_ptr, REX_KERNEL_STATE()->content_manager()->DeleteContent(xuid, content_data));
}

}  // namespace

// RB3 opens what the cross-title enumerator listed through this (recompiled)
// function, which looks XamContentCreateInternal up in the SDK's own registry,
// so band3's packages are opened here; it takes XamContentCreateEx's arguments.
// Only XboxContent::Poll calls it.
extern "C" REX_FUNC(XContentCrossTitleCreate) {
    const auto* data = ContentData(base, ctx.r5.u32);
    if (LivePackage(data)) {
        rex::ppc::HostToGuestFunction<CrossTitleCreateLive>(ctx, base);
        return;
    }
    const std::string root_name = GuestString(base, ctx.r4.u32);
    const std::string file = data ? data->file_name() : std::string();
    const uint32_t flags = ctx.r6.u32;
    // the SDK's own mount won't replace band3's link for the root
    band3::content::UnmountLiveRoot(root_name);
    __imp__XContentCrossTitleCreate(ctx, base);
    REXLOG_DEBUG("content: cross-title create root '{}' file '{}' flags {:#x} -> {:#x}", root_name,
                 file, flags & 0xF, ctx.r3.u32);
}

// XboxContent::Poll(XboxContent*): asks for its package to be opened, then checks
// its overlapped each time
extern "C" REX_FUNC(XboxContent__Poll) {
    constexpr uint32_t kXboxContent_Overlapped = 4;
    CompleteOpen(REX_LOAD_U32(ctx.r3.u32 + kXboxContent_Overlapped));
    __imp__XboxContent__Poll(ctx, base);
}

extern "C" REX_FUNC(__imp__XamContentCreateEnumerator) {
    const uint32_t user = ctx.r3.u32, device = ctx.r4.u32, type = ctx.r5.u32, flags = ctx.r6.u32;
    if (PadXuid(user)) {
        rex::ppc::HostToGuestFunction<EnumerateForProfile>(ctx, base);
        return;
    }
    (*g_sdk_create_enumerator)(ctx, base);
    REXLOG_DEBUG("content: XamContentCreateEnumerator user {} device {} type {} flags {:#x} -> {:#x}",
                 user, device, type, flags, ctx.r3.u32);
}

extern "C" REX_FUNC(__imp__XamContentCreateEx) {
    const uint32_t user = ctx.r3.u32, flags = ctx.r6.u32;
    const std::string root_name = GuestString(base, ctx.r4.u32);
    const auto* data = ContentData(base, ctx.r5.u32);
    const std::string file = data ? data->file_name() : std::string();
    const uint32_t type = data ? static_cast<uint32_t>(data->content_type.get()) : 0;
    if (LivePackage(data)) {
        rex::ppc::HostToGuestFunction<CreateLive>(ctx, base);
        return;
    }
    // the SDK's own mount won't replace band3's link for the root
    band3::content::UnmountLiveRoot(root_name);
    if (ContentXuid(user, data)) {
        rex::ppc::HostToGuestFunction<CreateForProfile>(ctx, base);
        return;
    }
    (*g_sdk_create_ex)(ctx, base);
    REXLOG_DEBUG("content: CreateEx user {} root '{}' file '{}' type {} flags {:#x} -> {:#x}", user,
                 root_name, file, type, flags & 0xF, ctx.r3.u32);
}

extern "C" REX_FUNC(__imp__XamContentClose) {
    const std::string root_name = GuestString(base, ctx.r3.u32);
    if (band3::content::UnmountLiveRoot(root_name)) {
        rex::ppc::HostToGuestFunction<CloseLive>(ctx, base);
        REXLOG_DEBUG("content: closed {}", root_name);
        return;
    }
    (*g_sdk_close)(ctx, base);
    REXLOG_DEBUG("content: Close root '{}' -> {:#x}", root_name, ctx.r3.u32);
}

extern "C" REX_FUNC(__imp__XamContentGetCreator) {
    const uint32_t user = ctx.r3.u32;
    const auto* data = ContentData(base, ctx.r4.u32);
    if (LivePackage(data)) {
        rex::ppc::HostToGuestFunction<GetCreatorLive>(ctx, base);
        return;
    }
    if (ContentXuid(user, data)) {
        rex::ppc::HostToGuestFunction<GetCreatorForProfile>(ctx, base);
        return;
    }
    const std::string file = data ? data->file_name() : std::string();
    const uint32_t type = data ? static_cast<uint32_t>(data->content_type.get()) : 0;
    (*g_sdk_get_creator)(ctx, base);
    REXLOG_DEBUG("content: GetCreator user {} file '{}' type {} -> {:#x}", user, file, type,
                 ctx.r3.u32);
}

extern "C" REX_FUNC(__imp__XamContentDelete) {
    if (ContentXuid(ctx.r3.u32, ContentData(base, ctx.r4.u32))) {
        rex::ppc::HostToGuestFunction<DeleteForProfile>(ctx, base);
        return;
    }
    (*g_sdk_delete)(ctx, base);
}

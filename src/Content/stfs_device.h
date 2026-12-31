// A package file mounted as a VFS device. STFS packages are read through
// band3's StfsReader (stfs_reader.h), which opens a big pack on a network
// share in a few reads where the SDK's StfsContainerDevice makes thousands;
// anything else (SVOD) goes to the SDK's device.
#pragma once
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>
#include <rex/filesystem/device.h>
#include <rex/filesystem/entry.h>
#include "stfs_reader.h"

namespace band3::content {

// the package at path as a device at mount_path, initialized; nullptr if it
// can't be read
std::unique_ptr<rex::filesystem::Device> OpenPackageDevice(std::string_view mount_path,
                                                           const std::filesystem::path& path);

// where some of the game's bytes are on this PC
struct HostBytes {
    std::filesystem::path file;
    std::vector<StfsReader::Run> runs;
};
// `size` bytes at `offset` of a file on one of these devices, fewer at its end;
// none for another device's entry, or a package the SDK reads
HostBytes FindHostBytes(rex::filesystem::Entry& entry, uint64_t offset, uint64_t size);

}

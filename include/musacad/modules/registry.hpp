// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/modules/manifest.hpp"

namespace musacad::modules {

// The official list of modules, in the repository MusaCAD/modules. It holds only modules that
// MusaCAD publishes. The list is signed, and it has the SHA-256 of each module's zip, so what is
// installed is what was published wherever it came from. Nothing here uses the network.

/// Where the list and the zips are, each file by its name below it.
inline constexpr std::string_view kRegistryBase = "https://raw.githubusercontent.com/MusaCAD/modules/main/";
inline constexpr std::string_view kRegistryList = "index.signed.json";
inline constexpr std::size_t kLargestList = std::size_t{1} << 20;
inline constexpr std::size_t kLargestIcon = std::size_t{32} << 10;
inline constexpr std::size_t kLargestPackage = std::size_t{100} << 20;

/// The public keys (Ed25519, in hex) the list may be signed with. More than one while a key is
/// replaced by another.
[[nodiscard]] std::span<const std::string_view> registry_keys();

struct RegistryEntry {
    ModuleInfo info;     ///< the module.json; no folder, and no files of icons
    std::string icon;    ///< its picture as the text of an .svg, or empty
    std::string file;    ///< its zip, below kRegistryBase
    std::string sha256;  ///< of the zip, in hex
    std::uint64_t size = 0;
    std::string problem; ///< why this version of the program cannot use it; empty when it can
};

struct Registry {
    std::uint64_t serial = 0; ///< goes up with each list: a lower one than was seen is an old copy
    std::vector<RegistryEntry> modules;
};

/// Reads the signed list. False, with the reason, when none of `keys` signed it as it is or it
/// cannot be read; nothing in it was believed then.
[[nodiscard]] bool read_registry(std::string_view signed_list, std::span<const std::string_view> keys, Registry& out,
                                 std::string& error);

/// Installs `zip`, the bytes of `entry`'s file, as install_module does. Only when they are the
/// ones the list has, and the module inside is the one it describes.
[[nodiscard]] bool install_package(const RegistryEntry& entry, std::string_view zip, const std::string& folder, ModuleInfo& out,
                                   std::string& before, std::string& error);

} // namespace musacad::modules

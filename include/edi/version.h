// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// This file is part of the xxhh_edi plugin contract. It is header-only and
// must not depend on any implementation unit or on the Endstone SDK headers.
//
// Build target: Endstone 0.11.13 (Endstone API 0.11) for BDS 1.26.52.3.

#pragma once

#include <string_view>

namespace edi {

/// Plugin identity used by the Endstone plugin description (must match ^[a-z0-9_]+$).
inline constexpr std::string_view kPluginName = "xxhh_edi";
inline constexpr std::string_view kPluginVersion = "0.1.0";

/// Endstone API version the plugin is compiled against. The Endstone loader
/// rejects a C++ plugin whose description API version differs from the server.
inline constexpr std::string_view kEndstoneApiVersion = "0.11";

/// Bedrock Dedicated Server version this contract is verified against.
inline constexpr std::string_view kTargetBdsVersion = "1.26.52.3";
inline constexpr std::string_view kTargetMinecraftVersion = "1.26.52";

/// Main command registered by the plugin (without the leading slash).
inline constexpr std::string_view kMainCommand = "xedi";

/// Directory name of the plugin data folder, relative to the plugins folder.
inline constexpr std::string_view kDataFolderName = kPluginName;

/// File name of the SQLite database inside the plugin data folder.
inline constexpr std::string_view kDatabaseFileName = "xxhh_edi.db";
inline constexpr std::string_view kConfigFileName = "config.toml";
inline constexpr std::string_view kLangFolderName = "lang";

}  // namespace edi
// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Small standard-library-only helpers shared by the core implementation and
// the unit tests. Header-only; never includes an Endstone SDK header.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/types.h"

namespace edi {

/// ASCII lowercase copy (UTF-8 bytes above 0x7F are preserved).
[[nodiscard]] std::string to_lower(std::string_view text);

/// Trim ASCII whitespace from both ends.
[[nodiscard]] std::string_view trim(std::string_view text);

/// Case-insensitive ASCII comparison.
[[nodiscard]] bool iequals(std::string_view a, std::string_view b);

/// Split on ASCII whitespace, dropping empty tokens.
[[nodiscard]] std::vector<std::string> split_whitespace(std::string_view text);

/// Parse a signed base-10 integer that must consume the whole string.
[[nodiscard]] bool parse_int(std::string_view text, int &out);
[[nodiscard]] bool parse_uint(std::string_view text, unsigned int &out);
[[nodiscard]] bool parse_i64(std::string_view text, std::int64_t &out);

/// Strict unsigned 64-bit parser for tokens such as quantity/page.
[[nodiscard]] bool parse_size(std::string_view text, std::size_t &out);

/// Current wall clock in Unix epoch milliseconds (UTC).
[[nodiscard]] Timestamp system_now_ms();

/// Render a UUID byte array as the canonical lowercase hyphenated form.
[[nodiscard]] std::string uuid_to_string(const std::uint8_t bytes[16]);

/// Parse a canonical (or loosely formatted) UUID into 16 bytes. Fails on any
/// malformed component or a non-36/32-character input.
[[nodiscard]] bool uuid_from_string(std::string_view text, std::uint8_t out[16]);

/// Generate a random RFC-4122 version-4 UUID string (lowercase, hyphenated).
[[nodiscard]] std::string make_uuid_v4();

/// Strip all Minecraft section-sign colour sequences ("§a", "§l", ...).
[[nodiscard]] std::string strip_section_signs(std::string_view text);

/// Parse a scalar JSON array: ["a", 1, true, null, 1.5]. Returns false when
/// the text is not a flat array of scalars (nested containers are rejected).
[[nodiscard]] bool parse_scalar_json_array(std::string_view text, std::vector<std::string> &out);

}  // namespace edi
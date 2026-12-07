// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Minimal, dependency-free TOML subset reader used by config.toml and the
// lang/<locale>.toml files. Supports:
//   - comments (# ... at end of line, respecting quoted strings)
//   - [table] and [[array.of.tables]]
//   - key = value with bare or quoted keys
//   - basic strings with escapes, literal strings, integers, floats, booleans,
//     and single-line arrays (strings or scalars, trailing comma allowed)
//   - multi-line arrays (bracket balanced across lines)
//
// Dotted keys inside a table are kept as flat keys (the lang files rely on
// this: "common.error.player_only" is one message id, not a nested table).
//
// Not supported (and diagnosed as errors): datetime values, multi-line
// strings, inline tables. The plugin documents never use them.
//
// Header-only, standard library only.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace edi {

enum class TomlType : std::uint8_t {
    table = 0,
    array,
    string,
    integer,
    floating,
    boolean,
};

struct TomlValue {
    TomlType type{TomlType::table};
    std::string string_value{};
    std::int64_t int_value{0};
    double float_value{0.0};
    bool bool_value{false};
    /// Elements of an array (tables for [[array.of.tables]]).
    std::vector<TomlValue> array{};
    /// Table entries in source order.
    std::vector<std::pair<std::string, TomlValue>> table{};

    [[nodiscard]] bool is_table() const noexcept { return type == TomlType::table; }
    [[nodiscard]] bool is_array() const noexcept { return type == TomlType::array; }
    [[nodiscard]] bool is_string() const noexcept { return type == TomlType::string; }
    [[nodiscard]] bool is_integer() const noexcept { return type == TomlType::integer; }
    [[nodiscard]] bool is_floating() const noexcept { return type == TomlType::floating; }
    [[nodiscard]] bool is_boolean() const noexcept { return type == TomlType::boolean; }
    [[nodiscard]] bool is_number() const noexcept
    {
        return type == TomlType::integer || type == TomlType::floating;
    }

    /// First entry with the exact key, or nullptr.
    [[nodiscard]] const TomlValue *find(std::string_view key) const noexcept;
    [[nodiscard]] TomlValue *find(std::string_view key) noexcept;

    /// Descend a path such as "shop.items" (dot separated, flat keys only at
    /// the final component). Returns nullptr when any component is missing.
    [[nodiscard]] const TomlValue *find_path(std::string_view path) const noexcept;

    [[nodiscard]] std::int64_t as_int() const noexcept
    {
        if (type == TomlType::integer) {
            return int_value;
        }
        if (type == TomlType::floating) {
            return static_cast<std::int64_t>(float_value);
        }
        return 0;
    }
    [[nodiscard]] double as_double() const noexcept
    {
        if (type == TomlType::floating) {
            return float_value;
        }
        if (type == TomlType::integer) {
            return static_cast<double>(int_value);
        }
        return 0.0;
    }
};

struct TomlDocument {
    bool ok{false};
    std::string error{};   // human readable, "" when ok
    int error_line{0};     // 1-based line of the first error
    TomlValue root{TomlType::table};
};

/// Parse a TOML document. On failure `ok` is false and `error` names the line
/// and the offending token; the partial tree is not exposed.
[[nodiscard]] TomlDocument parse_toml(std::string_view text);

/// Escape a string for emission as a TOML basic string (quotes included).
[[nodiscard]] std::string toml_quote(std::string_view text);

}  // namespace edi
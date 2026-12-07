// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Header-only value types shared by every module. No Endstone dependency.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace edi {

/// Canonical player UUID: lowercase 36-character hyphenated form.
using Uuid = std::string;

/// Unix epoch milliseconds (UTC). 0 means "unset".
using Timestamp = std::int64_t;

/// Monetary amount in minor units. One major unit equals kMoneyScale minor units.
using Money = std::int64_t;

/// Fixed scale for money. All persistence and arithmetic uses minor units so
/// that balances never suffer binary floating point drift.
inline constexpr std::int64_t kMoneyScale = 100;

/// Hard upper bound for a single account balance, in minor units
/// (10^12 major units). Keeps headroom below std::int64_t overflow.
inline constexpr Money kMaxMoney = 1'000'000'000'000LL * kMoneyScale;

/// Maximum number of digits accepted by parse_money before rejecting input.
inline constexpr std::size_t kMaxMoneyTextLength = 24;

struct Vec3 {
    double x{0.0};
    double y{0.0};
    double z{0.0};
};

struct Rotation {
    float yaw{0.0F};
    float pitch{0.0F};
};

/// A point in a named dimension. `dimension` is a canonical Endstone dimension
/// name: "overworld", "nether" or "the_end" (the "minecraft:" prefix is
/// accepted on input and stripped by normalize_dimension()).
struct Position {
    std::string dimension{};
    Vec3 pos{};
    Rotation rot{};
};

struct PlayerRef {
    Uuid uuid{};
    std::string name{};
};

enum class StatusCode : std::uint8_t {
    ok = 0,
    invalid_argument,
    not_found,
    already_exists,
    permission_denied,
    cooldown,
    warmup,
    insufficient_funds,
    inventory_full,
    out_of_stock,
    limit_reached,
    conflict,
    cancelled,
    not_available,
    internal_error,
};

struct Status {
    StatusCode code{StatusCode::ok};
    std::string message{};

    [[nodiscard]] bool ok() const noexcept { return code == StatusCode::ok; }
    explicit operator bool() const noexcept { return ok(); }

    static Status success() { return {}; }

    static Status failure(StatusCode code, std::string message = {})
    {
        return Status{code, std::move(message)};
    }
};

template <typename T>
struct Outcome {
    Status status{};
    T value{};

    [[nodiscard]] bool ok() const noexcept { return status.ok(); }
    explicit operator bool() const noexcept { return ok(); }
};

template <>
struct Outcome<void> {
    Status status{};

    [[nodiscard]] bool ok() const noexcept { return status.ok(); }
    explicit operator bool() const noexcept { return ok(); }
};

/// Validation helpers. Implemented by the core module (src/core/types.cpp).
[[nodiscard]] bool is_valid_player_name(std::string_view name);
[[nodiscard]] bool is_valid_uuid(std::string_view uuid);
[[nodiscard]] bool is_valid_key_name(std::string_view name);  // home/warp names
[[nodiscard]] std::string normalize_uuid(std::string_view uuid);
[[nodiscard]] std::string normalize_dimension(std::string_view dimension);

/// Parse a decimal amount ("1", "1.5", "1.23", optional leading '-').
/// Rejects more than two decimal places, non-finite text, and |value| > kMaxMoney.
[[nodiscard]] bool parse_money(std::string_view text, Money &out);

/// Format minor units as a decimal string with exactly two decimals ("1.23").
[[nodiscard]] std::string format_money(Money amount);

/// Format minor units with the configured currency suffix ("1.23 coins").
[[nodiscard]] std::string format_money(Money amount, std::string_view currency);

/// Clamp an amount into [0, kMaxMoney].
[[nodiscard]] Money clamp_money(Money amount) noexcept;

}  // namespace edi
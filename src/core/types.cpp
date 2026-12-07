// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/types.h"

#include <limits>

#include "edi/core/contract.h"
#include "edi/core/internal/util.h"

namespace edi {
namespace {

[[nodiscard]] bool has_control_or_section(std::string_view text)
{
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x20 || c == 0x7F) {
            return true;
        }
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA7) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool is_valid_player_name(std::string_view name)
{
    if (name.empty() || name.size() > kMaxPlayerNameLength) {
        return false;
    }
    if (name.front() == ' ' || name.back() == ' ') {
        return false;
    }
    if (has_control_or_section(name)) {
        return false;
    }
    // Disallow characters that would break command/form encoding.
    return name.find('/') == std::string_view::npos && name.find('"') == std::string_view::npos &&
           name.find('\n') == std::string_view::npos;
}

bool is_valid_uuid(std::string_view uuid)
{
    std::uint8_t bytes[16] = {};
    return uuid_from_string(uuid, bytes);
}

bool is_valid_key_name(std::string_view name)
{
    if (name.empty() || name.size() > kMaxKeyNameLength) {
        return false;
    }
    if (name.front() == ' ' || name.back() == ' ') {
        return false;
    }
    if (has_control_or_section(name)) {
        return false;
    }
    return name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos;
}

std::string normalize_uuid(std::string_view uuid)
{
    std::uint8_t bytes[16] = {};
    if (!uuid_from_string(uuid, bytes)) {
        return std::string();
    }
    return uuid_to_string(bytes);
}

std::string normalize_dimension(std::string_view dimension)
{
    std::string value = to_lower(trim(dimension));
    constexpr std::string_view prefix = "minecraft:";
    if (value.size() > prefix.size() && value.compare(0, prefix.size(), prefix) == 0) {
        value.erase(0, prefix.size());
    }
    if (value == "end") {
        return "the_end";
    }
    if (value == "the_nether") {
        return "nether";
    }
    if (value == "overworld" || value == "nether" || value == "the_end") {
        return value;
    }
    if (value.empty()) {
        return "overworld";
    }
    return value;
}

bool parse_money(std::string_view text, Money &out)
{
    text = trim(text);
    if (text.empty() || text.size() > kMaxMoneyTextLength) {
        return false;
    }

    std::size_t i = 0;
    bool negative = false;
    if (text[i] == '+' || text[i] == '-') {
        negative = text[i] == '-';
        ++i;
    }
    if (i >= text.size()) {
        return false;
    }

    // Integer part: at least one digit, no leading separator.
    std::int64_t major = 0;
    const std::int64_t major_limit = kMaxMoney / kMoneyScale + 1;
    bool any_digit = false;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        any_digit = true;
        const int digit = text[i] - '0';
        if (major > (major_limit - digit) / 10) {
            return false;
        }
        major = major * 10 + digit;
        ++i;
    }
    if (!any_digit) {
        return false;
    }

    std::int64_t frac = 0;
    if (i < text.size() && text[i] == '.') {
        ++i;
        int digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            if (digits >= 2) {
                return false;
            }
            frac = frac * 10 + (text[i] - '0');
            ++digits;
            ++i;
        }
        if (digits == 0) {
            return false;
        }
        if (digits == 1) {
            frac *= 10;
        }
    }
    if (i != text.size()) {
        return false;
    }

    if (major > (kMaxMoney - frac) / kMoneyScale) {
        return false;
    }
    const std::int64_t value = major * kMoneyScale + frac;
    if (value > kMaxMoney) {
        return false;
    }
    out = negative ? -value : value;
    return true;
}

std::string format_money(Money amount)
{
    const bool negative = amount < 0;
    const std::uint64_t magnitude =
        negative ? static_cast<std::uint64_t>(-(amount + 1)) + 1U : static_cast<std::uint64_t>(amount);
    const std::uint64_t major = magnitude / static_cast<std::uint64_t>(kMoneyScale);
    const std::uint64_t minor = magnitude % static_cast<std::uint64_t>(kMoneyScale);

    std::string out;
    out.reserve(24);
    if (negative) {
        out.push_back('-');
    }
    out += std::to_string(major);
    out.push_back('.');
    out.push_back(static_cast<char>('0' + (minor / 10) % 10));
    out.push_back(static_cast<char>('0' + minor % 10));
    return out;
}

std::string format_money(Money amount, std::string_view currency)
{
    std::string out = format_money(amount);
    if (!currency.empty()) {
        out.push_back(' ');
        out.append(currency);
    }
    return out;
}

Money clamp_money(Money amount) noexcept
{
    if (amount < 0) {
        return 0;
    }
    if (amount > kMaxMoney) {
        return kMaxMoney;
    }
    return amount;
}

}  // namespace edi
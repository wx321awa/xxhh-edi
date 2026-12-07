// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Private helpers shared by the teleport module translation units and by the
// home / suicide modules (they only depend on the public edi/core contracts).
// Standard library + edi headers only: no Endstone SDK header, no src/core
// private header.
//
// Command surface note:
//   /tp is intentionally NOT provided by the plugin: this module binds no /tp
//   handler and the server keeps the built-in BDS /tp command. The operator
//   "bring a player" flow is /tphere (a separate command, not a /tp alias).
//   The frozen contract table (t2) still declares /tp; deleting that line is a
//   core-scope change.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/config.h"
#include "edi/core/messaging.h"
#include "edi/core/types.h"

namespace edi::teleport {

inline constexpr std::string_view kPermissionBypassCooldown = "xxhh_edi.teleport.bypass.cooldown";
inline constexpr std::string_view kPermissionBypassWarmup = "xxhh_edi.teleport.bypass.warmup";

/// ASCII case-insensitive comparison (UTF-8 bytes above 0x7F compare verbatim).
[[nodiscard]] inline bool iequals(std::string_view left, std::string_view right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(left[i]);
        const unsigned char b = static_cast<unsigned char>(right[i]);
        const unsigned char al = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
        const unsigned char bl = (b >= 'A' && b <= 'Z') ? static_cast<unsigned char>(b - 'A' + 'a') : b;
        if (al != bl) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

[[nodiscard]] inline bool is_chinese_locale(std::string_view locale)
{
    return locale.size() >= 2 && (locale[0] == 'z' || locale[0] == 'Z') &&
           (locale[1] == 'h' || locale[1] == 'H');
}

/// Pick a localized literal that is not part of the shipped language files.
[[nodiscard]] inline std::string local_text(std::string_view locale, std::string_view en, std::string_view zh)
{
    return std::string(is_chinese_locale(locale) ? zh : en);
}

/// Translate a shipped key and fall back to an explicit literal when the key is
/// absent (MessageService returns the key itself in that case).
[[nodiscard]] inline std::string key_or(IMessageService &messages, std::string_view key, std::string_view locale,
                                        std::string_view en, std::string_view zh)
{
    std::string text = messages.translate(key, {}, locale);
    if (text == key) {
        return local_text(locale, en, zh);
    }
    return text;
}

/// Apply the configured chat prefix to a raw line.
[[nodiscard]] inline std::string prefix_text(const Config &config, std::string_view text)
{
    if (config.messages.prefix.empty()) {
        return std::string(text);
    }
    return config.messages.prefix + " " + std::string(text);
}

/// Format a stored position as "dimension x y z" using one decimal place.
[[nodiscard]] inline std::string format_position(const Position &position)
{
    std::ostringstream out;
    out << (position.dimension.empty() ? std::string_view("overworld") : std::string_view(position.dimension))
        << ' ' << std::fixed << std::setprecision(1) << position.pos.x << ' ' << position.pos.y << ' '
        << position.pos.z;
    return out.str();
}

/// Parse "<dimension> x y z" or "x y z" into a Position. Coordinates must be
/// finite and inside the Minecraft world bounds; the dimension defaults to
/// "overworld" when omitted. Mirrors format_position() so stored coordinates can
/// round-trip through configuration and tooling.
[[nodiscard]] inline bool parse_position_text(std::string_view text, Position &out)
{
    std::vector<std::string> tokens;
    std::size_t cursor = 0;
    while (cursor < text.size()) {
        while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\t')) {
            ++cursor;
        }
        const std::size_t start = cursor;
        while (cursor < text.size() && text[cursor] != ' ' && text[cursor] != '\t') {
            ++cursor;
        }
        if (cursor > start) {
            tokens.emplace_back(text.substr(start, cursor - start));
        }
    }
    if (tokens.size() != 3 && tokens.size() != 4) {
        return false;
    }

    Position parsed;
    std::size_t index = 0;
    if (tokens.size() == 4) {
        parsed.dimension = normalize_dimension(tokens[0]);
        if (parsed.dimension != "overworld" && parsed.dimension != "nether" && parsed.dimension != "the_end") {
            return false;
        }
        index = 1;
    }
    else {
        parsed.dimension = "overworld";
    }

    double values[3] = {0.0, 0.0, 0.0};
    for (int i = 0; i < 3; ++i) {
        const std::string &token = tokens[index + static_cast<std::size_t>(i)];
        if (token.empty() || token.size() > 24) {
            return false;
        }
        char *end = nullptr;
        const double value = std::strtod(token.c_str(), &end);
        if (end == nullptr || *end != '\0' || !std::isfinite(value) || std::fabs(value) > 30'000'000.0) {
            return false;
        }
        values[i] = value;
    }
    parsed.pos = Vec3{values[0], values[1], values[2]};
    out = parsed;
    return true;
}

}  // namespace edi::teleport
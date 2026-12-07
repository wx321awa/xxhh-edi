// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Messaging / i18n contract. Message templates live in
// plugins/xxhh_edi/lang/<locale>.toml and use ${name} placeholders. The core
// module strips the leading section sign from templates when a client cannot
// render it and applies the configured prefix.
// Header-only: standard library + edi headers only.

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "edi/core/types.h"

namespace edi {

using Placeholder = std::pair<std::string, std::string>;
using Placeholders = std::vector<Placeholder>;

class IMessageService {
public:
    virtual ~IMessageService() = default;

    /// Look up `key` for `locale`, substitute placeholders and return the
    /// rendered text. Missing keys return "key" itself and log once at warning.
    [[nodiscard]] virtual std::string translate(std::string_view key, const Placeholders &placeholders,
                                                std::string_view locale) const = 0;

    /// Substitute ${name} placeholders in an arbitrary template.
    [[nodiscard]] virtual std::string render(std::string_view template_text,
                                             const Placeholders &placeholders) const = 0;

    /// Locale configured for a player (persisted on login), falling back to the
    /// default locale.
    [[nodiscard]] virtual std::string locale_of(const Uuid &player_uuid) const = 0;

    virtual void send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {}) = 0;
    virtual void send_error(const Uuid &player_uuid, std::string_view key,
                            const Placeholders &placeholders = {}) = 0;
    virtual void send_raw(const Uuid &player_uuid, std::string_view text) = 0;
    virtual void broadcast(std::string_view key, const Placeholders &placeholders = {}) = 0;
    virtual void send_console(std::string_view text) = 0;
    virtual void send_console_error(std::string_view text) = 0;
};

}  // namespace edi
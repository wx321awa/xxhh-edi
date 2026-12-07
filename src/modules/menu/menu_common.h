// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Internal helpers shared by the menu module translation units. Everything in
// this header is private to src/modules/menu: modules only see the public
// include/edi contracts. Standard library + edi headers only (no Endstone SDK
// header, no src/core private header).

#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/command.h"
#include "edi/core/config.h"
#include "edi/core/contract.h"
#include "edi/core/database.h"
#include "edi/core/event.h"
#include "edi/core/form.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

namespace edi::menu {

/// Command/permission nodes owned by the menu module (see contract.h).
inline constexpr std::string_view kPermissionCommandMenu = "xxhh_edi.command.menu";
inline constexpr std::string_view kPermissionClockMenu = "xxhh_edi.menu.clock";
inline constexpr std::string_view kPermissionBypassCooldown = "xxhh_edi.teleport.bypass.cooldown";
inline constexpr std::string_view kPermissionBypassWarmup = "xxhh_edi.teleport.bypass.warmup";
inline constexpr std::string_view kPermissionHomesUnlimited = "xxhh_edi.homes.unlimited";

/// Everything the controller needs. The core hands these out in ModuleContext;
/// unit tests build the same struct from fakes. `config` is mutable because the
/// teleport page temporarily widens menu.page_size while capturing a module
/// page (the value is restored immediately after the call).
struct MenuDeps {
    Config &config;
    ILogger &log;
    IClock &clock;
    IFormService &forms;
    IMessageService &messages;
    IPermissionService &permissions;
    IWorldAccess &world;
    IMenuEntryRegistry &entries;
    ICommandRegistrar &commands;
    ITaskScheduler &tasks;
    IAccountRepository &accounts;
    IHomeRepository &homes;
    IWarpRepository &warps;
    ITransactionLog &transactions;
    IPlayerStateRepository &player_state;
    ICooldownService &cooldowns;
};

/// One row of the hub. `builtin` rows are synthesized by the menu module when
/// no feature module contributed an entry with the same id; they never replace
/// a registered entry.
struct HubItem {
    std::string id;
    std::string label;
    int order{100};
    bool builtin{false};
};

/// Which built-in section a page belongs to. The ids match the kMenuEntry*
/// constants plus "teleport", which no module owns explicitly.
enum class Section : std::uint8_t {
    teleport = 0,
    home,
    warp,
    shop,
    balance,
    suicide,
    unknown,
};

[[nodiscard]] Section section_of(std::string_view id) noexcept;
[[nodiscard]] std::string_view section_id(Section section) noexcept;
[[nodiscard]] int section_order(Section section) noexcept;

/// True for close/back/prev/next and the module-specific action prefixes.
[[nodiscard]] bool is_right_click(InteractAction action) noexcept;

/// Compare two item ids ignoring case and an optional "minecraft:" namespace.
[[nodiscard]] bool same_item(std::string_view left, std::string_view right);

/// Locale for a player, falling back to config.messages.default_locale.
[[nodiscard]] std::string locale_of(IMessageService &messages, const Config &config, const PlayerRef &player);

[[nodiscard]] bool is_chinese_locale(std::string_view locale) noexcept;

/// Pick a localized literal that is not part of the shipped language files.
[[nodiscard]] std::string local_text(std::string_view locale, std::string_view en, std::string_view zh);

/// Translate a shipped key and fall back to an explicit literal when the key
/// is absent (MessageService returns the key itself in that case).
[[nodiscard]] std::string key_or(IMessageService &messages, std::string_view key, std::string_view locale,
                                 std::string_view en, std::string_view zh);

/// Label for a registered entry: "menu.*" labels are language keys, anything
/// else is already display text.
[[nodiscard]] std::string entry_label(IMessageService &messages, const MenuEntry &entry, std::string_view locale);

/// Localized label for a built-in section ("menu.entry.<id>").
[[nodiscard]] std::string section_label(IMessageService &messages, Section section, std::string_view locale);

/// Clamp helpers used by the pager.
[[nodiscard]] int clamp_int(int value, int low, int high) noexcept;
[[nodiscard]] int page_count(int item_count, int page_size) noexcept;

/// "name  x, y, z (dimension)" without exposing more precision than useful.
[[nodiscard]] std::string format_position(const Position &position);

/// Prefix a raw line with the configured chat prefix (MessageService::send_raw
/// does not add one).
[[nodiscard]] std::string prefix_text(const Config &config, std::string_view text);

[[nodiscard]] bool all_ascii_digits(std::string_view text) noexcept;

/// Shorten text so a malformed label cannot exceed the contract limit.
[[nodiscard]] std::string truncate_text(std::string text, std::size_t max_length = kMaxFormTextLength);

/// True when the player has at least one of the nodes.
[[nodiscard]] bool has_any_permission(IPermissionService &permissions, const Uuid &uuid,
                                      std::initializer_list<std::string_view> nodes);

/// Commands of one module the player is allowed to see, in contract order.
/// `names` optionally restricts the result to an explicit allow-list.
[[nodiscard]] std::vector<const CommandSpec *> permitted_commands(IPermissionService &permissions,
                                                                  const Uuid &uuid, ModuleId module,
                                                                  std::initializer_list<std::string_view> names = {});

/// The permission nodes that make a built-in section useful for the player.
[[nodiscard]] bool section_visible(const Config &config, IPermissionService &permissions, const Uuid &uuid,
                                   Section section);

}  // namespace edi::menu
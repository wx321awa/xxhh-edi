// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "menu_common.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace edi::menu {
namespace {

[[nodiscard]] std::string ascii_lower(std::string_view text)
{
    std::string lowered;
    lowered.reserve(text.size());
    for (const char c : text) {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return lowered;
}

[[nodiscard]] std::string_view without_namespace(std::string_view item)
{
    const std::size_t colon = item.find(':');
    return colon == std::string_view::npos ? item : item.substr(colon + 1);
}

[[nodiscard]] bool name_in(std::initializer_list<std::string_view> names, std::string_view name)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

/// Permission nodes per built-in section. Keeping them here (instead of
/// deriving them from kCommands) also covers operator-only commands such as
/// /tp whose presence should not hide the teleport page from a normal player.
struct SectionNodes {
    Section section;
    std::array<std::string_view, 8> nodes;
    std::size_t count;
};

constexpr std::array<SectionNodes, 6> kSectionNodes{{
    {Section::teleport,
     {"xxhh_edi.command.tpa", "xxhh_edi.command.tpahere", "xxhh_edi.command.tpaccept",
      "xxhh_edi.command.tpdeny", "xxhh_edi.command.tp", "xxhh_edi.command.tphere",
      "xxhh_edi.command.back", "xxhh_edi.command.spawn"},
     8},
    {Section::home,
     {"xxhh_edi.command.sethome", "xxhh_edi.command.home", "xxhh_edi.command.delhome",
      "xxhh_edi.command.homes", "", "", "", ""},
     4},
    {Section::warp,
     {"xxhh_edi.command.setwarp", "xxhh_edi.command.warp", "xxhh_edi.command.delwarp",
      "xxhh_edi.command.warps", "", "", "", ""},
     4},
    {Section::shop, {"xxhh_edi.command.shop", "", "", "", "", "", "", ""}, 1},
    {Section::balance,
     {"xxhh_edi.command.balance", "xxhh_edi.command.pay", "xxhh_edi.command.baltop", "", "", "", "", ""},
     3},
    {Section::suicide, {"xxhh_edi.command.suicide", "", "", "", "", "", "", ""}, 1},
}};

[[nodiscard]] bool module_switch(const Config &config, Section section) noexcept
{
    switch (section) {
        case Section::teleport:
            return config.modules.teleport && config.teleport.enabled;
        case Section::home:
        case Section::warp:
            return config.modules.home && config.homes.enabled;
        case Section::shop:
            return config.modules.shop && config.shop.enabled;
        case Section::balance:
            return config.modules.economy && config.economy.enabled && config.menu.show_balance;
        case Section::suicide:
            return config.modules.suicide;
        case Section::unknown:
            return false;
    }
    return false;
}

}  // namespace

Section section_of(std::string_view id) noexcept
{
    if (id == kMenuEntryHome) {
        return Section::home;
    }
    if (id == kMenuEntryWarp) {
        return Section::warp;
    }
    if (id == kMenuEntryShop) {
        return Section::shop;
    }
    if (id == kMenuEntryBalance) {
        return Section::balance;
    }
    if (id == kMenuEntrySuicide) {
        return Section::suicide;
    }
    if (id == "teleport") {
        return Section::teleport;
    }
    return Section::unknown;
}

std::string_view section_id(Section section) noexcept
{
    switch (section) {
        case Section::teleport:
            return "teleport";
        case Section::home:
            return kMenuEntryHome;
        case Section::warp:
            return kMenuEntryWarp;
        case Section::shop:
            return kMenuEntryShop;
        case Section::balance:
            return kMenuEntryBalance;
        case Section::suicide:
            return kMenuEntrySuicide;
        case Section::unknown:
            return "";
    }
    return "";
}

int section_order(Section section) noexcept
{
    switch (section) {
        case Section::teleport:
            return 10;
        case Section::home:
            return 20;
        case Section::warp:
            return 30;
        case Section::shop:
            return 40;
        case Section::balance:
            return 50;
        case Section::suicide:
            return 60;
        case Section::unknown:
            return 100;
    }
    return 100;
}

bool is_right_click(InteractAction action) noexcept
{
    return action == InteractAction::right_click_air || action == InteractAction::right_click_block;
}

bool same_item(std::string_view left, std::string_view right)
{
    const std::string_view a = without_namespace(left);
    const std::string_view b = without_namespace(right);
    if (a.empty() || b.empty()) {
        return false;
    }
    return ascii_lower(a) == ascii_lower(b);
}

std::string locale_of(IMessageService &messages, const Config &config, const PlayerRef &player)
{
    std::string locale = messages.locale_of(player.uuid);
    if (locale.empty()) {
        locale = config.messages.default_locale;
    }
    return locale;
}

bool is_chinese_locale(std::string_view locale) noexcept
{
    return locale.size() >= 2 && (locale[0] == 'z' || locale[0] == 'Z') && (locale[1] == 'h' || locale[1] == 'H');
}

std::string local_text(std::string_view locale, std::string_view en, std::string_view zh)
{
    return is_chinese_locale(locale) ? std::string(zh) : std::string(en);
}

std::string key_or(IMessageService &messages, std::string_view key, std::string_view locale, std::string_view en,
                   std::string_view zh)
{
    std::string text = messages.translate(key, {}, locale);
    if (text == key) {
        text = local_text(locale, en, zh);
    }
    return text;
}

std::string entry_label(IMessageService &messages, const MenuEntry &entry, std::string_view locale)
{
    if (entry.label.empty()) {
        return entry.id;
    }
    if (entry.label.rfind("menu.", 0) != 0) {
        return entry.label;
    }
    const std::string translated = messages.translate(entry.label, {}, locale);
    if (translated == entry.label) {
        return entry.label;
    }
    return translated;
}

std::string section_label(IMessageService &messages, Section section, std::string_view locale)
{
    const std::string_view id = section_id(section);
    if (id.empty()) {
        return {};
    }
    if (section == Section::teleport) {
        // No shipped language key exists for the teleport section; use the
        // built-in literal so MessageService does not log a missing key.
        return local_text(locale, "Teleport", "传送");
    }
    const std::string key = "menu.entry." + std::string(id);
    std::string text = messages.translate(key, {}, locale);
    if (text != key) {
        return text;
    }
    switch (section) {
        case Section::teleport:
            return local_text(locale, "Teleport", "传送");
        case Section::home:
            return local_text(locale, "Homes", "家");
        case Section::warp:
            return local_text(locale, "Warps", "传送点");
        case Section::shop:
            return local_text(locale, "Shop", "商店");
        case Section::balance:
            return local_text(locale, "Balance", "余额");
        case Section::suicide:
            return local_text(locale, "Suicide", "自杀");
        case Section::unknown:
            return std::string(id);
    }
    return std::string(id);
}

int clamp_int(int value, int low, int high) noexcept
{
    if (high < low) {
        return low;
    }
    return value < low ? low : (value > high ? high : value);
}

int page_count(int item_count, int page_size) noexcept
{
    if (page_size <= 0) {
        return 1;
    }
    if (item_count <= 0) {
        return 1;
    }
    return (item_count + page_size - 1) / page_size;
}

std::string format_position(const Position &position)
{
    const auto coordinate = [](double value) {
        return std::to_string(static_cast<long long>(std::llround(value)));
    };
    std::string text = coordinate(position.pos.x) + ", " + coordinate(position.pos.y) + ", " +
                       coordinate(position.pos.z);
    if (!position.dimension.empty()) {
        text += "  (" + position.dimension + ")";
    }
    return text;
}

std::string prefix_text(const Config &config, std::string_view text)
{
    if (config.messages.prefix.empty()) {
        return std::string(text);
    }
    return config.messages.prefix + " " + std::string(text);
}

bool all_ascii_digits(std::string_view text) noexcept
{
    if (text.empty()) {
        return false;
    }
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

std::string truncate_text(std::string text, std::size_t max_length)
{
    if (text.size() > max_length) {
        text.resize(max_length);
    }
    return text;
}

bool has_any_permission(IPermissionService &permissions, const Uuid &uuid, std::initializer_list<std::string_view> nodes)
{
    for (const std::string_view node : nodes) {
        if (!node.empty() && permissions.has(uuid, node)) {
            return true;
        }
    }
    return false;
}

std::vector<const CommandSpec *> permitted_commands(IPermissionService &permissions, const Uuid &uuid, ModuleId module,
                                                    std::initializer_list<std::string_view> names)
{
    std::vector<const CommandSpec *> commands;
    for (const CommandSpec &spec : kCommands) {
        if (spec.module != module) {
            continue;
        }
        if (names.size() != 0 && !name_in(names, spec.name)) {
            continue;
        }
        if (!spec.permission.empty() && !permissions.has(uuid, spec.permission)) {
            continue;
        }
        commands.push_back(&spec);
    }
    return commands;
}

bool section_visible(const Config &config, IPermissionService &permissions, const Uuid &uuid, Section section)
{
    if (section == Section::unknown || !module_switch(config, section)) {
        return false;
    }
    for (const SectionNodes &entry : kSectionNodes) {
        if (entry.section != section) {
            continue;
        }
        for (std::size_t i = 0; i < entry.count; ++i) {
            if (permissions.has(uuid, entry.nodes[i])) {
                return true;
            }
        }
        return false;
    }
    return false;
}

}  // namespace edi::menu
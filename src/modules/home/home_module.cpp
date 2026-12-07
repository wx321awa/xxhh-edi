// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Home module: /sethome /home /delhome /homes /setwarp /warp /delwarp /warps.
// Registers the "home" and "warp" menu entries so the clock menu opens the
// paginated home/warp pages this module owns instead of its generic command
// list.

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "home_service_impl.h"

#include "modules/teleport/teleport_common.h"

#include "edi/core/internal/module_catalog.h"

namespace {

using edi::home::HomeDeps;

constexpr int kMenuOrderHome = 20;
constexpr int kMenuOrderWarp = 30;

class HomeModule final : public edi::IModule {
public:
    [[nodiscard]] edi::ModuleId id() const override { return edi::ModuleId::home; }
    [[nodiscard]] std::string_view name() const override { return "home"; }

    edi::Status initialize(edi::ModuleContext &context) override;
    void shutdown() override;

private:
    bool cmd_sethome(edi::CommandInvocation &invocation);
    bool cmd_home(edi::CommandInvocation &invocation);
    bool cmd_delhome(edi::CommandInvocation &invocation);
    bool cmd_homes(edi::CommandInvocation &invocation);
    bool cmd_setwarp(edi::CommandInvocation &invocation);
    bool cmd_warp(edi::CommandInvocation &invocation);
    bool cmd_delwarp(edi::CommandInvocation &invocation);
    bool cmd_warps(edi::CommandInvocation &invocation);

    void send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders = {},
              bool error = false);
    void send_local(edi::CommandInvocation &invocation, std::string_view en, std::string_view zh, bool error = false);
    void report(edi::CommandInvocation &invocation, const edi::Status &status, std::string_view name, bool home_scope);
    void report_teleport(edi::CommandInvocation &invocation, const edi::Status &status, std::string_view name,
                         bool home_scope);
    [[nodiscard]] std::string locale_of(const edi::ISender &sender) const;
    [[nodiscard]] std::optional<edi::Position> player_position(const edi::CommandInvocation &invocation) const;

    edi::Config *config_{nullptr};
    edi::ILogger *log_{nullptr};
    edi::IMessageService *messages_{nullptr};
    edi::IWorldAccess *world_{nullptr};
    edi::ICooldownService *cooldowns_{nullptr};
    edi::IPermissionService *permissions_{nullptr};
    edi::IMenuEntryRegistry *menu_entries_{nullptr};
    edi::home::WarmupRegistry warmups_;
    std::unique_ptr<edi::home::HomeService> homes_;
    std::unique_ptr<edi::home::WarpService> warps_;
};

std::string HomeModule::locale_of(const edi::ISender &sender) const
{
    if (sender.is_player()) {
        return messages_->locale_of(sender.uuid());
    }
    return config_->messages.default_locale;
}

void HomeModule::send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders,
                      bool error)
{
    if (invocation.sender.is_player()) {
        if (error) {
            messages_->send_error(invocation.sender.uuid(), key, placeholders);
        }
        else {
            messages_->send(invocation.sender.uuid(), key, placeholders);
        }
        return;
    }
    const std::string text = messages_->translate(key, placeholders, config_->messages.default_locale);
    if (error) {
        messages_->send_console_error(text);
    }
    else {
        messages_->send_console(text);
    }
}

void HomeModule::send_local(edi::CommandInvocation &invocation, std::string_view en, std::string_view zh, bool error)
{
    const std::string text =
        edi::teleport::prefix_text(*config_, edi::teleport::local_text(locale_of(invocation.sender), en, zh));
    if (error) {
        invocation.sender.send_error(text);
    }
    else {
        invocation.sender.send_message(text);
    }
}

void HomeModule::report(edi::CommandInvocation &invocation, const edi::Status &status, std::string_view name,
                        bool home_scope)
{
    switch (status.code) {
        case edi::StatusCode::ok:
            return;
        case edi::StatusCode::cooldown:
            send(invocation, "common.error.cooldown", {{"seconds", status.message.empty() ? "?" : status.message}},
                 true);
            return;
        case edi::StatusCode::not_found:
            if (home_scope) {
                send(invocation, "home.not_found", {{"name", std::string(name)}}, true);
            }
            else {
                send(invocation, "warp.not_found", {{"name", std::string(name)}}, true);
            }
            return;
        case edi::StatusCode::limit_reached: {
            const int limit = home_scope && homes_ != nullptr && invocation.sender.is_player()
                                  ? homes_->max_homes(invocation.sender.uuid())
                                  : config_->homes.max_homes;
            send(invocation, "home.limit", {{"limit", std::to_string(limit)}}, true);
            return;
        }
        case edi::StatusCode::already_exists:
            send_local(invocation, "A home with that name already exists.",
                       "同名的家已存在。", true);
            return;
        case edi::StatusCode::invalid_argument:
            send(invocation, "common.error.invalid_name", {{"name", std::string(name)}}, true);
            return;
        case edi::StatusCode::not_available:
            send(invocation, "common.error.not_available", {}, true);
            return;
        case edi::StatusCode::permission_denied:
            send(invocation, "common.error.no_permission", {}, true);
            return;
        default:
            invocation.sender
                .send_error(edi::teleport::local_text(locale_of(invocation.sender), "Request failed: ", "操作失败：") +
                            status.message);
            return;
    }
}

void HomeModule::report_teleport(edi::CommandInvocation &invocation, const edi::Status &status,
                                 std::string_view name, bool home_scope)
{
    if (!status && status.code == edi::StatusCode::invalid_argument && status.message == "ambiguous") {
        if (home_scope) {
            send_local(invocation, "You have more than one home; use /home <name>.",
                       "你有多个家，请使用 /home <名称>。", true);
        }
        else {
            send_local(invocation, "There is more than one warp; use /warp <name>.",
                       "有多个传送点，请使用 /warp <名称>。", true);
        }
        return;
    }
    if (!status && status.code == edi::StatusCode::not_found && status.message == "no homes") {
        send(invocation, "home.none", {}, true);
        return;
    }
    if (!status && status.code == edi::StatusCode::not_found && status.message == "no warps") {
        send(invocation, "warp.none", {}, true);
        return;
    }
    if (!status && status.code == edi::StatusCode::not_available &&
        status.message.find("cross-dimension") != std::string::npos) {
        send_local(invocation, "Cross-dimension teleport is disabled on this server.",
                   "本服务器已禁用跨维度传送。", true);
        return;
    }
    if (!status && status.code == edi::StatusCode::not_available &&
        status.message.find("safe landing") != std::string::npos) {
        send_local(invocation, "There is no safe landing position at the destination.",
                   "目的地没有安全的落脚点。", true);
        return;
    }
    report(invocation, status, name, home_scope);
}

std::optional<edi::Position> HomeModule::player_position(const edi::CommandInvocation &invocation) const
{
    if (!invocation.sender.is_player()) {
        return std::nullopt;
    }
    return world_->player_position(invocation.sender.uuid());
}

edi::Status HomeModule::initialize(edi::ModuleContext &context)
{
    config_ = &context.config;
    log_ = &context.log;
    messages_ = &context.messages;
    world_ = &context.world;
    cooldowns_ = &context.cooldowns;
    permissions_ = &context.permissions;
    menu_entries_ = &context.menu_entries;

    HomeDeps deps{context.config,      context.log,        context.clock,       context.messages,
                  context.cooldowns,   context.world,      context.permissions, context.homes,
                  context.warps,       context.forms};
    homes_ = std::make_unique<edi::home::HomeService>(deps, warmups_);
    warps_ = std::make_unique<edi::home::WarpService>(deps, warmups_);

    context.commands.bind("sethome", [this](edi::CommandInvocation &inv) { return cmd_sethome(inv); });
    context.commands.bind("home", [this](edi::CommandInvocation &inv) { return cmd_home(inv); });
    context.commands.bind("delhome", [this](edi::CommandInvocation &inv) { return cmd_delhome(inv); });
    context.commands.bind("homes", [this](edi::CommandInvocation &inv) { return cmd_homes(inv); });
    context.commands.bind("setwarp", [this](edi::CommandInvocation &inv) { return cmd_setwarp(inv); });
    context.commands.bind("warp", [this](edi::CommandInvocation &inv) { return cmd_warp(inv); });
    context.commands.bind("delwarp", [this](edi::CommandInvocation &inv) { return cmd_delwarp(inv); });
    context.commands.bind("warps", [this](edi::CommandInvocation &inv) { return cmd_warps(inv); });

    edi::MenuEntry home_entry;
    home_entry.id = std::string(edi::kMenuEntryHome);
    home_entry.label = context.messages.translate("menu.entry.home", {}, context.config.messages.default_locale);
    home_entry.order = kMenuOrderHome;
    home_entry.permission = std::string(edi::home::kPermissionHomeCommand);
    home_entry.visible = [this](const edi::MenuContext &) {
        return config_ != nullptr && config_->homes.enabled;
    };
    home_entry.open = [this](const edi::MenuContext &menu) {
        if (homes_ != nullptr) {
            homes_->open_home_menu(menu.player, 1, menu.forms, menu.permissions);
        }
    };
    context.menu_entries.add(std::move(home_entry));

    edi::MenuEntry warp_entry;
    warp_entry.id = std::string(edi::kMenuEntryWarp);
    warp_entry.label = context.messages.translate("menu.entry.warp", {}, context.config.messages.default_locale);
    warp_entry.order = kMenuOrderWarp;
    // No static permission on the entry: per-warp nodes (xxhh_edi.warp.<name>)
    // are checked when a warp is clicked, so a player holding only a specific
    // warp node still sees the entry.
    warp_entry.permission.clear();
    warp_entry.visible = [this](const edi::MenuContext &) {
        return config_ != nullptr && config_->warps.enabled;
    };
    warp_entry.open = [this](const edi::MenuContext &menu) {
        if (warps_ != nullptr) {
            warps_->open_warp_menu(menu.player, 1, menu.forms, menu.permissions);
        }
    };
    context.menu_entries.add(std::move(warp_entry));

    log_->info("home module initialized (homes and warps persist in SQLite)");
    return edi::Status::success();
}

void HomeModule::shutdown()
{
    if (cooldowns_ != nullptr) {
        warmups_.cancel_all(*cooldowns_, "module shutdown");
    }
    if (menu_entries_ != nullptr) {
        menu_entries_->remove(edi::kMenuEntryHome);
        menu_entries_->remove(edi::kMenuEntryWarp);
    }
    homes_.reset();
    warps_.reset();
    config_ = nullptr;
    log_ = nullptr;
    messages_ = nullptr;
    world_ = nullptr;
    cooldowns_ = nullptr;
    permissions_ = nullptr;
    menu_entries_ = nullptr;
}

// ---------------------------------------------------------------------------
// Homes
// ---------------------------------------------------------------------------

bool HomeModule::cmd_sethome(edi::CommandInvocation &invocation)
{
    if (!config_->homes.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() > 1) {
        return false;
    }
    const std::optional<edi::Position> position = player_position(invocation);
    if (!position) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    const std::string_view name = invocation.args.empty() ? std::string_view{} : invocation.args[0];
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = homes_->set_home(player, name, *position);
    if (status) {
        send(invocation, "home.set", {{"name", name.empty() ? std::string("home") : std::string(name)}});
        return true;
    }
    report(invocation, status, name, true);
    return true;
}

bool HomeModule::cmd_home(edi::CommandInvocation &invocation)
{
    if (!config_->homes.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() > 1) {
        return false;
    }
    const std::string_view name = invocation.args.empty() ? std::string_view{} : invocation.args[0];
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = homes_->teleport_home(player, name);
    report_teleport(invocation, status, name, true);
    return true;
}

bool HomeModule::cmd_delhome(edi::CommandInvocation &invocation)
{
    if (!config_->homes.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() > 1) {
        return false;
    }
    const std::string_view requested = invocation.args.empty() ? std::string_view{} : invocation.args[0];
    const edi::Uuid uuid = invocation.sender.uuid();
    edi::Outcome<edi::HomeRecord> home = homes_->get_home(uuid, requested);
    if (!home) {
        report(invocation, home.status, requested, true);
        return true;
    }
    const edi::Status status = homes_->delete_home(uuid, home.value.name);
    if (status) {
        send(invocation, "home.deleted", {{"name", home.value.name}});
    }
    else {
        report(invocation, status, home.value.name, true);
    }
    return true;
}

bool HomeModule::cmd_homes(edi::CommandInvocation &invocation)
{
    if (!config_->homes.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (!invocation.args.empty()) {
        return false;
    }
    edi::Outcome<std::vector<edi::HomeRecord>> homes = homes_->list_homes(invocation.sender.uuid());
    if (!homes) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (homes.value.empty()) {
        send(invocation, "home.none");
        return true;
    }
    const std::string locale = locale_of(invocation.sender);
    invocation.sender.send_message(messages_->translate(
        "home.list.header", {{"player", invocation.sender.name()}}, locale));
    for (const edi::HomeRecord &home : homes.value) {
        invocation.sender.send_message(home.name + "  " + edi::teleport::format_position(home.position));
    }
    return true;
}

// ---------------------------------------------------------------------------
// Warps
// ---------------------------------------------------------------------------

bool HomeModule::cmd_setwarp(edi::CommandInvocation &invocation)
{
    if (!config_->warps.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() != 1) {
        return false;
    }
    const std::optional<edi::Position> position = player_position(invocation);
    if (!position) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    const edi::Status status = warps_->set_warp(invocation.args[0], *position, invocation.sender.name());
    if (status) {
        send(invocation, "warp.set", {{"name", invocation.args[0]}});
        return true;
    }
    report(invocation, status, invocation.args[0], false);
    return true;
}

bool HomeModule::cmd_warp(edi::CommandInvocation &invocation)
{
    if (!config_->warps.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() > 1) {
        return false;
    }
    const std::string_view name = invocation.args.empty() ? std::string_view{} : invocation.args[0];
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = warps_->teleport_warp(player, name);
    report_teleport(invocation, status, name, false);
    return true;
}

bool HomeModule::cmd_delwarp(edi::CommandInvocation &invocation)
{
    if (!config_->warps.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() != 1) {
        return false;
    }
    const edi::Status status = warps_->delete_warp(invocation.args[0]);
    if (status) {
        send(invocation, "warp.deleted", {{"name", invocation.args[0]}});
    }
    else {
        report(invocation, status, invocation.args[0], false);
    }
    return true;
}

bool HomeModule::cmd_warps(edi::CommandInvocation &invocation)
{
    if (!config_->warps.enabled) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (!invocation.args.empty()) {
        return false;
    }
    edi::Outcome<std::vector<edi::WarpRecord>> warps = warps_->list_warps();
    if (!warps) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (warps.value.empty()) {
        send(invocation, "warp.none");
        return true;
    }
    const std::string locale = locale_of(invocation.sender);
    invocation.sender.send_message(messages_->translate("warp.list.header", {}, locale));
    for (const edi::WarpRecord &warp : warps.value) {
        invocation.sender.send_message(warp.name + "  " + edi::teleport::format_position(warp.position));
    }
    return true;
}

}  // namespace

EDI_REGISTER_MODULE(edi::ModuleId::home, HomeModule)
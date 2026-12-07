// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Teleport module: /tpa /tpahere /tpaccept /tpdeny /tphere /back /spawn.
//
// /tp is intentionally NOT provided by this plugin: no /tp handler is bound and
// the server keeps the built-in BDS /tp command. /tphere is the operator "bring
// a player" flow and is a separate command, not a /tp alias. (The frozen core
// command table still declares /tp; deleting that declaration is a core-scope
// change, outside the teleport module.)
//
// The module also registers the "teleport" menu entry: pending /tpa requests
// with accept/deny buttons, the online player list (click = send /tpa), and the
// /back and /spawn buttons. The list is rebuilt from the live request table, so
// expired requests disappear as soon as the page is refreshed; a timer refreshes
// the page when the earliest pending request expires.

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "teleport_common.h"
#include "teleport_service_impl.h"

#include "edi/core/internal/module_catalog.h"

namespace {

class TeleportModule final : public edi::IModule {
public:
    [[nodiscard]] edi::ModuleId id() const override { return edi::ModuleId::teleport; }
    [[nodiscard]] std::string_view name() const override { return "teleport"; }

    edi::Status initialize(edi::ModuleContext &context) override;
    void shutdown() override;

private:
    [[nodiscard]] bool active() const { return config_ != nullptr && config_->teleport.enabled; }

    bool cmd_tpa(edi::CommandInvocation &invocation);
    bool cmd_tpahere(edi::CommandInvocation &invocation);
    bool cmd_tpaccept(edi::CommandInvocation &invocation);
    bool cmd_tpdeny(edi::CommandInvocation &invocation);
    bool cmd_tphere(edi::CommandInvocation &invocation);
    bool cmd_back(edi::CommandInvocation &invocation);
    bool cmd_spawn(edi::CommandInvocation &invocation);

    void send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders = {},
              bool error = false);
    void send_local(edi::CommandInvocation &invocation, std::string_view en, std::string_view zh, bool error = false);
    void report(edi::CommandInvocation &invocation, const edi::Status &status, std::string_view name,
                bool request_scope = false);
    [[nodiscard]] std::string locale_of(const edi::ISender &sender) const;

    // --- teleport menu page ------------------------------------------------
    void open_teleport_menu(const edi::PlayerRef &player, int page, edi::IFormService &forms,
                            edi::IPermissionService &permissions);
    void report_menu(const edi::PlayerRef &player, const edi::Status &status, std::string_view name,
                     bool request_scope);
    void cancel_refresh(const edi::Uuid &player_uuid);
    void schedule_refresh(const edi::PlayerRef &player, int page, std::int64_t delay_ms);

    edi::Config *config_{nullptr};
    edi::ILogger *log_{nullptr};
    edi::IMessageService *messages_{nullptr};
    edi::IFormService *forms_{nullptr};
    edi::IPermissionService *permissions_{nullptr};
    edi::IWorldAccess *world_{nullptr};
    edi::IMenuEntryRegistry *menu_entries_{nullptr};
    edi::IEventRegistrar *events_{nullptr};
    edi::ITaskScheduler *tasks_{nullptr};
    std::unique_ptr<edi::teleport::TeleportService> service_;
    edi::EventToken quit_token_{0};
    std::unordered_map<edi::Uuid, edi::TaskToken> refresh_timers_{};
};

std::string TeleportModule::locale_of(const edi::ISender &sender) const
{
    if (sender.is_player()) {
        return messages_->locale_of(sender.uuid());
    }
    return config_->messages.default_locale;
}

void TeleportModule::send(edi::CommandInvocation &invocation, std::string_view key,
                          edi::Placeholders placeholders, bool error)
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

void TeleportModule::send_local(edi::CommandInvocation &invocation, std::string_view en, std::string_view zh,
                                bool error)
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

void TeleportModule::report(edi::CommandInvocation &invocation, const edi::Status &status, std::string_view name,
                            bool request_scope)
{
    switch (status.code) {
        case edi::StatusCode::ok:
            return;
        case edi::StatusCode::cooldown:
            send(invocation, "common.error.cooldown", {{"seconds", status.message.empty() ? "?" : status.message}},
                 true);
            return;
        case edi::StatusCode::not_found:
            if (request_scope) {
                if (status.message == "expired") {
                    send(invocation, "teleport.tpa.expired", {}, true);
                }
                else if (status.message == "requester offline") {
                    send_local(invocation, "The requesting player is no longer online.",
                               "请求传送的玩家已经离线。", true);
                }
                else {
                    send(invocation, "teleport.tpa.none", {}, true);
                }
            }
            else if (!name.empty()) {
                send(invocation, "common.error.unknown_player", {{"name", std::string(name)}}, true);
            }
            else {
                send(invocation, "common.error.not_available", {}, true);
            }
            return;
        case edi::StatusCode::not_available:
            if (status.message.find("cross-dimension") != std::string::npos) {
                send_local(invocation, "Cross-dimension teleport is disabled on this server.",
                           "本服务器已禁用跨维度传送。", true);
            }
            else if (status.message.find("safe landing") != std::string::npos) {
                send_local(invocation, "There is no safe landing position at the destination.",
                           "目的地没有安全的落脚点。", true);
            }
            else if (status.message.find("dimension") != std::string::npos) {
                send_local(invocation, "The destination dimension is not available.", "目标维度当前不可用。", true);
            }
            else {
                send(invocation, "common.error.not_available", {}, true);
            }
            return;
        case edi::StatusCode::permission_denied:
            send(invocation, "common.error.no_permission", {}, true);
            return;
        case edi::StatusCode::invalid_argument:
            send(invocation, "common.error.invalid_name", {{"name", std::string(name)}}, true);
            return;
        case edi::StatusCode::limit_reached:
            send(invocation, "teleport.tpa.limit", {}, true);
            return;
        default:
            invocation.sender.send_error(
                edi::teleport::local_text(locale_of(invocation.sender), "Teleport failed: ", "传送失败：") +
                status.message);
            return;
    }
}

void TeleportModule::report_menu(const edi::PlayerRef &player, const edi::Status &status, std::string_view name,
                                 bool request_scope)
{
    if (status) {
        return;
    }
    const std::string locale = messages_->locale_of(player.uuid);
    switch (status.code) {
        case edi::StatusCode::cooldown:
            messages_->send_error(player.uuid, "common.error.cooldown",
                                  {{"seconds", status.message.empty() ? "?" : status.message}});
            return;
        case edi::StatusCode::not_found:
            if (request_scope) {
                if (status.message == "expired") {
                    messages_->send_error(player.uuid, "teleport.tpa.expired");
                }
                else if (status.message == "requester offline") {
                    messages_->send_raw(
                        player.uuid, edi::teleport::prefix_text(*config_,
                                                                edi::teleport::local_text(
                                                                    locale, "The requesting player is no longer online.",
                                                                    "请求传送的玩家已经离线。")));
                }
                else {
                    messages_->send_error(player.uuid, "teleport.tpa.none");
                }
            }
            else if (!name.empty()) {
                messages_->send_error(player.uuid, "common.error.unknown_player", {{"name", std::string(name)}});
            }
            else {
                messages_->send_error(player.uuid, "common.error.not_available");
            }
            return;
        case edi::StatusCode::not_available:
            if (status.message.find("cross-dimension") != std::string::npos) {
                messages_->send_raw(player.uuid,
                                    edi::teleport::prefix_text(*config_,
                                                               edi::teleport::local_text(
                                                                   locale,
                                                                   "Cross-dimension teleport is disabled on this server.",
                                                                   "本服务器已禁用跨维度传送。")));
            }
            else if (status.message.find("safe landing") != std::string::npos) {
                messages_->send_raw(player.uuid,
                                    edi::teleport::prefix_text(*config_,
                                                               edi::teleport::local_text(
                                                                   locale,
                                                                   "There is no safe landing position at the destination.",
                                                                   "目的地没有安全的落脚点。")));
            }
            else {
                messages_->send_error(player.uuid, "common.error.not_available");
            }
            return;
        case edi::StatusCode::permission_denied:
            messages_->send_error(player.uuid, "common.error.no_permission");
            return;
        case edi::StatusCode::invalid_argument:
            messages_->send_raw(player.uuid,
                                edi::teleport::prefix_text(*config_,
                                                           edi::teleport::local_text(
                                                               locale, "That teleport request is not valid.",
                                                               "该传送请求无效。")));
            return;
        case edi::StatusCode::limit_reached:
            messages_->send_error(player.uuid, "teleport.tpa.limit");
            return;
        default:
            messages_->send_raw(player.uuid,
                                edi::teleport::prefix_text(*config_,
                                                           edi::teleport::local_text(locale, "Teleport failed: ",
                                                                                     "传送失败：") + status.message));
            return;
    }
}

void TeleportModule::cancel_refresh(const edi::Uuid &player_uuid)
{
    const auto it = refresh_timers_.find(player_uuid);
    if (it == refresh_timers_.end()) {
        return;
    }
    if (tasks_ != nullptr && it->second != 0) {
        tasks_->cancel(it->second);
    }
    refresh_timers_.erase(it);
}

void TeleportModule::schedule_refresh(const edi::PlayerRef &player, int page, std::int64_t delay_ms)
{
    if (tasks_ == nullptr || player.uuid.empty()) {
        return;
    }
    cancel_refresh(player.uuid);
    const edi::Uuid uuid = player.uuid;
    refresh_timers_[uuid] = tasks_->run_later(
        static_cast<std::uint32_t>(std::max<std::int64_t>(1, delay_ms)), [this, uuid, page]() {
            refresh_timers_.erase(uuid);
            if (!active() || world_ == nullptr || !world_->is_online(uuid)) {
                return;
            }
            const std::optional<edi::PlayerRef> player_online = world_->find_online(uuid);
            if (!player_online) {
                return;
            }
            open_teleport_menu(*player_online, page, *forms_, *permissions_);
        });
}

edi::Status TeleportModule::initialize(edi::ModuleContext &context)
{
    config_ = &context.config;
    log_ = &context.log;
    messages_ = &context.messages;
    forms_ = &context.forms;
    permissions_ = &context.permissions;
    world_ = &context.world;
    menu_entries_ = &context.menu_entries;
    events_ = &context.events;
    tasks_ = &context.tasks;

    edi::teleport::TeleportDeps deps{context.config,   context.log,        context.clock,
                                     context.messages, context.cooldowns,  context.world,
                                     context.permissions, context.player_state};
    service_ = std::make_unique<edi::teleport::TeleportService>(deps);

    context.commands.bind("tpa", [this](edi::CommandInvocation &inv) { return cmd_tpa(inv); });
    context.commands.bind("tpahere", [this](edi::CommandInvocation &inv) { return cmd_tpahere(inv); });
    context.commands.bind("tpaccept", [this](edi::CommandInvocation &inv) { return cmd_tpaccept(inv); });
    context.commands.bind("tpdeny", [this](edi::CommandInvocation &inv) { return cmd_tpdeny(inv); });
    context.commands.bind("tphere", [this](edi::CommandInvocation &inv) { return cmd_tphere(inv); });
    context.commands.bind("back", [this](edi::CommandInvocation &inv) { return cmd_back(inv); });
    context.commands.bind("spawn", [this](edi::CommandInvocation &inv) { return cmd_spawn(inv); });

    quit_token_ = context.events.subscribe_quit([this](const edi::QuitEvent &event) {
        if (service_) {
            service_->forget(event.player.uuid);
        }
        cancel_refresh(event.player.uuid);
    });

    edi::MenuEntry entry;
    entry.id = std::string("teleport");
    entry.label = edi::teleport::local_text(config_->messages.default_locale, "Teleport", "传送");
    entry.order = 10;
    entry.permission = std::string("xxhh_edi.command.tpa");
    entry.visible = [this](const edi::MenuContext &) { return active(); };
    entry.open = [this](const edi::MenuContext &menu) {
        open_teleport_menu(menu.player, 1, menu.forms, menu.permissions);
    };
    context.menu_entries.add(std::move(entry));

    log_->info("teleport module initialized (pending requests are kept in memory only)");
    return edi::Status::success();
}

void TeleportModule::shutdown()
{
    if (events_ != nullptr && quit_token_ != 0) {
        events_->unsubscribe(quit_token_);
    }
    quit_token_ = 0;
    for (const auto &entry : refresh_timers_) {
        if (tasks_ != nullptr && entry.second != 0) {
            tasks_->cancel(entry.second);
        }
    }
    refresh_timers_.clear();
    if (service_) {
        service_->clear();
    }
    service_.reset();
    if (menu_entries_ != nullptr) {
        menu_entries_->remove("teleport");
    }
    config_ = nullptr;
    log_ = nullptr;
    messages_ = nullptr;
    forms_ = nullptr;
    permissions_ = nullptr;
    world_ = nullptr;
    menu_entries_ = nullptr;
    events_ = nullptr;
    tasks_ = nullptr;
}

// ---------------------------------------------------------------------------
// /tpa, /tpahere, /tpaccept, /tpdeny
// ---------------------------------------------------------------------------

bool TeleportModule::cmd_tpa(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() != 1) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    if (edi::teleport::iequals(invocation.args[0], player.name)) {
        send_local(invocation, "You cannot send a teleport request to yourself.", "你不能向自己发送传送请求。",
                   true);
        return true;
    }
    const edi::Status status = service_->request(player, invocation.args[0], false);
    report(invocation, status, invocation.args[0], false);
    return true;
}

bool TeleportModule::cmd_tpahere(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() != 1) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    if (edi::teleport::iequals(invocation.args[0], player.name)) {
        send_local(invocation, "You cannot ask yourself to teleport to you.", "你不能请求自己传送到你身边。",
                   true);
        return true;
    }
    const edi::Status status = service_->request(player, invocation.args[0], true);
    report(invocation, status, invocation.args[0], false);
    return true;
}

bool TeleportModule::cmd_tpaccept(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() > 1) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const std::string_view requester = invocation.args.empty() ? std::string_view{} : invocation.args[0];
    const edi::Status status = service_->accept(player, requester);
    report(invocation, status, requester, true);
    return true;
}

bool TeleportModule::cmd_tpdeny(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() > 1) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const std::string_view requester = invocation.args.empty() ? std::string_view{} : invocation.args[0];
    const edi::Status status = service_->deny(player, requester);
    report(invocation, status, requester, true);
    return true;
}

// ---------------------------------------------------------------------------
// /tphere
// ---------------------------------------------------------------------------

bool TeleportModule::cmd_tphere(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() != 1) {
        return false;
    }
    const edi::PlayerRef actor{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = service_->teleport_here(actor, invocation.args[0]);
    report(invocation, status, invocation.args[0], false);
    return true;
}

// ---------------------------------------------------------------------------
// /back, /spawn
// ---------------------------------------------------------------------------

bool TeleportModule::cmd_back(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (!invocation.args.empty()) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = service_->go_back(player);
    if (!status && status.code == edi::StatusCode::not_found) {
        send(invocation, "teleport.back.none", {}, true);
        return true;
    }
    report(invocation, status, "", false);
    return true;
}

bool TeleportModule::cmd_spawn(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (!invocation.args.empty()) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = service_->go_spawn(player);
    if (!status && status.code == edi::StatusCode::internal_error) {
        send(invocation, "teleport.failed", {{"reason", status.message}}, true);
        return true;
    }
    report(invocation, status, "", false);
    return true;
}

// ---------------------------------------------------------------------------
// Teleport menu page
// ---------------------------------------------------------------------------

void TeleportModule::open_teleport_menu(const edi::PlayerRef &player, int page, edi::IFormService &forms,
                                        edi::IPermissionService &permissions)
{
    if (!active()) {
        messages_->send_error(player.uuid, "common.error.not_available");
        return;
    }
    if (world_ == nullptr || !world_->is_online(player.uuid) || world_->is_dead(player.uuid)) {
        return;
    }
    const std::string locale = messages_->locale_of(player.uuid);
    const int page_size = std::min(std::max(static_cast<int>(config_->menu.page_size), 1), 12);

    const std::vector<edi::teleport::PendingView> pending = service_->pending_for(player.uuid);
    std::vector<edi::PlayerRef> players;
    if (permissions.has(player.uuid, "xxhh_edi.command.tpa")) {
        for (const edi::PlayerRef &candidate : world_->online_players()) {
            if (candidate.uuid != player.uuid) {
                players.push_back(candidate);
            }
        }
    }
    const int pages = players.empty() ? 1 : (static_cast<int>(players.size()) + page_size - 1) / page_size;
    const int clamped = std::min(std::max(page, 1), pages);
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * page_size);
    const std::size_t last = std::min(players.size(), first + static_cast<std::size_t>(page_size));

    edi::FormModel form;
    form.kind = edi::FormKind::action;
    form.title = edi::teleport::key_or(*messages_, "menu.title", locale, "xxhh menu", "xxhh 菜单");
    if (pages > 1) {
        form.content = edi::teleport::local_text(
            locale, "Page " + std::to_string(clamped) + "/" + std::to_string(pages),
            "第 " + std::to_string(clamped) + "/" + std::to_string(pages) + " 页");
    }

    const bool can_accept = permissions.has(player.uuid, "xxhh_edi.command.tpaccept");
    const bool can_deny = permissions.has(player.uuid, "xxhh_edi.command.tpdeny");
    if (pending.empty()) {
        form.controls.emplace_back(edi::FormLabel{edi::teleport::local_text(
            locale, "There is no pending teleport request.", "当前没有待处理的传送请求。")});
    }
    else {
        form.controls.emplace_back(edi::FormHeader{edi::teleport::local_text(
            locale, "Pending teleport requests", "待处理的传送请求")});
        int shown = 0;
        for (const edi::teleport::PendingView &request : pending) {
            if (shown++ >= page_size) {
                break;
            }
            form.controls.emplace_back(edi::FormLabel{
                request.requester_name +
                (request.target_comes_to_requester ? "  (tpahere)" : "  (tpa)")});
            if (can_accept) {
                form.controls.emplace_back(edi::FormButton{
                    edi::teleport::local_text(locale, "Accept", "接受"), "",
                    "tpaccept:" + request.requester_name, true});
            }
            if (can_deny) {
                form.controls.emplace_back(edi::FormButton{
                    edi::teleport::local_text(locale, "Deny", "拒绝"), "",
                    "tpdeny:" + request.requester_name, true});
            }
        }
    }
    form.controls.emplace_back(edi::FormDivider{});

    form.controls.emplace_back(edi::FormHeader{
        edi::teleport::local_text(locale, "Online players", "在线玩家")});
    if (players.empty()) {
        form.controls.emplace_back(edi::FormLabel{edi::teleport::local_text(
            locale, "No other players are online right now.", "当前没有其他在线玩家。")});
    }
    else {
        for (std::size_t i = first; i < last; ++i) {
            form.controls.emplace_back(edi::FormButton{
                players[i].name, "", "tpa:" + players[i].name, true});
        }
    }
    if (clamped > 1) {
        form.controls.emplace_back(edi::FormButton{
            edi::teleport::key_or(*messages_, "menu.button.prev", locale, "Previous", "上一页"), "",
            std::string(edi::kActionPrev), true});
    }
    if (clamped < pages) {
        form.controls.emplace_back(edi::FormButton{
            edi::teleport::key_or(*messages_, "menu.button.next", locale, "Next", "下一页"), "",
            std::string(edi::kActionNext), true});
    }
    const bool can_back = permissions.has(player.uuid, "xxhh_edi.command.back");
    const bool can_spawn = permissions.has(player.uuid, "xxhh_edi.command.spawn");
    if (can_back) {
        form.controls.emplace_back(edi::FormButton{
            edi::teleport::local_text(locale, "Return to last location", "返回上一次位置"), "", "tpback", true});
    }
    if (can_spawn) {
        form.controls.emplace_back(edi::FormButton{
            edi::teleport::local_text(locale, "Spawn", "出生点"), "", "tpspawn", true});
    }
    form.controls.emplace_back(edi::FormButton{
        edi::teleport::key_or(*messages_, "menu.button.close", locale, "Close", "关闭"), "",
        std::string(edi::kActionClose), true});

    const edi::Status opened = forms.open(
        player.uuid, form, [this, player, clamped](const edi::FormResponse &response) {
            if (response.closed || !response.values_valid) {
                return;
            }
            if (response.action == edi::kActionClose) {
                return;
            }
            if (response.action == edi::kActionPrev) {
                open_teleport_menu(player, clamped - 1, *forms_, *permissions_);
                return;
            }
            if (response.action == edi::kActionNext) {
                open_teleport_menu(player, clamped + 1, *forms_, *permissions_);
                return;
            }
            if (world_ == nullptr || !world_->is_online(player.uuid) || world_->is_dead(player.uuid)) {
                return;
            }
            if (response.action == "tpback") {
                if (!permissions_->has(player.uuid, "xxhh_edi.command.back")) {
                    messages_->send_error(player.uuid, "common.error.no_permission");
                    return;
                }
                report_menu(player, service_->go_back(player), "", false);
                open_teleport_menu(player, clamped, *forms_, *permissions_);
                return;
            }
            if (response.action == "tpspawn") {
                if (!permissions_->has(player.uuid, "xxhh_edi.command.spawn")) {
                    messages_->send_error(player.uuid, "common.error.no_permission");
                    return;
                }
                report_menu(player, service_->go_spawn(player), "", false);
                open_teleport_menu(player, clamped, *forms_, *permissions_);
                return;
            }
            constexpr std::string_view accept_prefix = "tpaccept:";
            constexpr std::string_view deny_prefix = "tpdeny:";
            constexpr std::string_view request_prefix = "tpa:";
            if (edi::teleport::starts_with(response.action, accept_prefix)) {
                if (!permissions_->has(player.uuid, "xxhh_edi.command.tpaccept")) {
                    messages_->send_error(player.uuid, "common.error.no_permission");
                    return;
                }
                const std::string requester = response.action.substr(accept_prefix.size());
                report_menu(player, service_->accept(player, requester), requester, true);
                open_teleport_menu(player, clamped, *forms_, *permissions_);
                return;
            }
            if (edi::teleport::starts_with(response.action, deny_prefix)) {
                if (!permissions_->has(player.uuid, "xxhh_edi.command.tpdeny")) {
                    messages_->send_error(player.uuid, "common.error.no_permission");
                    return;
                }
                const std::string requester = response.action.substr(deny_prefix.size());
                report_menu(player, service_->deny(player, requester), requester, true);
                open_teleport_menu(player, clamped, *forms_, *permissions_);
                return;
            }
            if (edi::teleport::starts_with(response.action, request_prefix)) {
                if (!permissions_->has(player.uuid, "xxhh_edi.command.tpa")) {
                    messages_->send_error(player.uuid, "common.error.no_permission");
                    return;
                }
                const std::string target = response.action.substr(request_prefix.size());
                report_menu(player, service_->request(player, target, false), target, false);
                open_teleport_menu(player, clamped, *forms_, *permissions_);
                return;
            }
        });
    if (!opened) {
        log_->warning("teleport: cannot open the teleport menu: " + opened.message);
        return;
    }
    const std::int64_t expiry = service_->next_expiry_ms(player.uuid);
    if (expiry >= 0) {
        schedule_refresh(player, clamped, expiry + 50);
    }
    else {
        cancel_refresh(player.uuid);
    }
}

}  // namespace

EDI_REGISTER_MODULE(edi::ModuleId::teleport, TeleportModule)
// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "home_service_impl.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <string>
#include <utility>

#include "modules/teleport/teleport_common.h"

namespace edi::home {
namespace {

constexpr std::string_view kHomeActionPrefix = "home:";
constexpr std::string_view kWarpActionPrefix = "warp:";

[[nodiscard]] std::string truncate_text(std::string text, std::size_t max_length = kMaxFormTextLength)
{
    if (text.size() > max_length) {
        text.resize(max_length);
    }
    return text;
}

[[nodiscard]] bool all_ascii_digits(std::string_view text)
{
    if (text.empty()) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

[[nodiscard]] std::string default_locale(const HomeDeps &deps)
{
    return deps.config.messages.default_locale;
}

[[nodiscard]] std::string locale_of(const HomeDeps &deps, const Uuid &player_uuid)
{
    if (player_uuid.empty()) {
        return default_locale(deps);
    }
    return deps.messages.locale_of(player_uuid);
}

[[nodiscard]] std::string local_of(const HomeDeps &deps, const Uuid &uuid, std::string_view en, std::string_view zh)
{
    return teleport::local_text(locale_of(deps, uuid), en, zh);
}

void send(const HomeDeps &deps, const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {})
{
    if (player_uuid.empty()) {
        deps.messages.send_console(deps.messages.translate(key, placeholders, default_locale(deps)));
        return;
    }
    deps.messages.send(player_uuid, key, placeholders);
}

void send_error(const HomeDeps &deps, const Uuid &player_uuid, std::string_view key,
                const Placeholders &placeholders = {})
{
    if (player_uuid.empty()) {
        deps.messages.send_console_error(deps.messages.translate(key, placeholders, default_locale(deps)));
        return;
    }
    deps.messages.send_error(player_uuid, key, placeholders);
}

/// Translate a repository/teleport Status into the player-facing message.
void report_teleport_error(const HomeDeps &deps, const Uuid &uuid, const Status &status, bool home_scope,
                           std::string_view name)
{
    switch (status.code) {
        case StatusCode::ok:
            return;
        case StatusCode::cooldown:
            send_error(deps, uuid, "common.error.cooldown",
                       {{"seconds", status.message.empty() ? "?" : status.message}});
            return;
        case StatusCode::not_found:
            if (home_scope) {
                send_error(deps, uuid, "home.not_found", {{"name", std::string(name)}});
            }
            else {
                send_error(deps, uuid, "warp.not_found", {{"name", std::string(name)}});
            }
            return;
        case StatusCode::invalid_argument:
            deps.messages.send_raw(
                uuid, teleport::prefix_text(deps.config,
                                            local_of(deps, uuid, "Please specify a name: there is more than one entry.",
                                                     "请指定名称：当前有多个可选项。")));
            return;
        case StatusCode::not_available:
            send_error(deps, uuid, "common.error.not_available");
            return;
        case StatusCode::permission_denied:
            send_error(deps, uuid, "common.error.no_permission");
            return;
        default:
            deps.messages.send_raw(
                uuid, teleport::prefix_text(deps.config,
                                            local_of(deps, uuid, "Teleport failed: ", "传送失败：") + status.message));
            return;
    }
}

[[nodiscard]] int page_count(int item_count, int page_size)
{
    if (page_size <= 0 || item_count <= 0) {
        return 1;
    }
    return (item_count + page_size - 1) / page_size;
}

[[nodiscard]] int clamp_page(int value, int pages)
{
    return std::min(std::max(value, 1), std::max(pages, 1));
}

[[nodiscard]] FormButton make_button(std::string text, std::string action)
{
    return FormButton{truncate_text(std::move(text)), "", std::move(action), true};
}

[[nodiscard]] std::string page_label(const HomeDeps &deps, const Uuid &uuid, int page, int pages)
{
    if (pages <= 1) {
        return {};
    }
    return local_of(deps, uuid, "Page " + std::to_string(page) + "/" + std::to_string(pages),
                    "第 " + std::to_string(page) + "/" + std::to_string(pages) + " 页");
}

}  // namespace

// ---------------------------------------------------------------------------
// Warmup tracking + shared teleport path
// ---------------------------------------------------------------------------

void WarmupRegistry::track(const Uuid &player_uuid)
{
    if (std::find(players_.begin(), players_.end(), player_uuid) == players_.end()) {
        players_.push_back(player_uuid);
    }
}

void WarmupRegistry::untrack(const Uuid &player_uuid)
{
    players_.erase(std::remove(players_.begin(), players_.end(), player_uuid), players_.end());
}

void WarmupRegistry::cancel_all(ICooldownService &cooldowns, std::string_view reason)
{
    for (const Uuid &uuid : players_) {
        cooldowns.cancel_warmup(uuid, reason);
    }
    players_.clear();
}

Status begin_teleport(const HomeDeps &deps, WarmupRegistry &warmups, const PlayerRef &player,
                      const Position &destination, TeleportCause cause, std::string_view cooldown_key,
                      std::uint32_t cooldown_seconds, std::uint32_t warmup_seconds,
                      std::function<void()> on_arrived)
{
    if (!deps.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "teleporting is disabled");
    }
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    if (!deps.world.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    if (deps.world.is_dead(player.uuid)) {
        return Status::failure(StatusCode::not_available, "the player is dead");
    }
    const std::optional<Position> current = deps.world.player_position(player.uuid);
    if (!current) {
        return Status::failure(StatusCode::not_available, "the player position is unavailable");
    }

    Position target = destination;
    target.dimension = normalize_dimension(target.dimension);
    if (!deps.config.teleport.allow_cross_dimension &&
        target.dimension != normalize_dimension(current->dimension)) {
        return Status::failure(StatusCode::not_available, "cross-dimension teleporting is disabled");
    }

    Outcome<Position> safe = deps.world.resolve_safe(target);
    if (!safe) {
        return Status::failure(StatusCode::not_available, "there is no safe landing position at the destination");
    }
    Position landing = safe.value;
    landing.dimension = normalize_dimension(landing.dimension);
    landing.rot = target.rot;

    const bool bypass_cooldown = deps.permissions.has(player.uuid, teleport::kPermissionBypassCooldown);
    if (!bypass_cooldown && cooldown_seconds > 0) {
        const std::int64_t remaining = deps.cooldowns.remaining_ms(player.uuid, cooldown_key);
        if (remaining > 0) {
            return Status::failure(StatusCode::cooldown, std::to_string((remaining + 999) / 1000));
        }
    }
    const bool bypass_warmup = deps.permissions.has(player.uuid, teleport::kPermissionBypassWarmup);
    const std::uint32_t effective_warmup = bypass_warmup ? 0U : warmup_seconds;
    const std::string key(cooldown_key);

    if (effective_warmup > 0) {
        const Status started = deps.cooldowns.begin_warmup(
            player, *current, effective_warmup,
            [&deps, &warmups, player, landing, cause, key, cooldown_seconds, bypass_cooldown,
             on_arrived = std::move(on_arrived)]() {
                warmups.untrack(player.uuid);
                const Status teleported = deps.world.teleport(player.uuid, landing, cause);
                if (!teleported) {
                    send_error(deps, player.uuid, "teleport.failed", {{"reason", teleported.message}});
                    return;
                }
                if (!bypass_cooldown && cooldown_seconds > 0) {
                    deps.cooldowns.set(player.uuid, key, cooldown_seconds);
                }
                if (on_arrived) {
                    on_arrived();
                }
            });
        if (!started) {
            return started;
        }
        warmups.track(player.uuid);
        if (!bypass_cooldown && cooldown_seconds > 0) {
            deps.cooldowns.set(player.uuid, key, cooldown_seconds);
        }
        send(deps, player.uuid, "teleport.warmup", {{"seconds", std::to_string(effective_warmup)}});
        return Status::success();
    }

    const Status teleported = deps.world.teleport(player.uuid, landing, cause);
    if (!teleported) {
        return Status::failure(teleported.code == StatusCode::ok ? StatusCode::internal_error : teleported.code,
                               teleported.message.empty() ? "the server rejected the teleport" : teleported.message);
    }
    if (!bypass_cooldown && cooldown_seconds > 0) {
        deps.cooldowns.set(player.uuid, key, cooldown_seconds);
    }
    if (on_arrived) {
        on_arrived();
    }
    return Status::success();
}

// ---------------------------------------------------------------------------
// HomeService
// ---------------------------------------------------------------------------

HomeService::HomeService(HomeDeps deps, WarmupRegistry &warmups) : deps_(deps), warmups_(warmups) {}

std::string HomeService::locale_of(const Uuid &player_uuid) const
{
    return home::locale_of(deps_, player_uuid);
}

void HomeService::send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    home::send(deps_, player_uuid, key, placeholders);
}

void HomeService::send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    home::send_error(deps_, player_uuid, key, placeholders);
}

Outcome<HomeRecord> HomeService::resolve_home(const Uuid &uuid, std::string_view name)
{
    Outcome<HomeRecord> out;
    if (!name.empty()) {
        return deps_.homes.get(uuid, name);
    }
    Outcome<std::vector<HomeRecord>> homes = deps_.homes.list(uuid);
    if (!homes) {
        out.status = homes.status;
        return out;
    }
    if (homes.value.empty()) {
        out.status = Status::failure(StatusCode::not_found, "no homes");
        return out;
    }
    if (homes.value.size() > 1) {
        out.status = Status::failure(StatusCode::invalid_argument, "ambiguous");
        return out;
    }
    out.value = homes.value.front();
    out.status = Status::success();
    return out;
}

Status HomeService::set_home(const PlayerRef &player, std::string_view name, const Position &position)
{
    if (!deps_.config.homes.enabled) {
        return Status::failure(StatusCode::not_available, "homes are disabled");
    }
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    const std::string chosen = name.empty() ? std::string("home") : std::string(name);
    if (!is_valid_key_name(chosen) || chosen.size() > kMaxKeyNameLength) {
        return Status::failure(StatusCode::invalid_argument, "invalid home name");
    }
    if (!deps_.config.homes.allow_numeric_names && all_ascii_digits(chosen)) {
        return Status::failure(StatusCode::invalid_argument, "numeric home names are disabled");
    }

    Outcome<HomeRecord> existing = deps_.homes.get(player.uuid, chosen);
    const bool has_existing = existing.ok();
    if (!has_existing && existing.status.code != StatusCode::not_found) {
        return existing.status;
    }
    if (has_existing && !deps_.config.homes.overwrite_existing) {
        return Status::failure(StatusCode::already_exists, "a home with that name already exists");
    }
    if (!has_existing) {
        Outcome<int> count = deps_.homes.count(player.uuid);
        if (!count) {
            return count.status;
        }
        if (count.value >= max_homes(player.uuid)) {
            return Status::failure(StatusCode::limit_reached, "the home limit has been reached");
        }
    }

    const Timestamp now = deps_.clock.now_ms();
    HomeRecord record;
    record.owner_uuid = player.uuid;
    record.name = chosen;
    record.position = position;
    record.position.dimension = normalize_dimension(record.position.dimension);
    record.created_at = has_existing ? existing.value.created_at : now;
    record.updated_at = now;
    return deps_.homes.upsert(record);
}

Status HomeService::delete_home(const Uuid &uuid, std::string_view name)
{
    if (!deps_.config.homes.enabled) {
        return Status::failure(StatusCode::not_available, "homes are disabled");
    }
    if (uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    Outcome<HomeRecord> home = resolve_home(uuid, name);
    if (!home) {
        return home.status;
    }
    return deps_.homes.erase(uuid, home.value.name);
}

Outcome<HomeRecord> HomeService::get_home(const Uuid &uuid, std::string_view name)
{
    return resolve_home(uuid, name);
}

Outcome<std::vector<HomeRecord>> HomeService::list_homes(const Uuid &uuid)
{
    return deps_.homes.list(uuid);
}

int HomeService::max_homes(const Uuid &uuid)
{
    if (deps_.permissions.has(uuid, kPermissionHomeUnlimited)) {
        return std::numeric_limits<int>::max();
    }
    return std::max(0, deps_.config.homes.max_homes);
}

Status HomeService::teleport_home(const PlayerRef &player, std::string_view name)
{
    if (!deps_.config.homes.enabled) {
        return Status::failure(StatusCode::not_available, "homes are disabled");
    }
    Outcome<HomeRecord> home = resolve_home(player.uuid, name);
    if (!home) {
        return home.status;
    }
    if (!deps_.world.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    const std::string home_name = home.value.name;
    return begin_teleport(deps_, warmups_, player, home.value.position, TeleportCause::home, "home",
                          deps_.config.homes.cooldown_seconds, deps_.config.homes.warmup_seconds,
                          [this, player, home_name]() {
                              deps_.messages.send_raw(
                                  player.uuid,
                                  teleport::prefix_text(
                                      deps_.config,
                                      local_of(deps_, player.uuid, "Teleported to home \"" + home_name + "\".",
                                               "已传送到家 \"" + home_name + "\"。")));
                          });
}

void HomeService::open_home_menu(const PlayerRef &player, int page)
{
    open_home_menu(player, page, deps_.forms, deps_.permissions);
}

void HomeService::open_home_menu(const PlayerRef &player, int page, IFormService &forms,
                                 IPermissionService &permissions)
{
    if (!deps_.config.homes.enabled) {
        send_error(player.uuid, "common.error.not_available");
        return;
    }
    if (!deps_.world.is_online(player.uuid) || deps_.world.is_dead(player.uuid)) {
        return;
    }
    Outcome<std::vector<HomeRecord>> homes = deps_.homes.list(player.uuid);
    if (!homes) {
        deps_.log.warning("home: cannot list homes: " + homes.status.message);
        send_error(player.uuid, "common.error.not_available");
        return;
    }
    if (homes.value.empty()) {
        send(player.uuid, "home.none");
        return;
    }

    const std::string locale = locale_of(player.uuid);
    const int page_size = std::min(std::max(static_cast<int>(deps_.config.menu.page_size), 1), 12);
    const int pages = page_count(static_cast<int>(homes.value.size()), page_size);
    const int clamped = clamp_page(page, pages);
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * page_size);
    const std::size_t last = std::min(homes.value.size(), first + static_cast<std::size_t>(page_size));

    FormModel form;
    form.kind = FormKind::action;
    form.title = local_of(deps_, player.uuid, "Your homes", "你的家");
    form.content = page_label(deps_, player.uuid, clamped, pages);
    for (std::size_t i = first; i < last; ++i) {
        const HomeRecord &home = homes.value[i];
        form.controls.emplace_back(FormLabel{home.name + "  " + teleport::format_position(home.position)});
        form.controls.emplace_back(make_button(local_of(deps_, player.uuid, "Teleport", "传送"),
                                               std::string(kHomeActionPrefix) + home.name));
        form.controls.emplace_back(make_button(local_of(deps_, player.uuid, "Delete", "删除"),
                                               "delete:" + home.name));
    }
    form.controls.emplace_back(make_button(local_of(deps_, player.uuid, "Set home", "设家"), "sethome"));
    if (clamped > 1) {
        form.controls.emplace_back(
            make_button(teleport::key_or(deps_.messages, "menu.button.prev", locale, "Previous", "上一页"),
                        std::string(kActionPrev)));
    }
    if (clamped < pages) {
        form.controls.emplace_back(
            make_button(teleport::key_or(deps_.messages, "menu.button.next", locale, "Next", "下一页"),
                        std::string(kActionNext)));
    }
    form.controls.emplace_back(
        make_button(teleport::key_or(deps_.messages, "menu.button.close", locale, "Close", "关闭"),
                    std::string(kActionClose)));

    (void)permissions;  // menu clicks re-check deps_.permissions (the same core service)
    const Uuid uuid = player.uuid;
    const Status opened = forms.open(uuid, form, [this, player, clamped](const FormResponse &response) {
        if (response.closed || !response.values_valid) {
            return;
        }
        if (response.action == kActionClose) {
            return;
        }
        if (response.action == kActionPrev) {
            open_home_menu(player, clamped - 1);
            return;
        }
        if (response.action == kActionNext) {
            open_home_menu(player, clamped + 1);
            return;
        }
        if (!deps_.world.is_online(player.uuid) || deps_.world.is_dead(player.uuid)) {
            return;
        }
        if (response.action == "sethome") {
            FormModel modal;
            modal.kind = FormKind::modal;
            modal.title = local_of(deps_, player.uuid, "Set a home", "设置家");
            modal.content = local_of(deps_, player.uuid, "Enter the name of the new home.",
                                     "请输入新家的名称。");
            modal.controls.emplace_back(FormInput{
                local_of(deps_, player.uuid, "Home name", "家名称"), "home", std::nullopt});
            modal.submit_text = local_of(deps_, player.uuid, "Set home", "设家");
            const PlayerRef player_copy = player;
            const Status modal_opened = deps_.forms.open(
                player.uuid, modal, [this, player_copy](const FormResponse &modal_response) {
                    if (modal_response.closed || !modal_response.values_valid) {
                        return;
                    }
                    const std::string name =
                        modal_response.values.empty() ? std::string() : modal_response.values.front();
                    const std::optional<Position> position = deps_.world.player_position(player_copy.uuid);
                    if (!position) {
                        send_error(player_copy.uuid, "common.error.not_available");
                        return;
                    }
                    const Status status = set_home(player_copy, name, *position);
                    if (status) {
                        send(player_copy.uuid, "home.set", {{"name", name.empty() ? std::string("home") : name}});
                    }
                    else {
                        report_teleport_error(deps_, player_copy.uuid, status, true, name);
                    }
                    open_home_menu(player_copy, 1);
                });
            if (!modal_opened) {
                deps_.log.warning("home: cannot open the set-home modal: " + modal_opened.message);
            }
            return;
        }
        constexpr std::string_view delete_prefix = "delete:";
        if (teleport::starts_with(response.action, delete_prefix)) {
            if (!deps_.permissions.has(player.uuid, kPermissionHomeCommand)) {
                send_error(player.uuid, "common.error.no_permission");
                return;
            }
            const std::string name = response.action.substr(delete_prefix.size());
            if (name.empty()) {
                return;
            }
            FormModel confirm;
            confirm.kind = FormKind::message;
            confirm.title = local_of(deps_, player.uuid, "Delete home \"" + name + "\"?",
                                     "删除家 \"" + name + "\"？");
            confirm.content = local_of(deps_, player.uuid, "This cannot be undone.", "此操作无法撤销。");
            confirm.controls.emplace_back(
                FormButton{local_of(deps_, player.uuid, "Delete", "删除"), "", "delete", true});
            confirm.controls.emplace_back(
                FormButton{local_of(deps_, player.uuid, "Cancel", "取消"), "", "cancel", true});
            const PlayerRef player_copy = player;
            const std::string home_name = name;
            const Status confirm_opened = deps_.forms.open(
                player.uuid, confirm, [this, player_copy, home_name](const FormResponse &confirm_response) {
                    if (confirm_response.closed) {
                        return;
                    }
                    if (!deps_.world.is_online(player_copy.uuid) || deps_.world.is_dead(player_copy.uuid)) {
                        return;
                    }
                    if (!deps_.permissions.has(player_copy.uuid, kPermissionHomeCommand)) {
                        send_error(player_copy.uuid, "common.error.no_permission");
                        return;
                    }
                    if (confirm_response.message_button == 0) {
                        const Status status = delete_home(player_copy.uuid, home_name);
                        if (status) {
                            send(player_copy.uuid, "home.deleted", {{"name", home_name}});
                        }
                        else {
                            report_teleport_error(deps_, player_copy.uuid, status, true, home_name);
                        }
                    }
                    open_home_menu(player_copy, 1);
                });
            if (!confirm_opened) {
                deps_.log.warning("home: cannot open the delete confirmation: " + confirm_opened.message);
            }
            return;
        }
        if (!teleport::starts_with(response.action, kHomeActionPrefix)) {
            return;
        }
        const std::string name = response.action.substr(kHomeActionPrefix.size());
        if (name.empty()) {
            return;
        }
        if (!deps_.permissions.has(player.uuid, kPermissionHomeCommand)) {
            send_error(player.uuid, "common.error.no_permission");
            return;
        }
        const Status status = teleport_home(player, name);
        if (!status) {
            report_teleport_error(deps_, player.uuid, status, true, name);
        }
    });
    if (!opened) {
        deps_.log.warning("home: cannot open the home menu: " + opened.message);
    }
}

void HomeService::clear()
{
    // Form sessions are owned by IFormService (forget_all on disable); there is
    // no module-owned form state to drop here.
}

// ---------------------------------------------------------------------------
// WarpService
// ---------------------------------------------------------------------------

WarpService::WarpService(HomeDeps deps, WarmupRegistry &warmups) : deps_(deps), warmups_(warmups) {}

void WarpService::send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    home::send(deps_, player_uuid, key, placeholders);
}

void WarpService::send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    home::send_error(deps_, player_uuid, key, placeholders);
}

Status WarpService::set_warp(std::string_view name, const Position &position, std::string_view created_by)
{
    if (!deps_.config.warps.enabled) {
        return Status::failure(StatusCode::not_available, "warps are disabled");
    }
    if (!is_valid_key_name(name) || name.size() > kMaxKeyNameLength ||
        name.size() > deps_.config.warps.max_name_length) {
        return Status::failure(StatusCode::invalid_argument, "invalid warp name");
    }
    const Timestamp now = deps_.clock.now_ms();
    WarpRecord record;
    record.name = std::string(name);
    record.position = position;
    record.position.dimension = normalize_dimension(record.position.dimension);
    record.created_by = std::string(created_by);
    record.created_at = now;
    record.updated_at = now;
    return deps_.warps.upsert(record);
}

Status WarpService::delete_warp(std::string_view name)
{
    if (!deps_.config.warps.enabled) {
        return Status::failure(StatusCode::not_available, "warps are disabled");
    }
    if (name.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a warp name is required");
    }
    return deps_.warps.erase(name);
}

Outcome<WarpRecord> WarpService::get_warp(std::string_view name)
{
    return deps_.warps.get(name);
}

Outcome<std::vector<WarpRecord>> WarpService::list_warps()
{
    return deps_.warps.list();
}

Status WarpService::teleport_warp(const PlayerRef &player, std::string_view name)
{
    if (!deps_.config.warps.enabled) {
        return Status::failure(StatusCode::not_available, "warps are disabled");
    }
    Outcome<WarpRecord> warp;
    if (!name.empty()) {
        warp = deps_.warps.get(name);
        if (!warp) {
            return warp.status;
        }
    }
    else {
        Outcome<std::vector<WarpRecord>> warps = deps_.warps.list();
        if (!warps) {
            return warps.status;
        }
        if (warps.value.empty()) {
            return Status::failure(StatusCode::not_found, "no warps");
        }
        if (warps.value.size() > 1) {
            return Status::failure(StatusCode::invalid_argument, "ambiguous");
        }
        warp.value = warps.value.front();
        warp.status = Status::success();
    }
    if (!deps_.world.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    const std::string warp_name = warp.value.name;
    return begin_teleport(deps_, warmups_, player, warp.value.position, TeleportCause::warp, "warp",
                          deps_.config.warps.cooldown_seconds, deps_.config.warps.warmup_seconds,
                          [this, player, warp_name]() {
                              deps_.messages.send_raw(
                                  player.uuid,
                                  teleport::prefix_text(
                                      deps_.config,
                                      local_of(deps_, player.uuid, "Teleported to warp \"" + warp_name + "\".",
                                               "已传送到传送点 \"" + warp_name + "\"。")));
                          });
}

void WarpService::open_warp_menu(const PlayerRef &player, int page)
{
    open_warp_menu(player, page, deps_.forms, deps_.permissions);
}

void WarpService::open_warp_menu(const PlayerRef &player, int page, IFormService &forms,
                                 IPermissionService &permissions)
{
    if (!deps_.config.warps.enabled) {
        send_error(player.uuid, "common.error.not_available");
        return;
    }
    if (!deps_.world.is_online(player.uuid) || deps_.world.is_dead(player.uuid)) {
        return;
    }
    Outcome<std::vector<WarpRecord>> all = deps_.warps.list();
    if (!all) {
        deps_.log.warning("home: cannot list warps: " + all.status.message);
        send_error(player.uuid, "common.error.not_available");
        return;
    }
    if (all.value.empty()) {
        send(player.uuid, "warp.none");
        return;
    }
    const std::string locale = home::locale_of(deps_, player.uuid);
    const bool base_allowed = deps_.permissions.has(player.uuid, kPermissionWarpCommand);
    std::vector<WarpRecord> warps;
    for (const WarpRecord &warp : all.value) {
        if (!base_allowed && !deps_.permissions.has(player.uuid, "xxhh_edi.warp." + warp.name)) {
            continue;
        }
        warps.push_back(warp);
    }
    if (warps.empty()) {
        deps_.messages.send_raw(player.uuid,
                                teleport::prefix_text(deps_.config,
                                                      local_of(deps_, player.uuid,
                                                               "No warps are available to you.",
                                                               "当前没有对你可用的传送点。")));
        return;
    }

    const int page_size = std::min(std::max(static_cast<int>(deps_.config.menu.page_size), 1), 12);
    const int pages = page_count(static_cast<int>(warps.size()), page_size);
    const int clamped = clamp_page(page, pages);
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * page_size);
    const std::size_t last = std::min(warps.size(), first + static_cast<std::size_t>(page_size));

    FormModel form;
    form.kind = FormKind::action;
    form.title = local_of(deps_, player.uuid, "Warps", "传送点");
    form.content = page_label(deps_, player.uuid, clamped, pages);
    for (std::size_t i = first; i < last; ++i) {
        const WarpRecord &warp = warps[i];
        form.controls.emplace_back(FormLabel{warp.name + "  " + teleport::format_position(warp.position)});
        form.controls.emplace_back(make_button(local_of(deps_, player.uuid, "Teleport", "传送"),
                                               std::string(kWarpActionPrefix) + warp.name));
    }
    if (clamped > 1) {
        form.controls.emplace_back(make_button(
            teleport::key_or(deps_.messages, "menu.button.prev", home::locale_of(deps_, player.uuid), "Previous",
                             "上一页"),
            std::string(kActionPrev)));
    }
    if (clamped < pages) {
        form.controls.emplace_back(make_button(
            teleport::key_or(deps_.messages, "menu.button.next", home::locale_of(deps_, player.uuid), "Next", "下一页"),
            std::string(kActionNext)));
    }
    form.controls.emplace_back(make_button(
        teleport::key_or(deps_.messages, "menu.button.close", home::locale_of(deps_, player.uuid), "Close", "关闭"),
        std::string(kActionClose)));

    const Uuid uuid = player.uuid;
    (void)permissions;  // menu clicks re-check deps_.permissions (the same core service)
    const Status opened = forms.open(uuid, form, [this, player, clamped](const FormResponse &response) {
        if (response.closed || !response.values_valid) {
            return;
        }
        if (response.action == kActionClose) {
            return;
        }
        if (response.action == kActionPrev) {
            open_warp_menu(player, clamped - 1);
            return;
        }
        if (response.action == kActionNext) {
            open_warp_menu(player, clamped + 1);
            return;
        }
        if (!teleport::starts_with(response.action, kWarpActionPrefix)) {
            return;
        }
        const std::string name = response.action.substr(kWarpActionPrefix.size());
        if (name.empty()) {
            return;
        }
        if (!deps_.world.is_online(player.uuid) || deps_.world.is_dead(player.uuid)) {
            return;
        }
        const bool base_allowed = deps_.permissions.has(player.uuid, kPermissionWarpCommand);
        const bool specific_allowed =
            deps_.permissions.has(player.uuid, "xxhh_edi.warp." + name);
        if (!base_allowed && !specific_allowed) {
            send_error(player.uuid, "common.error.no_permission");
            return;
        }
        const Status status = teleport_warp(player, name);
        if (!status) {
            report_teleport_error(deps_, player.uuid, status, false, name);
        }
    });
    if (!opened) {
        deps_.log.warning("home: cannot open the warp menu: " + opened.message);
    }
}

void WarpService::clear() {}

}  // namespace edi::home
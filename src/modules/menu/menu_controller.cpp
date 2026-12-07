// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "menu_controller.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <unordered_set>
#include <utility>

#include "menu_pages.h"

namespace edi::menu {
namespace {

[[nodiscard]] bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

/// Used only to discover which ids a feature module contributed, regardless of
/// this player's permissions. A registered id is never replaced by a built-in
/// fallback, even when the player cannot see the module's entry: hiding an
/// entry must not silently re-expose the generic page.
class AllowAllPermissions final : public IPermissionService {
public:
    [[nodiscard]] bool has(const Uuid &, std::string_view) const override { return true; }
    [[nodiscard]] bool console_has(std::string_view) const override { return true; }
};

/// Records the next FormModel a module tries to open instead of sending it.
/// The failure status keeps modules such as teleport from arming their own
/// refresh timers while the menu owns the visible page. The module logs a
/// warning, which is harmless: the menu immediately renders the captured
/// content itself.
class CapturingForms final : public IFormService {
public:
    FormModel model{};
    FormSubmitHandler handler{};
    bool captured{false};

    Status open(const Uuid &, const FormModel &form, FormSubmitHandler on_submit) override
    {
        model = form;
        handler = std::move(on_submit);
        captured = true;
        return Status::failure(StatusCode::not_available, "captured by the menu module");
    }
    void close(const Uuid &) override {}
    void forget(const Uuid &) override {}
    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view, bool &valid) const override
    {
        valid = false;
        return {};
    }
};

/// Wraps the core form service handed to a module-provided menu entry. Any
/// ActionForm the entry opens gets one extra button that returns to the hub, so
/// third-party subpages cannot trap the player. The injected button has a
/// private action id, which keeps the entry's own "back"/"prev" handling
/// untouched.
class HubBackForms final : public IFormService {
public:
    HubBackForms(IFormService &inner, std::function<void()> back, std::string label)
        : inner_(inner), back_(std::move(back)), label_(std::move(label))
    {
    }

    Status open(const Uuid &player_uuid, const FormModel &form, FormSubmitHandler on_submit) override
    {
        FormModel decorated = form;
        bool already_has_hub_button = false;
        for (const FormControl &control : decorated.controls) {
            if (const auto *button = std::get_if<FormButton>(&control);
                button != nullptr && button->action == kActionReturnHub) {
                already_has_hub_button = true;
                break;
            }
        }
        if (decorated.kind == FormKind::action && !already_has_hub_button) {
            decorated.controls.emplace_back(
                FormButton{truncate_text(label_), "", std::string(kActionReturnHub), true});
        }

        std::function<void()> back = back_;
        return inner_.open(
            player_uuid, decorated,
            [back = std::move(back), handler = std::move(on_submit)](const FormResponse &response) mutable {
                if (!response.closed && response.action == kActionReturnHub) {
                    if (back) {
                        back();
                    }
                    return;
                }
                if (handler) {
                    handler(response);
                }
            });
    }

    void close(const Uuid &player_uuid) override { inner_.close(player_uuid); }
    void forget(const Uuid &player_uuid) override { inner_.forget(player_uuid); }
    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view json_array,
                                                              bool &valid) const override
    {
        return inner_.parse_modal_values(json_array, valid);
    }

private:
    IFormService &inner_;
    std::function<void()> back_;
    std::string label_;
};

[[nodiscard]] const CommandSpec *find_command(std::string_view name)
{
    for (const CommandSpec &spec : kCommands) {
        if (spec.name == name) {
            return &spec;
        }
    }
    return nullptr;
}

[[nodiscard]] std::vector<const CommandSpec *> commands_for_section(IPermissionService &permissions,
                                                                    const Uuid &uuid, Section section)
{
    switch (section) {
        case Section::teleport:
            return permitted_commands(permissions, uuid, ModuleId::teleport);
        case Section::home:
            return permitted_commands(permissions, uuid, ModuleId::home,
                                      {"sethome", "home", "delhome", "homes"});
        case Section::warp:
            return permitted_commands(permissions, uuid, ModuleId::home,
                                      {"setwarp", "warp", "delwarp", "warps"});
        case Section::shop:
            return permitted_commands(permissions, uuid, ModuleId::shop);
        case Section::balance:
            return permitted_commands(permissions, uuid, ModuleId::economy,
                                      {"balance", "pay", "baltop"});
        case Section::suicide:
        case Section::unknown:
            return {};
    }
    return {};
}

[[nodiscard]] std::string_view action_permission(std::string_view action)
{
    if (starts_with(action, kActionTpaPrefix)) {
        return "xxhh_edi.command.tpa";
    }
    if (starts_with(action, kActionTpAcceptPrefix)) {
        return "xxhh_edi.command.tpaccept";
    }
    if (starts_with(action, kActionTpDenyPrefix)) {
        return "xxhh_edi.command.tpdeny";
    }
    return {};
}

/// Pending tpa requests expire on a 120s TTL. The menu cannot read the exact
/// creation time from the captured labels, so it re-captures at a bounded
/// cadence while a pending block is present. This keeps the list empty shortly
/// after expiry without touching the module's state.
constexpr std::uint32_t kTeleportRefreshMs = 10'000;

}  // namespace

MenuController::MenuController(MenuDeps deps) : deps_(deps) {}

MenuController::~MenuController() = default;

void MenuController::shutdown()
{
    enabled_ = false;
    for (const auto &entry : teleport_refresh_tokens_) {
        if (entry.second != 0) {
            deps_.tasks.cancel(entry.second);
        }
    }
    teleport_refresh_tokens_.clear();
    teleport_refresh_generations_.clear();
    last_clock_ms_.clear();
    hub_page_.clear();
    suicide_deadlines_.clear();
    teleport_sessions_.clear();
}

void MenuController::cancel_teleport_refresh(const Uuid &uuid)
{
    const auto it = teleport_refresh_tokens_.find(uuid);
    if (it != teleport_refresh_tokens_.end()) {
        if (it->second != 0) {
            deps_.tasks.cancel(it->second);
        }
        teleport_refresh_tokens_.erase(it);
    }
    // Invalidate a callback that has already been handed to the scheduler.
    ++teleport_refresh_generations_[uuid];
}

bool MenuController::can_use_menu(const PlayerRef &player) const
{
    if (!enabled_ || !deps_.config.menu.enabled || player.uuid.empty()) {
        return false;
    }
    return deps_.world.is_online(player.uuid) && !deps_.world.is_dead(player.uuid);
}

int MenuController::current_page(const Uuid &uuid) const
{
    const auto it = hub_page_.find(uuid);
    return it == hub_page_.end() ? 1 : it->second;
}

// ---------------------------------------------------------------------------
// Hub
// ---------------------------------------------------------------------------

MenuController::HubSnapshot MenuController::collect_items(const PlayerRef &player, std::string_view locale)
{
    HubSnapshot snapshot;
    snapshot.page_size = clamp_int(deps_.config.menu.page_size, 1, 12);

    MenuContext context{player, deps_.messages, deps_.forms, deps_.permissions};
    snapshot.registered = deps_.entries.visible_entries(context);

    // Which built-in ids are owned by a feature module at all? An allow-all
    // probe distinguishes "not contributed" from "hidden for this player".
    AllowAllPermissions probe_permissions;
    MenuContext probe{player, deps_.messages, deps_.forms, probe_permissions};
    std::unordered_set<std::string> owned_ids;
    for (const MenuEntry &entry : deps_.entries.visible_entries(probe)) {
        owned_ids.insert(entry.id);
    }

    std::unordered_set<std::string> seen;
    snapshot.items.reserve(snapshot.registered.size() + 6);
    for (const MenuEntry &entry : snapshot.registered) {
        const Section section = section_of(entry.id);
        HubItem item;
        item.id = entry.id;
        item.label = entry_label(deps_.messages, entry, locale);
        item.order = section == Section::unknown ? entry.order : section_order(section);
        item.builtin = false;
        snapshot.items.push_back(std::move(item));
        seen.insert(entry.id);

        // Feature modules register labels localized for the *default* locale at
        // initialize time. Re-localize a built-in label for this player when it
        // matches the default-locale translation verbatim. The teleport section
        // has no shipped language key, so its label uses the built-in literal.
        if (section == Section::teleport) {
            if (snapshot.items.back().label == "Teleport" || snapshot.items.back().label == "传送") {
                snapshot.items.back().label = section_label(deps_.messages, section, locale);
            }
        }
        else if (section != Section::unknown) {
            const std::string key = "menu.entry." + std::string(section_id(section));
            // Modules register labels in whichever locale they default to, so
            // compare against both shipped locales before relocalizing.
            const std::string en_label = deps_.messages.translate(key, {}, "en_US");
            const std::string zh_label = deps_.messages.translate(key, {}, "zh_CN");
            if (snapshot.items.back().label == en_label || snapshot.items.back().label == zh_label) {
                snapshot.items.back().label = section_label(deps_.messages, section, locale);
            }
        }
    }

    static constexpr Section kSections[] = {Section::teleport, Section::home, Section::warp, Section::shop,
                                            Section::balance, Section::suicide};
    for (const Section section : kSections) {
        const std::string_view id = section_id(section);
        if (id.empty() || seen.count(std::string(id)) != 0 || owned_ids.count(std::string(id)) != 0) {
            continue;
        }
        if (!section_visible(deps_.config, deps_.permissions, player.uuid, section)) {
            continue;
        }
        HubItem item;
        item.id = std::string(id);
        item.label = section_label(deps_.messages, section, locale);
        item.order = section_order(section);
        item.builtin = true;
        snapshot.items.push_back(std::move(item));
    }

    std::stable_sort(snapshot.items.begin(), snapshot.items.end(), [](const HubItem &left, const HubItem &right) {
        const Section left_section = section_of(left.id);
        const Section right_section = section_of(right.id);
        const int left_rank = left_section == Section::unknown ? 1000 : section_order(left_section);
        const int right_rank = right_section == Section::unknown ? 1000 : section_order(right_section);
        if (left_rank != right_rank) {
            return left_rank < right_rank;
        }
        if (left.order != right.order) {
            return left.order < right.order;
        }
        return left.id < right.id;
    });
    return snapshot;
}

void MenuController::open_main(const PlayerRef &player)
{
    open_page(player, 1);
}

void MenuController::open_page(const PlayerRef &player, int page)
{
    if (!can_use_menu(player)) {
        return;
    }
    cancel_teleport_refresh(player.uuid);
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    HubSnapshot snapshot = collect_items(player, locale);
    const int pages = page_count(static_cast<int>(snapshot.items.size()), snapshot.page_size);
    const int requested = page > 0 ? page : current_page(player.uuid);
    const int clamped = clamp_int(requested, 1, pages);

    HubPageSpec spec;
    spec.page = clamped;
    spec.page_size = snapshot.page_size;
    spec.total = static_cast<int>(snapshot.items.size());
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * snapshot.page_size);
    const std::size_t last = std::min(snapshot.items.size(), first + static_cast<std::size_t>(snapshot.page_size));
    if (first < snapshot.items.size()) {
        spec.items.assign(snapshot.items.begin() + static_cast<std::ptrdiff_t>(first),
                          snapshot.items.begin() + static_cast<std::ptrdiff_t>(last));
    }

    FormModel form = MenuPages::build_hub(spec, deps_.messages, locale);
    hub_page_[player.uuid] = clamped;
    const Status status = deps_.forms.open(player.uuid, form, [this, player](const FormResponse &response) {
        on_hub_response(player, response);
    });
    if (!status) {
        deps_.log.warning("menu: could not open the hub for " + player.name + ": " + status.message);
        hub_page_.erase(player.uuid);
    }
}

void MenuController::on_hub_response(const PlayerRef &player, const FormResponse &response)
{
    if (!enabled_ || response.closed) {
        return;
    }
    if (!response.values_valid) {
        deps_.log.debug("menu: ignoring a malformed hub response from " + player.name);
        return;
    }
    if (response.action == kActionClose) {
        deps_.messages.send(player.uuid, "menu.closed");
        return;
    }
    if (response.action == kActionPrev) {
        open_page(player, current_page(player.uuid) - 1);
        return;
    }
    if (response.action == kActionNext) {
        open_page(player, current_page(player.uuid) + 1);
        return;
    }
    if (starts_with(response.action, kActionOpenPrefix)) {
        open_entry(player, current_page(player.uuid),
                   std::string_view(response.action).substr(kActionOpenPrefix.size()));
        return;
    }
    deps_.log.debug("menu: unknown hub action '" + response.action + "'");
}

void MenuController::open_entry(const PlayerRef &player, int hub_page, std::string_view entry_id)
{
    if (!can_use_menu(player)) {
        return;
    }
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    HubSnapshot snapshot = collect_items(player, locale);

    bool visible_registered = false;
    for (const MenuEntry &entry : snapshot.registered) {
        if (entry.id == entry_id) {
            visible_registered = true;
            break;
        }
    }

    AllowAllPermissions probe_permissions;
    MenuContext probe{player, deps_.messages, deps_.forms, probe_permissions};
    const std::vector<MenuEntry> owned = deps_.entries.visible_entries(probe);
    const bool owned_by_module =
        std::any_of(owned.begin(), owned.end(), [&](const MenuEntry &entry) { return entry.id == entry_id; });

    if (owned_by_module && !visible_registered) {
        // The entry vanished (permission lost / module disabled): never fall
        // back to the generic page behind the module's back.
        open_page(player, hub_page);
        return;
    }

    const Section section = section_of(entry_id);
    if (section == Section::teleport || section == Section::home || section == Section::warp ||
        section == Section::suicide) {
        if (!section_visible(deps_.config, deps_.permissions, player.uuid, section)) {
            // Permission was lost after the hub was rendered.
            open_page(player, hub_page);
            return;
        }
        if (section == Section::teleport) {
            open_teleport(player, 1);
        }
        else if (section == Section::home) {
            open_home(player, 1);
        }
        else if (section == Section::warp) {
            open_warp(player, 1);
        }
        else {
            open_suicide_confirm(player, hub_page);
        }
        return;
    }

    for (const MenuEntry &entry : snapshot.registered) {
        if (entry.id != entry_id) {
            continue;
        }
        if (!entry.open) {
            deps_.log.debug("menu: entry '" + entry.id + "' has no open handler");
            open_page(player, hub_page);
            return;
        }
        const std::string back_label = local_text(locale, "Main menu", "返回主菜单");
        HubBackForms decorated(deps_.forms, [this, player, hub_page]() {
            if (enabled_) {
                open_page(player, hub_page);
            }
        }, back_label);
        MenuContext context{player, deps_.messages, decorated, deps_.permissions};
        try {
            entry.open(context);
        }
        catch (const std::exception &e) {
            deps_.log.error("menu: entry '" + entry.id + "' threw: " + e.what());
            open_page(player, hub_page);
        }
        return;
    }

    if (section != Section::unknown && section_visible(deps_.config, deps_.permissions, player.uuid, section)) {
        open_section(player, section, hub_page);
        return;
    }
    open_page(player, hub_page);
}

// ---------------------------------------------------------------------------
// Teleport page
// ---------------------------------------------------------------------------

std::vector<PlayerRef> MenuController::other_online_players(const PlayerRef &player) const
{
    std::vector<PlayerRef> players;
    for (const PlayerRef &candidate : deps_.world.online_players()) {
        if (candidate.uuid != player.uuid) {
            players.push_back(candidate);
        }
    }
    std::stable_sort(players.begin(), players.end(), [](const PlayerRef &left, const PlayerRef &right) {
        return left.name < right.name;
    });
    return players;
}

bool MenuController::capture_pending(const PlayerRef &player, std::vector<FormControl> &pending,
                                     FormSubmitHandler &handler)
{
    MenuContext lookup{player, deps_.messages, deps_.forms, deps_.permissions};
    const std::vector<MenuEntry> entries = deps_.entries.visible_entries(lookup);
    const MenuEntry *teleport_entry = nullptr;
    for (const MenuEntry &candidate : entries) {
        if (candidate.id == "teleport") {
            teleport_entry = &candidate;
            break;
        }
    }
    if (teleport_entry == nullptr || !teleport_entry->open) {
        return false;
    }

    CapturingForms capture;
    MenuContext context{player, deps_.messages, capture, deps_.permissions};
    try {
        teleport_entry->open(context);
    }
    catch (const std::exception &e) {
        deps_.log.debug("menu: capturing the teleport page threw: " + std::string(e.what()));
        return false;
    }
    if (!capture.captured) {
        return false;
    }
    handler = std::move(capture.handler);
    for (const FormControl &control : capture.model.controls) {
        if (std::holds_alternative<FormDivider>(control)) {
            break;
        }
        if (const auto *button = std::get_if<FormButton>(&control); button != nullptr) {
            const std::string_view node = action_permission(button->action);
            if (!node.empty() && !deps_.permissions.has(player.uuid, node)) {
                continue;
            }
        }
        pending.push_back(control);
    }
    return true;
}

void MenuController::open_teleport(const PlayerRef &player, int page)
{
    if (!can_use_menu(player) ||
        !section_visible(deps_.config, deps_.permissions, player.uuid, Section::teleport)) {
        return;
    }
    cancel_teleport_refresh(player.uuid);
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    const Uuid uuid = player.uuid;
    const int page_size = clamp_int(deps_.config.menu.page_size, 1, 12);

    std::vector<PlayerRef> players = other_online_players(player);
    if (!deps_.permissions.has(uuid, "xxhh_edi.command.tpa")) {
        players.clear();
    }
    const int pages = page_count(static_cast<int>(players.size()), page_size);
    const int clamped = clamp_int(page, 1, pages);
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * page_size);
    const std::size_t last = std::min(players.size(), first + static_cast<std::size_t>(page_size));

    std::vector<FormControl> pending;
    FormSubmitHandler handler;
    const bool captured = capture_pending(player, pending, handler);
    if (captured) {
        teleport_sessions_[uuid].handler = std::move(handler);
    }
    else {
        teleport_sessions_.erase(uuid);
    }

    TeleportPageView view;
    view.pending = std::move(pending);
    view.pending_captured = captured;
    view.page = clamped;
    view.page_size = page_size;
    view.player_total = static_cast<int>(players.size());
    for (std::size_t i = first; i < last; ++i) {
        view.players.push_back(players[i].name);
    }
    view.can_back = deps_.permissions.has(uuid, "xxhh_edi.command.back");
    view.can_spawn = deps_.permissions.has(uuid, "xxhh_edi.command.spawn");

    FormModel form = MenuPages::build_teleport_page(view, deps_.messages, locale);
    const bool has_pending = captured && view.pending.size() > 1;
    if (has_pending && enabled_) {
        const std::uint64_t generation = ++teleport_refresh_generations_[uuid];
        teleport_refresh_tokens_[uuid] = deps_.tasks.run_later(
            kTeleportRefreshMs, [this, player, clamped, generation]() {
                if (!enabled_) {
                    return;
                }
                const auto it = teleport_refresh_generations_.find(player.uuid);
                if (it == teleport_refresh_generations_.end() || it->second != generation) {
                    return;
                }
                if (!can_use_menu(player)) {
                    return;
                }
                open_teleport(player, clamped);
            });
    }
    const Status status = deps_.forms.open(
        uuid, form, [this, player, clamped](const FormResponse &response) {
            on_teleport_response(player, clamped, response);
        });
    if (!status) {
        cancel_teleport_refresh(uuid);
        deps_.log.warning("menu: could not open the teleport page for " + player.name + ": " + status.message);
    }
}

void MenuController::on_teleport_response(const PlayerRef &player, int page, const FormResponse &response)
{
    if (!enabled_) {
        return;
    }
    cancel_teleport_refresh(player.uuid);
    if (response.closed) {
        teleport_sessions_.erase(player.uuid);
        return;
    }
    if (!response.values_valid) {
        return;
    }
    if (response.action == kActionReturnHub) {
        teleport_sessions_.erase(player.uuid);
        open_page(player, current_page(player.uuid));
        return;
    }
    if (response.action == kActionClose) {
        teleport_sessions_.erase(player.uuid);
        return;
    }
    if (response.action == kActionPrev) {
        open_teleport(player, page - 1);
        return;
    }
    if (response.action == kActionNext) {
        open_teleport(player, page + 1);
        return;
    }
    if (response.action == kActionTeleportBack) {
        act_back(player, page);
        open_teleport(player, page);
        return;
    }
    if (response.action == kActionTeleportSpawn) {
        act_spawn(player, page);
        open_teleport(player, page);
        return;
    }
    if (starts_with(response.action, kActionTpaPrefix) ||
        starts_with(response.action, kActionTpAcceptPrefix) ||
        starts_with(response.action, kActionTpDenyPrefix)) {
        forward_teleport_action(player, page, response.action);
    }
}

void MenuController::forward_teleport_action(const PlayerRef &player, int page, std::string_view action)
{
    const std::string_view node = action_permission(action);
    if (!node.empty() && !deps_.permissions.has(player.uuid, node)) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        open_teleport(player, page);
        return;
    }
    if (!can_use_menu(player)) {
        return;
    }
    const auto it = teleport_sessions_.find(player.uuid);
    if (it == teleport_sessions_.end() || !it->second.handler) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        open_teleport(player, page);
        return;
    }
    FormResponse forwarded;
    forwarded.player_uuid = player.uuid;
    forwarded.values_valid = true;
    forwarded.action = std::string(action);
    try {
        it->second.handler(forwarded);
    }
    catch (const std::exception &e) {
        deps_.log.error("menu: forwarded teleport action threw: " + std::string(e.what()));
    }
    // The module re-rendered its own page through its private form service;
    // replace it with the menu-owned page so pagination/back/close survive.
    open_teleport(player, page);
}

void MenuController::act_back(const PlayerRef &player, int page)
{
    (void)page;
    if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.back")) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        return;
    }
    const Outcome<PlayerStateRecord> state = deps_.player_state.get(player.uuid);
    if (!state) {
        deps_.messages.send_error(player.uuid, "teleport.back.none");
        return;
    }
    (void)teleport_to(player, state.value.back_position, "back", deps_.config.teleport.back_cooldown_seconds, 0,
                      TeleportCause::back, "Returned to your last location.", "已返回上一次位置。");
}

void MenuController::act_spawn(const PlayerRef &player, int page)
{
    (void)page;
    if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.spawn")) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        return;
    }
    if (!deps_.config.spawn.enabled) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        return;
    }
    Position spawn;
    spawn.dimension = deps_.config.spawn.dimension;
    spawn.pos = deps_.config.spawn.position;
    spawn.rot = deps_.config.spawn.rotation;
    (void)teleport_to(player, spawn, "spawn", deps_.config.teleport.spawn_cooldown_seconds,
                      deps_.config.teleport.warmup_seconds, TeleportCause::spawn, "Teleported to spawn.",
                      "已传送到出生点。");
}

// ---------------------------------------------------------------------------
// Home page
// ---------------------------------------------------------------------------

int MenuController::max_homes(const Uuid &uuid) const
{
    if (deps_.permissions.has(uuid, kPermissionHomesUnlimited)) {
        return std::numeric_limits<int>::max();
    }
    return std::max(0, deps_.config.homes.max_homes);
}

void MenuController::open_home(const PlayerRef &player, int page)
{
    if (!can_use_menu(player) || !deps_.config.homes.enabled ||
        !section_visible(deps_.config, deps_.permissions, player.uuid, Section::home)) {
        return;
    }
    cancel_teleport_refresh(player.uuid);
    const Outcome<std::vector<HomeRecord>> homes = deps_.homes.list(player.uuid);
    if (!homes) {
        deps_.log.warning("menu: cannot list homes: " + homes.status.message);
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        return;
    }
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    const int page_size = clamp_int(deps_.config.menu.page_size, 1, 12);
    const int total = static_cast<int>(homes.value.size());
    const int pages = page_count(total, page_size);
    const int clamped = clamp_int(page, 1, pages);
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * page_size);
    const std::size_t last = std::min(homes.value.size(), first + static_cast<std::size_t>(page_size));

    HomePageView view;
    view.page = clamped;
    view.page_size = page_size;
    view.total = total;
    view.can_set = deps_.permissions.has(player.uuid, "xxhh_edi.command.sethome");
    view.can_delete = deps_.permissions.has(player.uuid, "xxhh_edi.command.delhome");
    if (first < homes.value.size()) {
        view.homes.assign(homes.value.begin() + static_cast<std::ptrdiff_t>(first),
                          homes.value.begin() + static_cast<std::ptrdiff_t>(last));
    }

    FormModel form = MenuPages::build_home_page(view, deps_.messages, locale);
    const Status status = deps_.forms.open(
        player.uuid, form, [this, player, clamped](const FormResponse &response) {
            on_home_response(player, clamped, response);
        });
    if (!status) {
        deps_.log.warning("menu: could not open the home page for " + player.name + ": " + status.message);
    }
}

void MenuController::on_home_response(const PlayerRef &player, int page, const FormResponse &response)
{
    if (!enabled_ || response.closed || !response.values_valid) {
        return;
    }
    if (response.action == kActionReturnHub) {
        open_page(player, current_page(player.uuid));
        return;
    }
    if (response.action == kActionClose) {
        return;
    }
    if (response.action == kActionPrev) {
        open_home(player, page - 1);
        return;
    }
    if (response.action == kActionNext) {
        open_home(player, page + 1);
        return;
    }
    if (!can_use_menu(player)) {
        return;
    }
    if (response.action == kActionSetHome) {
        if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.sethome")) {
            deps_.messages.send_error(player.uuid, "common.error.no_permission");
            return;
        }
        open_set_home_modal(player, page);
        return;
    }
    if (starts_with(response.action, kActionHomeDeletePrefix)) {
        if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.delhome")) {
            deps_.messages.send_error(player.uuid, "common.error.no_permission");
            return;
        }
        open_delete_home_confirm(player, page,
                                 std::string(std::string_view(response.action).substr(
                                     kActionHomeDeletePrefix.size())));
        return;
    }
    if (starts_with(response.action, kActionHomePrefix)) {
        if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.home")) {
            deps_.messages.send_error(player.uuid, "common.error.no_permission");
            return;
        }
        const std::string name(
            std::string_view(response.action).substr(kActionHomePrefix.size()));
        const Outcome<HomeRecord> home = deps_.homes.get(player.uuid, name);
        if (!home) {
            deps_.messages.send_error(player.uuid, "home.not_found", {{"name", name}});
            open_home(player, page);
            return;
        }
        const std::string resolved = home.value.name;
        (void)teleport_to(player, home.value.position, "home", deps_.config.homes.cooldown_seconds,
                          deps_.config.homes.warmup_seconds, TeleportCause::home,
                          "Teleported to home \"" + resolved + "\".",
                          "已传送到家 \"" + resolved + "\"。");
        open_home(player, page);
    }
}

void MenuController::open_set_home_modal(const PlayerRef &player, int page)
{
    if (!can_use_menu(player)) {
        return;
    }
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    FormModel modal = MenuPages::build_set_home_modal(deps_.messages, locale);
    const Status status = deps_.forms.open(
        player.uuid, modal, [this, player, page](const FormResponse &response) {
            on_set_home_response(player, page, response);
        });
    if (!status) {
        deps_.log.warning("menu: could not open the set-home modal for " + player.name + ": " + status.message);
    }
}

void MenuController::on_set_home_response(const PlayerRef &player, int page, const FormResponse &response)
{
    if (!enabled_) {
        return;
    }
    if (response.closed || !response.values_valid) {
        // Cancelling the modal goes back to the home page instead of losing it.
        open_home(player, page);
        return;
    }
    if (!can_use_menu(player)) {
        return;
    }
    if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.sethome")) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        open_home(player, page);
        return;
    }
    const std::string name = response.values.empty() ? std::string() : response.values.front();
    const std::optional<Position> position = deps_.world.player_position(player.uuid);
    if (!position) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        open_home(player, page);
        return;
    }
    const Status status = set_home(player, name, *position);
    if (status) {
        deps_.messages.send(player.uuid, "home.set", {{"name", name.empty() ? std::string("home") : name}});
    }
    else if (status.code == StatusCode::invalid_argument) {
        deps_.messages.send_error(player.uuid, "common.error.invalid_name", {{"name", name}});
    }
    else if (status.code == StatusCode::limit_reached) {
        deps_.messages.send_error(player.uuid, "home.limit",
                                  {{"limit", std::to_string(max_homes(player.uuid))}});
    }
    else if (status.code == StatusCode::already_exists) {
        deps_.messages.send_raw(player.uuid, prefix_text(deps_.config,
                                                         local_text(locale_of(deps_.messages, deps_.config, player),
                                                                    "A home with that name already exists.",
                                                                    "已存在同名的家。")));
    }
    else {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
    }
    open_home(player, page);
}

void MenuController::open_delete_home_confirm(const PlayerRef &player, int page, const std::string &home_name)
{
    if (!can_use_menu(player)) {
        return;
    }
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    FormModel confirm = MenuPages::build_delete_home_confirm(home_name, deps_.messages, locale);
    const Status status = deps_.forms.open(
        player.uuid, confirm, [this, player, page, home_name](const FormResponse &response) {
            on_delete_home_response(player, page, home_name, response);
        });
    if (!status) {
        deps_.log.warning("menu: could not open the delete-home confirmation for " + player.name + ": " +
                          status.message);
    }
}

void MenuController::on_delete_home_response(const PlayerRef &player, int page, std::string home_name,
                                             const FormResponse &response)
{
    if (!enabled_) {
        return;
    }
    if (response.closed || response.message_button == 1) {
        open_home(player, page);
        return;
    }
    if (response.message_button != 0) {
        return;
    }
    if (!can_use_menu(player)) {
        return;
    }
    if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.delhome")) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        open_home(player, page);
        return;
    }
    const Status status = delete_home(player.uuid, home_name);
    if (status) {
        deps_.messages.send(player.uuid, "home.deleted", {{"name", home_name}});
    }
    else if (status.code == StatusCode::not_found) {
        deps_.messages.send_error(player.uuid, "home.not_found", {{"name", home_name}});
    }
    else {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
    }
    open_home(player, page);
}

Status MenuController::set_home(const PlayerRef &player, std::string_view name, const Position &position)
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

Status MenuController::delete_home(const Uuid &uuid, std::string_view name)
{
    if (!deps_.config.homes.enabled) {
        return Status::failure(StatusCode::not_available, "homes are disabled");
    }
    if (uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    const Outcome<HomeRecord> home = deps_.homes.get(uuid, name);
    if (!home) {
        return home.status;
    }
    return deps_.homes.erase(uuid, home.value.name);
}

// ---------------------------------------------------------------------------
// Warp page
// ---------------------------------------------------------------------------

std::vector<WarpRecord> MenuController::visible_warps(const Uuid &uuid)
{
    std::vector<WarpRecord> warps;
    const Outcome<std::vector<WarpRecord>> all = deps_.warps.list();
    if (!all) {
        return warps;
    }
    const bool base_allowed = deps_.permissions.has(uuid, "xxhh_edi.command.warp");
    for (const WarpRecord &warp : all.value) {
        if (!base_allowed && !deps_.permissions.has(uuid, "xxhh_edi.warp." + warp.name)) {
            continue;
        }
        warps.push_back(warp);
    }
    return warps;
}

void MenuController::open_warp(const PlayerRef &player, int page)
{
    if (!can_use_menu(player) || !deps_.config.warps.enabled ||
        !section_visible(deps_.config, deps_.permissions, player.uuid, Section::warp)) {
        return;
    }
    cancel_teleport_refresh(player.uuid);
    const std::vector<WarpRecord> warps = visible_warps(player.uuid);
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    const int page_size = clamp_int(deps_.config.menu.page_size, 1, 12);
    const int total = static_cast<int>(warps.size());
    const int pages = page_count(total, page_size);
    const int clamped = clamp_int(page, 1, pages);
    const std::size_t first = static_cast<std::size_t>((clamped - 1) * page_size);
    const std::size_t last = std::min(warps.size(), first + static_cast<std::size_t>(page_size));

    WarpPageView view;
    view.page = clamped;
    view.page_size = page_size;
    view.total = total;
    if (first < warps.size()) {
        view.warps.assign(warps.begin() + static_cast<std::ptrdiff_t>(first),
                          warps.begin() + static_cast<std::ptrdiff_t>(last));
    }

    FormModel form = MenuPages::build_warp_page(view, deps_.messages, locale);
    const Status status = deps_.forms.open(
        player.uuid, form, [this, player, clamped](const FormResponse &response) {
            on_warp_response(player, clamped, response);
        });
    if (!status) {
        deps_.log.warning("menu: could not open the warp page for " + player.name + ": " + status.message);
    }
}

void MenuController::on_warp_response(const PlayerRef &player, int page, const FormResponse &response)
{
    if (!enabled_ || response.closed || !response.values_valid) {
        return;
    }
    if (response.action == kActionReturnHub) {
        open_page(player, current_page(player.uuid));
        return;
    }
    if (response.action == kActionClose) {
        return;
    }
    if (response.action == kActionPrev) {
        open_warp(player, page - 1);
        return;
    }
    if (response.action == kActionNext) {
        open_warp(player, page + 1);
        return;
    }
    if (!can_use_menu(player)) {
        return;
    }
    if (starts_with(response.action, kActionWarpPrefix)) {
        const std::string name(
            std::string_view(response.action).substr(kActionWarpPrefix.size()));
        const bool base_allowed = deps_.permissions.has(player.uuid, "xxhh_edi.command.warp");
        if (!base_allowed && !deps_.permissions.has(player.uuid, "xxhh_edi.warp." + name)) {
            deps_.messages.send_error(player.uuid, "common.error.no_permission");
            return;
        }
        const Outcome<WarpRecord> warp = deps_.warps.get(name);
        if (!warp) {
            deps_.messages.send_error(player.uuid, "warp.not_found", {{"name", name}});
            open_warp(player, page);
            return;
        }
        const std::string resolved = warp.value.name;
        (void)teleport_to(player, warp.value.position, "warp", deps_.config.warps.cooldown_seconds,
                          deps_.config.warps.warmup_seconds, TeleportCause::warp,
                          "Teleported to warp \"" + resolved + "\".",
                          "已传送到传送点 \"" + resolved + "\"。");
        open_warp(player, page);
    }
}

// ---------------------------------------------------------------------------
// Shared teleport path
// ---------------------------------------------------------------------------

Status MenuController::teleport_to(const PlayerRef &player, const Position &destination,
                                   std::string_view cooldown_key, std::uint32_t cooldown_seconds,
                                   std::uint32_t warmup_seconds, TeleportCause cause,
                                   std::string_view success_en, std::string_view success_zh)
{
    if (!deps_.config.teleport.enabled) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        return Status::failure(StatusCode::not_available, "teleporting is disabled");
    }
    if (!deps_.world.is_online(player.uuid)) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    if (deps_.world.is_dead(player.uuid)) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        return Status::failure(StatusCode::not_available, "the player is dead");
    }
    const std::optional<Position> current = deps_.world.player_position(player.uuid);
    if (!current) {
        deps_.messages.send_error(player.uuid, "common.error.not_available");
        return Status::failure(StatusCode::not_available, "the player position is unavailable");
    }

    Position target = destination;
    target.dimension = normalize_dimension(target.dimension);
    if (!deps_.config.teleport.allow_cross_dimension &&
        target.dimension != normalize_dimension(current->dimension)) {
        deps_.messages.send_error(player.uuid, "teleport.failed",
                                  {{"reason", local_text(locale_of(deps_.messages, deps_.config, player),
                                                         "cross-dimension teleporting is disabled",
                                                         "本服务器禁止跨维度传送")}});
        return Status::failure(StatusCode::not_available, "cross-dimension teleporting is disabled");
    }

    const Outcome<Position> safe = deps_.world.resolve_safe(target);
    if (!safe) {
        deps_.messages.send_error(player.uuid, "teleport.failed",
                                  {{"reason", local_text(locale_of(deps_.messages, deps_.config, player),
                                                         "there is no safe landing position at the destination",
                                                         "目的地没有安全落脚点")}});
        return Status::failure(StatusCode::not_available, "there is no safe landing position");
    }
    Position landing = safe.value;
    landing.dimension = normalize_dimension(landing.dimension);
    landing.rot = target.rot;

    const bool bypass_cooldown = deps_.permissions.has(player.uuid, kPermissionBypassCooldown);
    if (!bypass_cooldown && cooldown_seconds > 0) {
        const std::int64_t remaining = deps_.cooldowns.remaining_ms(player.uuid, cooldown_key);
        if (remaining > 0) {
            deps_.messages.send_error(player.uuid, "common.error.cooldown",
                                      {{"seconds", std::to_string((remaining + 999) / 1000)}});
            return Status::failure(StatusCode::cooldown, std::to_string(remaining));
        }
    }
    const bool bypass_warmup = deps_.permissions.has(player.uuid, kPermissionBypassWarmup);
    const std::uint32_t effective_warmup = bypass_warmup ? 0U : warmup_seconds;
    const Uuid uuid = player.uuid;
    const std::string key(cooldown_key);
    const std::string success_en_copy(success_en);
    const std::string success_zh_copy(success_zh);

    if (effective_warmup > 0) {
        const Status started = deps_.cooldowns.begin_warmup(
            player, *current, effective_warmup,
            [this, uuid, landing, cause, key, cooldown_seconds, bypass_cooldown, success_en_copy,
             success_zh_copy]() {
                const Status teleported = deps_.world.teleport(uuid, landing, cause);
                if (!teleported) {
                    deps_.messages.send_error(uuid, "teleport.failed", {{"reason", teleported.message}});
                    return;
                }
                if (!bypass_cooldown && cooldown_seconds > 0) {
                    deps_.cooldowns.set(uuid, key, cooldown_seconds);
                }
                deps_.messages.send_raw(uuid, prefix_text(deps_.config,
                                                          local_text(deps_.messages.locale_of(uuid),
                                                                     success_en_copy, success_zh_copy)));
            });
        if (!started) {
            deps_.messages.send_error(player.uuid, "teleport.failed", {{"reason", started.message}});
            return started;
        }
        if (!bypass_cooldown && cooldown_seconds > 0) {
            deps_.cooldowns.set(player.uuid, key, cooldown_seconds);
        }
        deps_.messages.send(player.uuid, "teleport.warmup", {{"seconds", std::to_string(effective_warmup)}});
        return Status::success();
    }

    const Status teleported = deps_.world.teleport(player.uuid, landing, cause);
    if (!teleported) {
        deps_.messages.send_error(player.uuid, "teleport.failed", {{"reason", teleported.message}});
        return teleported;
    }
    if (!bypass_cooldown && cooldown_seconds > 0) {
        deps_.cooldowns.set(player.uuid, key, cooldown_seconds);
    }
    deps_.messages.send_raw(player.uuid, prefix_text(deps_.config,
                                                     local_text(locale_of(deps_.messages, deps_.config, player),
                                                                success_en, success_zh)));
    return Status::success();
}

// ---------------------------------------------------------------------------
// Suicide page
// ---------------------------------------------------------------------------

void MenuController::open_suicide_confirm(const PlayerRef &player, int hub_page)
{
    if (!can_use_menu(player)) {
        return;
    }
    cancel_teleport_refresh(player.uuid);
    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    const Timestamp deadline = deps_.clock.now_ms() + static_cast<Timestamp>(kSuicideConfirmSeconds) * 1000;
    suicide_deadlines_[player.uuid] = deadline;
    FormModel form = MenuPages::build_suicide_confirm(deps_.messages, locale);
    const Status status = deps_.forms.open(
        player.uuid, form, [this, player, hub_page, deadline](const FormResponse &response) {
            on_suicide_response(player, hub_page, deadline, response);
        });
    if (!status) {
        suicide_deadlines_.erase(player.uuid);
        deps_.log.warning("menu: could not open the suicide confirmation for " + player.name + ": " +
                          status.message);
    }
}

void MenuController::on_suicide_response(const PlayerRef &player, int hub_page, Timestamp deadline,
                                         const FormResponse &response)
{
    suicide_deadlines_.erase(player.uuid);
    if (!enabled_ || response.closed || !response.values_valid) {
        return;
    }
    if (response.message_button == 1) {
        open_page(player, hub_page);
        return;
    }
    if (response.message_button != 0) {
        return;
    }
    if (deps_.clock.now_ms() > deadline) {
        deps_.messages.send_error(player.uuid, "suicide.expired");
        open_page(player, hub_page);
        return;
    }
    if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.suicide")) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        open_page(player, hub_page);
        return;
    }
    if (!deps_.world.is_online(player.uuid)) {
        return;
    }
    if (deps_.world.kill_player(player.uuid)) {
        deps_.messages.send(player.uuid, "suicide.done");
    }
    else {
        deps_.messages.send_error(player.uuid, "suicide.failed");
    }
}

// ---------------------------------------------------------------------------
// Command-list fallback (used only when a module contributed no entry)
// ---------------------------------------------------------------------------

void MenuController::open_section(const PlayerRef &player, Section section, int hub_page)
{
    if (!can_use_menu(player) || section == Section::unknown) {
        return;
    }
    if (section == Section::suicide) {
        open_suicide_confirm(player, hub_page);
        return;
    }

    const std::string locale = locale_of(deps_.messages, deps_.config, player);
    const std::vector<const CommandSpec *> commands =
        commands_for_section(deps_.permissions, player.uuid, section);
    const std::string title = section_label(deps_.messages, section, locale);

    std::string balance_text;
    if (section == Section::balance) {
        Money balance = 0;
        const Outcome<AccountRecord> account = deps_.accounts.get(player.uuid);
        if (account) {
            balance = account.value.balance;
        }
        const std::string formatted = format_money(balance, deps_.config.economy.currency_name);
        balance_text = deps_.messages.translate("menu.balance.line", {{"balance", formatted}}, locale);
        if (balance_text == "menu.balance.line") {
            balance_text = local_text(locale, "Balance: " + formatted, "余额：" + formatted);
        }
    }

    FormModel form = MenuPages::build_section_page(section, title, commands, deps_.messages, locale, balance_text);
    const Status status = deps_.forms.open(
        player.uuid, form, [this, player, section, hub_page](const FormResponse &response) {
            on_section_response(player, section, hub_page, response);
        });
    if (!status) {
        deps_.log.warning("menu: could not open the " + std::string(section_id(section)) + " page for " +
                          player.name + ": " + status.message);
    }
}

void MenuController::on_section_response(const PlayerRef &player, Section section, int hub_page,
                                         const FormResponse &response)
{
    if (!enabled_ || response.closed || !response.values_valid) {
        return;
    }
    if (response.action == kActionBack || response.action == kActionReturnHub) {
        open_page(player, hub_page);
        return;
    }
    if (starts_with(response.action, kActionHintPrefix)) {
        const std::string_view rest = std::string_view(response.action).substr(kActionHintPrefix.size());
        const std::size_t colon = rest.find(':');
        if (colon == std::string_view::npos) {
            return;
        }
        const std::string_view category = rest.substr(0, colon);
        if (category != section_id(section)) {
            deps_.log.debug("menu: hint for the wrong section ignored");
            return;
        }
        send_usage_hint(player, section, rest.substr(colon + 1));
        open_section(player, section, hub_page);
    }
}

void MenuController::send_usage_hint(const PlayerRef &player, Section section, std::string_view command_name)
{
    const CommandSpec *spec = find_command(command_name);
    if (spec == nullptr || spec->module == ModuleId::core) {
        return;
    }
    if (!spec->permission.empty() && !deps_.permissions.has(player.uuid, spec->permission)) {
        deps_.messages.send_error(player.uuid, "common.error.no_permission");
        return;
    }
    const bool in_section = (section == Section::teleport && spec->module == ModuleId::teleport) ||
                            (section == Section::home && spec->module == ModuleId::home &&
                             (spec->name == "sethome" || spec->name == "home" || spec->name == "delhome" ||
                              spec->name == "homes")) ||
                            (section == Section::warp && spec->module == ModuleId::home &&
                             (spec->name == "setwarp" || spec->name == "warp" || spec->name == "delwarp" ||
                              spec->name == "warps")) ||
                            (section == Section::shop && spec->module == ModuleId::shop) ||
                            (section == Section::balance && spec->module == ModuleId::economy);
    if (!in_section) {
        return;
    }
    deps_.messages.send(player.uuid, "common.error.usage", {{"usage", std::string(spec->usage)}});
}

// ---------------------------------------------------------------------------
// Clock item, quit/death cleanup and /menu
// ---------------------------------------------------------------------------

void MenuController::handle_interact(const InteractEvent &event)
{
    if (!enabled_ || !deps_.config.menu.enabled || !deps_.config.menu.clock_enabled) {
        return;
    }
    if (!is_right_click(event.action) || !event.has_item) {
        return;
    }
    if (!same_item(event.item_type, deps_.config.menu.clock_item)) {
        return;
    }
    if (!deps_.tasks.is_primary_thread()) {
        deps_.log.warning("menu: clock interaction arrived off the primary thread and was ignored");
        return;
    }
    const Uuid &uuid = event.player.uuid;
    if (uuid.empty() || !deps_.permissions.has(uuid, kPermissionClockMenu)) {
        return;
    }
    if (!deps_.world.is_online(uuid) || deps_.world.is_dead(uuid)) {
        return;
    }
    const std::int64_t now = deps_.clock.steady_ms();
    const std::uint32_t debounce = deps_.config.menu.debounce_ms;
    if (debounce > 0) {
        const auto it = last_clock_ms_.find(uuid);
        if (it != last_clock_ms_.end() && now >= it->second &&
            now - it->second < static_cast<std::int64_t>(debounce)) {
            return;
        }
        last_clock_ms_[uuid] = now;
    }
    // Opening a form never mutates the inventory: the clock is not consumed.
    open_main(event.player);
}

void MenuController::handle_quit(const QuitEvent &event)
{
    cancel_teleport_refresh(event.player.uuid);
    last_clock_ms_.erase(event.player.uuid);
    hub_page_.erase(event.player.uuid);
    suicide_deadlines_.erase(event.player.uuid);
    teleport_sessions_.erase(event.player.uuid);
}

void MenuController::handle_death(const DeathEvent &event)
{
    cancel_teleport_refresh(event.player.uuid);
    suicide_deadlines_.erase(event.player.uuid);
    teleport_sessions_.erase(event.player.uuid);
}

bool MenuController::handle_menu_command(CommandInvocation &invocation)
{
    if (!enabled_) {
        return true;
    }
    const std::string locale =
        deps_.messages.locale_of(invocation.sender.is_player() ? invocation.sender.uuid() : Uuid{});
    if (!invocation.sender.is_player()) {
        invocation.sender.send_error(deps_.messages.translate("common.error.player_only", {}, locale));
        return true;
    }
    PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    if (!deps_.permissions.has(player.uuid, kPermissionCommandMenu)) {
        invocation.sender.send_error(deps_.messages.translate("common.error.no_permission", {}, locale));
        return true;
    }
    if (!can_use_menu(player)) {
        return true;
    }
    open_page(player, 1);
    return true;
}

}  // namespace edi::menu
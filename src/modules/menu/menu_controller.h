// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Menu controller: owns the hub navigation, the clock-item interaction and the
// native GUI pages for teleport, homes, warps and suicide. Shop and balance are
// provided by their feature modules through IMenuEntryRegistry; every
// module-provided ActionForm gets a persistent "main menu" affordance for its
// first page via HubBackForms.
//
// The menu pages are rebuilt from ModuleContext repositories on every open and
// every page turn: no player names, coordinates or permission results are
// cached inside a form model. No inventory API is touched here.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "edi/core/command.h"
#include "edi/core/event.h"
#include "edi/core/form.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

#include "menu_common.h"

namespace edi::menu {

class MenuController {
public:
    explicit MenuController(MenuDeps deps);
    MenuController(const MenuController &) = delete;
    MenuController &operator=(const MenuController &) = delete;
    ~MenuController();

    /// Stop serving requests: clears per-player navigation state. Form
    /// callbacks that were already queued become no-ops.
    void shutdown();
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }

    // IMenuService surface.
    void open_main(const PlayerRef &player);
    void open_page(const PlayerRef &player, int page);

    // Registered handlers (called by MenuModule on the primary thread).
    void handle_interact(const InteractEvent &event);
    void handle_quit(const QuitEvent &event);
    void handle_death(const DeathEvent &event);
    bool handle_menu_command(CommandInvocation &invocation);

private:
    struct HubSnapshot {
        std::vector<HubItem> items;
        std::vector<MenuEntry> registered;
        int page_size{kMenuPageSize};
    };

    struct TeleportSession {
        FormSubmitHandler handler{};
    };

    [[nodiscard]] HubSnapshot collect_items(const PlayerRef &player, std::string_view locale);
    [[nodiscard]] int current_page(const Uuid &uuid) const;
    [[nodiscard]] bool can_use_menu(const PlayerRef &player) const;

    // --- hub ---------------------------------------------------------------
    void on_hub_response(const PlayerRef &player, const FormResponse &response);
    void open_entry(const PlayerRef &player, int hub_page, std::string_view entry_id);

    // --- native pages ------------------------------------------------------
    void open_teleport(const PlayerRef &player, int page);
    void open_home(const PlayerRef &player, int page);
    void open_warp(const PlayerRef &player, int page);
    void open_suicide_confirm(const PlayerRef &player, int hub_page);

    void on_teleport_response(const PlayerRef &player, int page, const FormResponse &response);
    void on_home_response(const PlayerRef &player, int page, const FormResponse &response);
    void on_warp_response(const PlayerRef &player, int page, const FormResponse &response);
    void on_set_home_response(const PlayerRef &player, int page, const FormResponse &response);
    void on_delete_home_response(const PlayerRef &player, int page, std::string home_name,
                                 const FormResponse &response);
    void on_suicide_response(const PlayerRef &player, int hub_page, Timestamp deadline,
                             const FormResponse &response);

    void open_set_home_modal(const PlayerRef &player, int page);
    void open_delete_home_confirm(const PlayerRef &player, int page, const std::string &home_name);

    /// Live refresh of the teleport page while pending requests exist: the
    /// teleport module's own timer is suppressed by the capture, so the menu
    /// re-captures the pending block every few seconds until it is empty.
    void cancel_teleport_refresh(const Uuid &uuid);

    // --- actions -----------------------------------------------------------
    void act_back(const PlayerRef &player, int page);
    void act_spawn(const PlayerRef &player, int page);
    void forward_teleport_action(const PlayerRef &player, int page, std::string_view action);
    [[nodiscard]] bool capture_pending(const PlayerRef &player, std::vector<FormControl> &pending,
                                       FormSubmitHandler &handler);

    [[nodiscard]] std::vector<PlayerRef> other_online_players(const PlayerRef &player) const;
    [[nodiscard]] std::vector<WarpRecord> visible_warps(const Uuid &uuid);

    [[nodiscard]] Status teleport_to(const PlayerRef &player, const Position &destination,
                                     std::string_view cooldown_key, std::uint32_t cooldown_seconds,
                                     std::uint32_t warmup_seconds, TeleportCause cause,
                                     std::string_view success_en, std::string_view success_zh);
    [[nodiscard]] Status set_home(const PlayerRef &player, std::string_view name, const Position &position);
    [[nodiscard]] Status delete_home(const Uuid &uuid, std::string_view name);
    [[nodiscard]] int max_homes(const Uuid &uuid) const;

    // --- legacy fallback pages --------------------------------------------
    void open_section(const PlayerRef &player, Section section, int hub_page);
    void on_section_response(const PlayerRef &player, Section section, int hub_page, const FormResponse &response);
    void send_usage_hint(const PlayerRef &player, Section section, std::string_view command_name);

    MenuDeps deps_;
    bool enabled_{true};
    std::unordered_map<Uuid, std::int64_t> last_clock_ms_;
    std::unordered_map<Uuid, int> hub_page_;
    std::unordered_map<Uuid, Timestamp> suicide_deadlines_;
    std::unordered_map<Uuid, TeleportSession> teleport_sessions_;
    std::unordered_map<Uuid, TaskToken> teleport_refresh_tokens_;
    std::unordered_map<Uuid, std::uint64_t> teleport_refresh_generations_;
};

}  // namespace edi::menu
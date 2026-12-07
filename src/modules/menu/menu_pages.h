// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// FormModel builders for the hub and the menu-owned fallback pages. Pure
// functions over plain data so they can be unit tested without a server.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "edi/core/command.h"
#include "edi/core/database.h"
#include "edi/core/form.h"
#include "edi/core/messaging.h"
#include "edi/core/types.h"

#include "menu_common.h"

namespace edi::menu {

/// One rendered page of the hub: a slice of items plus pager metadata.
struct HubPageSpec {
    std::vector<HubItem> items;  // already sliced to this page
    int page{1};
    int page_size{kMenuPageSize};
    int total{0};
};

/// The teleport page: pending tpa requests captured from the teleport module
/// (already permission-filtered and localized) plus the menu-owned online
/// player pager.
struct TeleportPageView {
    std::vector<FormControl> pending;  // page 1 only; empty when capture failed
    bool pending_captured{false};
    std::vector<std::string> players;  // player names on this page
    int page{1};
    int page_size{kMenuPageSize};
    int player_total{0};
    bool can_back{false};
    bool can_spawn{false};
};

struct HomePageView {
    std::vector<HomeRecord> homes;  // slice
    int page{1};
    int page_size{kMenuPageSize};
    int total{0};
    bool can_set{false};
    bool can_delete{false};
};

struct WarpPageView {
    std::vector<WarpRecord> warps;  // slice
    int page{1};
    int page_size{kMenuPageSize};
    int total{0};
};

/// The action ids the menu module routes back to itself.
inline constexpr std::string_view kActionOpenPrefix = "open:";
inline constexpr std::string_view kActionHintPrefix = "hint:";
inline constexpr std::string_view kActionReturnHub = "menu:hub";
inline constexpr std::string_view kActionHomePrefix = "home:";
inline constexpr std::string_view kActionHomeDeletePrefix = "delhome:";
inline constexpr std::string_view kActionWarpPrefix = "warp:";
inline constexpr std::string_view kActionSetHome = "sethome";
inline constexpr std::string_view kActionTeleportBack = "tpback";
inline constexpr std::string_view kActionTeleportSpawn = "tpspawn";
inline constexpr std::string_view kActionTpaPrefix = "tpa:";
inline constexpr std::string_view kActionTpAcceptPrefix = "tpaccept:";
inline constexpr std::string_view kActionTpDenyPrefix = "tpdeny:";

class MenuPages {
public:
    /// Main hub (ActionForm): one button per item, pager and close buttons.
    [[nodiscard]] static FormModel build_hub(const HubPageSpec &spec, IMessageService &messages,
                                             std::string_view locale);

    /// Fallback page for one built-in section (ActionForm): one button per
    /// permitted command ("hint:<section>:<command>") and a back button.
    /// When `balance` is set the page starts with a balance label.
    [[nodiscard]] static FormModel build_section_page(Section section, const std::string &title,
                                                      const std::vector<const CommandSpec *> &commands,
                                                      IMessageService &messages, std::string_view locale,
                                                      const std::string &balance_text = {});

    /// Suicide confirmation (MessageForm): button 0 confirms, button 1 cancels.
    [[nodiscard]] static FormModel build_suicide_confirm(IMessageService &messages, std::string_view locale);

    /// Native teleport page (ActionForm) with pending requests, online players,
    /// pager, back/spawn, hub and close buttons.
    [[nodiscard]] static FormModel build_teleport_page(const TeleportPageView &view, IMessageService &messages,
                                                       std::string_view locale);

    /// Native home page (ActionForm): teleport/delete per home, set-home entry,
    /// pager, hub and close buttons.
    [[nodiscard]] static FormModel build_home_page(const HomePageView &view, IMessageService &messages,
                                                   std::string_view locale);

    /// Native warp page (ActionForm): permission-filtered warps with teleport
    /// buttons, pager, hub and close buttons.
    [[nodiscard]] static FormModel build_warp_page(const WarpPageView &view, IMessageService &messages,
                                                   std::string_view locale);

    /// Set-home input (ModalForm). Submission values[0] holds the name.
    [[nodiscard]] static FormModel build_set_home_modal(IMessageService &messages, std::string_view locale);

    /// Delete-home confirmation (MessageForm): button 0 deletes, button 1 backs out.
    [[nodiscard]] static FormModel build_delete_home_confirm(std::string_view home_name,
                                                             IMessageService &messages, std::string_view locale);
};

}  // namespace edi::menu
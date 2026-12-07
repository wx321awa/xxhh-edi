// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// /suicide module contract. 0.11.13 exposes no suicide API, so the module asks
// the core world adapter to set the player's health to zero after an explicit
// confirmation form. The pending confirmation lives in memory for
// kSuicideConfirmSeconds.
// Header-only.

#pragma once

#include "edi/core/types.h"

namespace edi {

class ISuicideService {
public:
    virtual ~ISuicideService() = default;

    /// /suicide: open the confirmation form (or refresh the pending timer).
    virtual Status request(const PlayerRef &player) = 0;

    /// Confirmation submitted: if still pending, kill the player.
    virtual Status confirm(const PlayerRef &player) = 0;

    /// Form closed or denied: drop the pending confirmation.
    virtual void cancel(const Uuid &player_uuid) = 0;

    [[nodiscard]] virtual bool is_pending(const Uuid &player_uuid) = 0;

    /// Form page with the confirm/deny buttons (used by the menu entry).
    virtual void open_confirm_menu(const PlayerRef &player) = 0;
};

}  // namespace edi
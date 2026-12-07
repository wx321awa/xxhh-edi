// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Menu module contract: the clock item and /menu /xedi entry point. The menu
// renders the hub form, paginates entries and routes button actions.
// Header-only.

#pragma once

#include "edi/core/types.h"

namespace edi {

class IMenuService {
public:
    virtual ~IMenuService() = default;

    /// Open the hub form at the configured page size. Re-checks
    /// xxhh_edi.command.menu on every call.
    virtual void open_main(const PlayerRef &player) = 0;

    /// Open a specific page of the hub (1-based).
    virtual void open_page(const PlayerRef &player, int page) = 0;
};

}  // namespace edi
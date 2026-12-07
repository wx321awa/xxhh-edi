// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// /suicide service. Endstone 0.11.13 exposes no suicide API, so the player must
// confirm through a MessageForm (button 1 = die, button 2 = cancel) inside
// kSuicideConfirmSeconds; confirmation calls IWorldAccess::kill_player()
// (setHealth(0)), the core PlayerDeathEvent handler persists the deaths row and
// the /back death position, and this service appends an audit_log entry so the
// explicit command remains traceable even if the damage source is rewritten.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/config.h"
#include "edi/core/database.h"
#include "edi/core/form.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

#include "edi/modules/suicide/suicide_service.h"

namespace edi::suicide {

struct SuicideDeps {
    const Config &config;
    ILogger &log;
    IClock &clock;
    IMessageService &messages;
    IFormService &forms;
    IWorldAccess &world;
    IPermissionService &permissions;
    ITaskScheduler &tasks;
    IAuditLog &audit;
};

class SuicideService final : public ISuicideService {
public:
    explicit SuicideService(SuicideDeps deps);
    ~SuicideService() override;

    Status request(const PlayerRef &player) override;
    Status confirm(const PlayerRef &player) override;
    void cancel(const Uuid &player_uuid) override;
    [[nodiscard]] bool is_pending(const Uuid &player_uuid) override;
    void open_confirm_menu(const PlayerRef &player) override;

    /// Menu-aware variant: the clock menu passes its decorated form service.
    void open_confirm_menu(const PlayerRef &player, IFormService &forms);

    /// Cancel every pending confirmation and timer (module shutdown).
    void clear();

private:
    struct Pending {
        Timestamp deadline{0};
        TaskToken timer{0};
    };

    Status request_with(const PlayerRef &player, IFormService &forms);
    void open_form(const PlayerRef &player, IFormService &forms);
    void cancel_timer(const Uuid &player_uuid);
    [[nodiscard]] std::string locale_of(const Uuid &player_uuid) const;
    void send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {});
    void send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {});
    void send_local(const Uuid &player_uuid, std::string_view en, std::string_view zh);

    SuicideDeps deps_;
    std::unordered_map<Uuid, Pending> pending_;
};

}  // namespace edi::suicide
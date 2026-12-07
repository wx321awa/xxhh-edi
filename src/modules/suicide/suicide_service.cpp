// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "suicide_service_impl.h"

#include <string>
#include <utility>

#include "modules/teleport/teleport_common.h"

namespace edi::suicide {
namespace {

constexpr std::string_view kActionConfirm = "confirm";
constexpr std::string_view kActionCancel = "cancel";

}  // namespace

SuicideService::SuicideService(SuicideDeps deps) : deps_(deps) {}

SuicideService::~SuicideService() = default;

std::string SuicideService::locale_of(const Uuid &player_uuid) const
{
    if (player_uuid.empty()) {
        return deps_.config.messages.default_locale;
    }
    return deps_.messages.locale_of(player_uuid);
}

void SuicideService::send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    deps_.messages.send(player_uuid, key, placeholders);
}

void SuicideService::send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    deps_.messages.send_error(player_uuid, key, placeholders);
}

void SuicideService::send_local(const Uuid &player_uuid, std::string_view en, std::string_view zh)
{
    deps_.messages.send_raw(player_uuid,
                            teleport::prefix_text(deps_.config, teleport::local_text(locale_of(player_uuid), en, zh)));
}

void SuicideService::cancel_timer(const Uuid &player_uuid)
{
    const auto it = pending_.find(player_uuid);
    if (it == pending_.end() || it->second.timer == 0) {
        return;
    }
    deps_.tasks.cancel(it->second.timer);
    it->second.timer = 0;
}

void SuicideService::open_form(const PlayerRef &player, IFormService &forms)
{
    const std::string locale = locale_of(player.uuid);
    FormModel form;
    form.kind = FormKind::message;
    form.title = teleport::key_or(deps_.messages, "suicide.confirm.title", locale,
                                  "Are you sure you want to die? This cannot be undone.",
                                  "确定要自杀吗？此操作无法撤销。");
    form.content = teleport::local_text(locale, "Confirm within " + std::to_string(kSuicideConfirmSeconds) +
                                                    " seconds.",
                                        "请在 " + std::to_string(kSuicideConfirmSeconds) + " 秒内确认。");
    form.controls.emplace_back(FormButton{teleport::key_or(deps_.messages, "suicide.confirm.button", locale, "Die",
                                                           "自杀"),
                                          "", std::string(kActionConfirm), true});
    form.controls.emplace_back(FormButton{teleport::key_or(deps_.messages, "suicide.cancel.button", locale, "Cancel",
                                                           "取消"),
                                          "", std::string(kActionCancel), true});
    const PlayerRef player_copy = player;
    const Status opened = forms.open(player.uuid, form, [this, player_copy](const FormResponse &response) {
        if (response.closed) {
            cancel(player_copy.uuid);
            return;
        }
        if (response.message_button == 0) {
            const Status status = confirm(player_copy);
            if (!status) {
                if (status.message == "expired") {
                    send_error(player_copy.uuid, "suicide.expired");
                }
                else if (status.code == StatusCode::permission_denied) {
                    send_error(player_copy.uuid, "common.error.no_permission");
                }
                else {
                    send_error(player_copy.uuid, "suicide.failed", {{"reason", status.message}});
                }
            }
            return;
        }
        cancel(player_copy.uuid);
    });
    if (!opened) {
        deps_.log.warning("suicide: cannot open the confirmation form: " + opened.message);
    }
}

Status SuicideService::request_with(const PlayerRef &player, IFormService &forms)
{
    if (!deps_.config.modules.suicide) {
        return Status::failure(StatusCode::not_available, "the suicide module is disabled");
    }
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    if (!deps_.world.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    if (deps_.world.is_dead(player.uuid)) {
        return Status::failure(StatusCode::not_available, "the player is already dead");
    }

    const Timestamp now = deps_.clock.now_ms();
    const auto existing = pending_.find(player.uuid);
    if (existing != pending_.end()) {
        if (now < existing->second.deadline) {
            cancel_timer(player.uuid);
            existing->second.deadline = now + static_cast<Timestamp>(kSuicideConfirmSeconds) * 1000;
            const Uuid uuid = player.uuid;
            const TaskToken token = deps_.tasks.run_later(
                static_cast<std::uint32_t>(kSuicideConfirmSeconds) * 1000U, [this, uuid]() {
                    const auto it = pending_.find(uuid);
                    if (it == pending_.end()) {
                        return;
                    }
                    if (deps_.clock.now_ms() < it->second.deadline) {
                        return;  // refreshed after this timer was queued
                    }
                    pending_.erase(it);
                    deps_.forms.close(uuid);
                    send_error(uuid, "suicide.expired");
                });
            existing->second.timer = token;
            return Status::success();  // refresh only: never stack a second form
        }
        pending_.erase(existing);
    }

    Pending pending;
    pending.deadline = now + static_cast<Timestamp>(kSuicideConfirmSeconds) * 1000;
    const Uuid uuid = player.uuid;
    pending.timer = deps_.tasks.run_later(static_cast<std::uint32_t>(kSuicideConfirmSeconds) * 1000U,
                                          [this, uuid]() {
                                              const auto it = pending_.find(uuid);
                                              if (it == pending_.end()) {
                                                  return;
                                              }
                                              if (deps_.clock.now_ms() < it->second.deadline) {
                                                  return;
                                              }
                                              pending_.erase(it);
                                              deps_.forms.close(uuid);
                                              send_error(uuid, "suicide.expired");
                                          });
    pending_.emplace(player.uuid, pending);
    open_form(player, forms);
    return Status::success();
}

Status SuicideService::request(const PlayerRef &player)
{
    return request_with(player, deps_.forms);
}

Status SuicideService::confirm(const PlayerRef &player)
{
    const auto it = pending_.find(player.uuid);
    if (it == pending_.end()) {
        return Status::failure(StatusCode::not_found, "there is no pending confirmation");
    }
    if (deps_.clock.now_ms() >= it->second.deadline) {
        cancel_timer(player.uuid);
        pending_.erase(it);
        return Status::failure(StatusCode::not_found, "expired");
    }
    if (!deps_.world.is_online(player.uuid)) {
        cancel_timer(player.uuid);
        pending_.erase(it);
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    if (deps_.world.is_dead(player.uuid)) {
        cancel_timer(player.uuid);
        pending_.erase(it);
        return Status::failure(StatusCode::not_available, "the player is already dead");
    }
    if (!deps_.permissions.has(player.uuid, "xxhh_edi.command.suicide")) {
        cancel_timer(player.uuid);
        pending_.erase(it);
        return Status::failure(StatusCode::permission_denied, "no permission");
    }

    cancel_timer(player.uuid);
    pending_.erase(it);

    const std::optional<Position> position = deps_.world.player_position(player.uuid);
    if (!deps_.world.kill_player(player.uuid)) {
        return Status::failure(StatusCode::not_available, "the server could not apply the death");
    }

    // The core PlayerDeathEvent handler writes the deaths row and the /back
    // position. This audit line is the explicit "/suicide was confirmed" trail.
    std::string detail = "confirmed";
    if (position) {
        detail += " at " + teleport::format_position(*position);
    }
    const Status audited = deps_.audit.append(player.name, "suicide", player.name, detail, deps_.clock.now_ms());
    if (!audited) {
        deps_.log.warning("suicide: cannot append the audit entry: " + audited.message);
    }
    send(player.uuid, "suicide.done");
    return Status::success();
}

void SuicideService::cancel(const Uuid &player_uuid)
{
    cancel_timer(player_uuid);
    pending_.erase(player_uuid);
}

bool SuicideService::is_pending(const Uuid &player_uuid)
{
    const auto it = pending_.find(player_uuid);
    if (it == pending_.end()) {
        return false;
    }
    if (deps_.clock.now_ms() >= it->second.deadline) {
        cancel_timer(player_uuid);
        pending_.erase(it);
        return false;
    }
    return true;
}

void SuicideService::open_confirm_menu(const PlayerRef &player)
{
    (void)request(player);
}

void SuicideService::open_confirm_menu(const PlayerRef &player, IFormService &forms)
{
    const Status status = request_with(player, forms);
    if (!status) {
        if (status.code == StatusCode::not_available) {
            send_error(player.uuid, "common.error.not_available");
        }
        else {
            deps_.log.debug("suicide: menu request rejected: " + status.message);
        }
    }
}

void SuicideService::clear()
{
    for (auto &entry : pending_) {
        if (entry.second.timer != 0) {
            deps_.tasks.cancel(entry.second.timer);
        }
    }
    pending_.clear();
}

}  // namespace edi::suicide
// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "adapters.h"

#include <utility>

#include "edi/core/internal/util.h"

#include "endstone/form/action_form.h"
#include "endstone/form/message_form.h"
#include "endstone/form/modal_form.h"

namespace edi {
namespace {

[[nodiscard]] std::string title_or_fallback(const FormModel &form)
{
    return form.title.empty() ? std::string(kPluginName) : form.title;
}

}  // namespace

Status EndstoneFormService::open(const Uuid &player_uuid, const FormModel &form, FormSubmitHandler on_submit)
{
    if (closing_) {
        return Status::failure(StatusCode::not_available, "plugin is shutting down");
    }
    endstone::UUID id{};
    if (!to_endstone_uuid(player_uuid, id)) {
        return Status::failure(StatusCode::invalid_argument, "invalid player uuid");
    }
    endstone::Player *player = server_.getPlayer(id);
    if (!player) {
        return Status::failure(StatusCode::not_found, "player is not online");
    }
    if (!on_submit) {
        return Status::failure(StatusCode::invalid_argument, "form handler must not be empty");
    }

    // Replace any previous form: drop its session before closing so the close
    // callback of the old form cannot reach a new session.
    const auto previous = sessions_.find(std::string(player_uuid));
    if (previous != sessions_.end()) {
        sessions_.erase(previous);
        player->closeForm();
    }
    if (form.controls.empty() && form.kind != FormKind::message) {
        return Status::failure(StatusCode::invalid_argument, "form has no controls");
    }

    const std::uint64_t request_id = ++next_request_id_;
    Session session;
    session.request_id = request_id;
    session.uuid = player_uuid;
    session.model = form;
    session.handler = std::move(on_submit);
    session.expires_at = clock_.now_ms() + static_cast<Timestamp>(kFormSessionTtlSeconds) * 1000;

    const std::string key(player_uuid);
    const std::string uuid_copy(player_uuid);
    if (form.kind == FormKind::action) {
        endstone::ActionForm action_form;
        action_form.setTitle(title_or_fallback(form));
        if (!form.content.empty()) {
            action_form.setContent(form.content);
        }
        for (const FormControl &control : form.controls) {
            if (const auto *button = std::get_if<FormButton>(&control)) {
                session.button_actions.push_back(button->action);
                session.button_enabled.push_back(button->enabled);
                action_form.addButton(button->text, button->icon.empty() ? std::nullopt
                                                                         : std::optional<std::string>(button->icon));
            }
            else if (const auto *label = std::get_if<FormLabel>(&control)) {
                action_form.addLabel(label->text);
            }
            else if (const auto *header = std::get_if<FormHeader>(&control)) {
                action_form.addHeader(header->text);
            }
            else if (std::holds_alternative<FormDivider>(control)) {
                action_form.addDivider();
            }
            else {
                return Status::failure(StatusCode::invalid_argument, "action form contains a modal-only control");
            }
        }
        action_form.setOnSubmit([this, uuid_copy, request_id](endstone::Player *, int selection) {
            handle_submit(uuid_copy, request_id, selection);
        });
        action_form.setOnClose([this, uuid_copy, request_id](endstone::Player *) {
            handle_close(uuid_copy, request_id);
        });
        sessions_[key] = std::move(session);
        try {
            player->sendForm(std::move(action_form));
        }
        catch (const std::exception &e) {
            sessions_.erase(key);
            return Status::failure(StatusCode::internal_error, std::string("sendForm failed: ") + e.what());
        }
        return Status::success();
    }

    if (form.kind == FormKind::message) {
        if (form.controls.size() < 2) {
            return Status::failure(StatusCode::invalid_argument, "message form requires two controls");
        }
        const auto *first = std::get_if<FormButton>(&form.controls[0]);
        const auto *second = std::get_if<FormButton>(&form.controls[1]);
        if (!first || !second) {
            return Status::failure(StatusCode::invalid_argument, "message form controls must be buttons");
        }
        endstone::MessageForm message_form;
        message_form.setTitle(title_or_fallback(form));
        message_form.setContent(form.content);
        message_form.setButton1(first->text);
        message_form.setButton2(second->text);
        message_form.setOnSubmit([this, uuid_copy, request_id](endstone::Player *, int button) {
            handle_submit(uuid_copy, request_id, button);
        });
        message_form.setOnClose([this, uuid_copy, request_id](endstone::Player *) {
            handle_close(uuid_copy, request_id);
        });
        sessions_[key] = std::move(session);
        try {
            player->sendForm(std::move(message_form));
        }
        catch (const std::exception &e) {
            sessions_.erase(key);
            return Status::failure(StatusCode::internal_error, std::string("sendForm failed: ") + e.what());
        }
        return Status::success();
    }

    endstone::ModalForm modal_form;
    modal_form.setTitle(title_or_fallback(form));
    if (!form.submit_text.empty()) {
        modal_form.setSubmitButton(std::optional<endstone::Message>(endstone::Message(std::string(form.submit_text))));
    }
    if (!form.icon.empty()) {
        modal_form.setIcon(std::optional<std::string>(form.icon));
    }
    for (const FormControl &control : form.controls) {
        if (const auto *label = std::get_if<FormLabel>(&control)) {
            modal_form.addControl(endstone::Label(label->text));
        }
        else if (const auto *header = std::get_if<FormHeader>(&control)) {
            modal_form.addControl(endstone::Header(header->text));
        }
        else if (std::holds_alternative<FormDivider>(control)) {
            modal_form.addControl(endstone::Divider());
        }
        else if (const auto *dropdown = std::get_if<FormDropdown>(&control)) {
            modal_form.addControl(endstone::Dropdown(dropdown->label, dropdown->options, dropdown->default_index));
        }
        else if (const auto *input = std::get_if<FormInput>(&control)) {
            modal_form.addControl(endstone::TextInput(input->label, input->placeholder, input->default_value));
        }
        else if (const auto *toggle = std::get_if<FormToggle>(&control)) {
            modal_form.addControl(endstone::Toggle(toggle->label, toggle->default_value));
        }
        else if (const auto *slider = std::get_if<FormSlider>(&control)) {
            modal_form.addControl(
                endstone::Slider(slider->label, slider->min, slider->max, slider->step, slider->default_value));
        }
        else if (const auto *step = std::get_if<FormStepSlider>(&control)) {
            modal_form.addControl(endstone::StepSlider(step->label, step->options, step->default_index));
        }
        else {
            return Status::failure(StatusCode::invalid_argument, "modal form contains a button control");
        }
    }
    modal_form.setOnSubmit([this, uuid_copy, request_id](endstone::Player *, std::string json) {
        handle_modal_submit(uuid_copy, request_id, json);
    });
    modal_form.setOnClose([this, uuid_copy, request_id](endstone::Player *) {
        handle_close(uuid_copy, request_id);
    });
    sessions_[key] = std::move(session);
    try {
        player->sendForm(std::move(modal_form));
    }
    catch (const std::exception &e) {
        sessions_.erase(key);
        return Status::failure(StatusCode::internal_error, std::string("sendForm failed: ") + e.what());
    }
    return Status::success();
}

void EndstoneFormService::close(const Uuid &player_uuid)
{
    const std::string key(player_uuid);
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return;
    }
    sessions_.erase(it);
    endstone::UUID id{};
    if (to_endstone_uuid(player_uuid, id)) {
        if (endstone::Player *player = server_.getPlayer(id)) {
            player->closeForm();
        }
    }
}

void EndstoneFormService::forget(const Uuid &player_uuid)
{
    sessions_.erase(std::string(player_uuid));
}

void EndstoneFormService::forget_all()
{
    // Snapshot and clear first: closeForm synchronously runs the OnClose
    // adapter, which erases the session (and a closed branch may try to open a
    // new one). Iterating sessions_ while that happens invalidates the map and
    // can resurrect a handler after the owning module was destroyed.
    closing_ = true;
    std::vector<Uuid> players;
    players.reserve(sessions_.size());
    for (const auto &entry : sessions_) {
        players.push_back(entry.second.uuid);
    }
    sessions_.clear();
    for (const Uuid &uuid : players) {
        endstone::UUID id{};
        if (!to_endstone_uuid(uuid, id)) {
            continue;
        }
        if (endstone::Player *player = server_.getPlayer(id)) {
            player->closeForm();
        }
    }
}

void EndstoneFormService::handle_submit(const Uuid &uuid, std::uint64_t request_id, int selection)
{
    const std::string key(uuid);
    const auto it = sessions_.find(key);
    if (it == sessions_.end() || it->second.request_id != request_id) {
        return;
    }
    if (clock_.now_ms() > it->second.expires_at) {
        sessions_.erase(it);
        log_.debug("discarding an expired form submission from " + key);
        return;
    }
    Session session = std::move(it->second);
    sessions_.erase(it);

    FormResponse response;
    response.request_id = request_id;
    response.player_uuid = uuid;
    if (session.model.kind == FormKind::message) {
        response.message_button = selection;
        if (selection < 0 || selection > 1) {
            response.values_valid = false;
        }
    }
    else {
        response.button_index = selection;
        if (selection < 0 || static_cast<std::size_t>(selection) >= session.button_actions.size()) {
            response.values_valid = false;
        }
        else {
            response.action = session.button_actions[static_cast<std::size_t>(selection)];
            if (!session.button_enabled[static_cast<std::size_t>(selection)]) {
                response.values_valid = false;
            }
        }
    }
    if (session.handler) {
        try {
            session.handler(response);
        }
        catch (const std::exception &e) {
            log_.error("form submit handler threw: " + std::string(e.what()));
        }
        catch (...) {
            log_.error("form submit handler threw an unknown exception");
        }
    }
}

void EndstoneFormService::handle_modal_submit(const Uuid &uuid, std::uint64_t request_id, const std::string &json_array)
{
    const std::string key(uuid);
    const auto it = sessions_.find(key);
    if (it == sessions_.end() || it->second.request_id != request_id) {
        return;
    }
    if (clock_.now_ms() > it->second.expires_at) {
        sessions_.erase(it);
        log_.debug("discarding an expired modal submission from " + key);
        return;
    }
    Session session = std::move(it->second);
    sessions_.erase(it);

    FormResponse response;
    response.request_id = request_id;
    response.player_uuid = uuid;
    response.values_valid = parse_scalar_json_array(json_array, response.values);
    if (session.handler) {
        try {
            session.handler(response);
        }
        catch (const std::exception &e) {
            log_.error("modal submit handler threw: " + std::string(e.what()));
        }
        catch (...) {
            log_.error("modal submit handler threw an unknown exception");
        }
    }
}

void EndstoneFormService::handle_close(const Uuid &uuid, std::uint64_t request_id)
{
    const std::string key(uuid);
    const auto it = sessions_.find(key);
    if (it == sessions_.end() || it->second.request_id != request_id) {
        return;
    }
    Session session = std::move(it->second);
    sessions_.erase(it);

    FormResponse response;
    response.request_id = request_id;
    response.player_uuid = uuid;
    response.closed = true;
    if (session.handler) {
        try {
            session.handler(response);
        }
        catch (const std::exception &e) {
            log_.error("form close handler threw: " + std::string(e.what()));
        }
        catch (...) {
            log_.error("form close handler threw an unknown exception");
        }
    }
}

std::vector<std::string> EndstoneFormService::parse_modal_values(std::string_view json_array, bool &valid) const
{
    std::vector<std::string> values;
    valid = parse_scalar_json_array(json_array, values);
    return values;
}

}  // namespace edi
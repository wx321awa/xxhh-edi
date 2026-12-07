// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Form contract. Modules build a FormModel; the core module renders it through
// an Endstone ActionForm / ModalForm / MessageForm, stores the session and maps
// the client response back to FormResponse.
//
// Endstone 0.11.13 response shapes (verified in src/endstone/core/player.cpp):
//   ActionForm  -> on_submit(Player*, int selection), selection indexes buttons only
//   MessageForm -> on_submit(Player*, int button), 0 = button1, 1 = button2
//   ModalForm   -> on_submit(Player*, std::string json_array), scalars in control order
// The core adapter normalizes all three into FormResponse.
//
// Header-only: standard library + edi headers only.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "edi/core/types.h"

namespace edi {

enum class FormKind : std::uint8_t {
    action = 0,  // buttons + labels
    modal,       // custom_form with input controls
    message,     // two buttons (confirm)
};

struct FormButton {
    std::string text;
    std::string icon;    // "" = none, otherwise a texture path or https URL
    std::string action;  // opaque id routed back in FormResponse::action
    bool enabled{true};
};

struct FormLabel {
    std::string text;
};

struct FormHeader {
    std::string text;
};

struct FormDivider {};

struct FormDropdown {
    std::string label;
    std::vector<std::string> options;
    std::optional<int> default_index;
};

struct FormInput {
    std::string label;
    std::string placeholder;
    std::optional<std::string> default_value;
};

struct FormToggle {
    std::string label;
    bool default_value{false};
};

struct FormSlider {
    std::string label;
    float min{0.0F};
    float max{100.0F};
    float step{1.0F};
    std::optional<float> default_value;
};

struct FormStepSlider {
    std::string label;
    std::vector<std::string> options;
    std::optional<int> default_index;
};

using FormControl = std::variant<FormButton, FormLabel, FormHeader, FormDivider, FormDropdown, FormInput,
                                 FormToggle, FormSlider, FormStepSlider>;

struct FormModel {
    FormKind kind{FormKind::action};
    std::string title;
    std::string content;
    std::vector<FormControl> controls;
    std::string submit_text;  // modal submit button, "" = default
    std::string icon;         // modal icon, "" = none
};

struct FormResponse {
    std::uint64_t request_id{0};
    Uuid player_uuid;
    bool closed{false};         // true when the player closed the form without submitting
    int button_index{-1};       // action/message: index among buttons
    int message_button{-1};     // message: 0 = button1, 1 = button2
    std::vector<std::string> values;  // modal values in control order, stringified
    bool values_valid{true};
    std::string action;         // action id resolved from the clicked button, "" if none
};

using FormSubmitHandler = std::function<void(const FormResponse &)>;

class IFormService {
public:
    virtual ~IFormService() = default;

    /// Open a form for one player. Primary thread only. The handler is invoked
    /// exactly once: on submit or on close. Request ids are unique per session
    /// and monotonically increasing.
    virtual Status open(const Uuid &player_uuid, const FormModel &form, FormSubmitHandler on_submit) = 0;

    /// Close the currently open form of this player, if any. Does not invoke
    /// the submit handler directly (the close callback is suppressed).
    virtual void close(const Uuid &player_uuid) = 0;

    /// Drop every session for a player (quit / disable).
    virtual void forget(const Uuid &player_uuid) = 0;

    /// Convert a modal response JSON array into scalar strings. Exposed for
    /// tests and for modules that render their own forms.
    [[nodiscard]] virtual std::vector<std::string> parse_modal_values(std::string_view json_array,
                                                                     bool &valid) const = 0;
};

}  // namespace edi
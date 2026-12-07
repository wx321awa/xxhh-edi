// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#pragma once

#include <string>
#include <string_view>

#include "edi/core/form.h"

namespace menutest {

[[nodiscard]] inline const edi::FormButton *find_button(const edi::FormModel &form, std::string_view action)
{
    for (const edi::FormControl &control : form.controls) {
        if (const auto *button = std::get_if<edi::FormButton>(&control); button != nullptr &&
                                                                            button->action == action) {
            return button;
        }
    }
    return nullptr;
}

[[nodiscard]] inline bool has_button(const edi::FormModel &form, std::string_view action)
{
    return find_button(form, action) != nullptr;
}

[[nodiscard]] inline int button_count(const edi::FormModel &form)
{
    int count = 0;
    for (const edi::FormControl &control : form.controls) {
        if (std::holds_alternative<edi::FormButton>(control)) {
            ++count;
        }
    }
    return count;
}

[[nodiscard]] inline std::string button_text(const edi::FormModel &form, std::string_view action)
{
    const edi::FormButton *button = find_button(form, action);
    return button == nullptr ? std::string() : button->text;
}

}  // namespace menutest
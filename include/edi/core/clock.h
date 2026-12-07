// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Clock abstraction so cooldowns, TPA TTLs and warmups are unit-testable.
// Header-only: standard library only.

#pragma once

#include <cstdint>

#include "edi/core/types.h"

namespace edi {

class IClock {
public:
    virtual ~IClock() = default;

    /// Wall clock, Unix epoch milliseconds (UTC).
    [[nodiscard]] virtual Timestamp now_ms() const = 0;

    /// Monotonic milliseconds since plugin enable. Use this for cooldowns and
    /// warmups so that a system clock adjustment never grants or blocks a
    /// teleport.
    [[nodiscard]] virtual std::int64_t steady_ms() const = 0;
};

}  // namespace edi
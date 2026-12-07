// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/runtime.h"

namespace edi {

SteadyClock::SteadyClock() : origin_(std::chrono::steady_clock::now())
{
}

Timestamp SteadyClock::now_ms() const
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::int64_t SteadyClock::steady_ms() const
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now() - origin_).count();
}

}  // namespace edi
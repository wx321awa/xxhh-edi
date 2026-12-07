// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Minimal logging interface passed to modules. The core implementation wraps
// Endstone's Logger, so module code stays testable without the SDK.
// Header-only.

#pragma once

#include <string_view>

namespace edi {

enum class LogLevel : unsigned char {
    trace = 0,
    debug,
    info,
    warning,
    error,
};

class ILogger {
public:
    virtual ~ILogger() = default;

    virtual void log(LogLevel level, std::string_view message) = 0;

    void trace(std::string_view message) { log(LogLevel::trace, message); }
    void debug(std::string_view message) { log(LogLevel::debug, message); }
    void info(std::string_view message) { log(LogLevel::info, message); }
    void warning(std::string_view message) { log(LogLevel::warning, message); }
    void error(std::string_view message) { log(LogLevel::error, message); }
};

}  // namespace edi
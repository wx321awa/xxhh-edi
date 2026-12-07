// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Tiny header-only test harness for the headless core tests. No external
// dependency: a static registry of cases, CHECK/REQUIRE macros and a few
// deterministic fakes (clock, scheduler, sender, permissions, logger).

#pragma once

#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/command.h"
#include "edi/core/log.h"
#include "edi/core/services.h"

namespace editest {

using CaseFn = void (*)();

struct Case {
    std::string name;
    CaseFn fn{nullptr};
};

inline std::vector<Case> &registry()
{
    static std::vector<Case> cases;
    return cases;
}

struct Registrar {
    Registrar(std::string name, CaseFn fn) { registry().push_back(Case{std::move(name), fn}); }
};

inline int &failures()
{
    static int count = 0;
    return count;
}

struct Abort {};

inline bool check(bool condition, const char *expression, const char *file, int line)
{
    if (condition) {
        return true;
    }
    ++failures();
    std::cout << "    CHECK FAILED " << file << ":" << line << "  " << expression << "\n";
    return false;
}

template <typename T>
void print_value(std::ostream &stream, const T &value)
{
    if constexpr (std::is_enum_v<T>) {
        stream << static_cast<std::underlying_type_t<T>>(value);
    }
    else {
        stream << value;
    }
}

template <typename A, typename B>
bool check_eq(const A &actual, const B &expected, const char *expression, const char *file, int line)
{
    if (actual == expected) {
        return true;
    }
    ++failures();
    std::cout << "    CHECK_EQ FAILED " << file << ":" << line << "  " << expression << "\n";
    std::cout << "      actual  : ";
    print_value(std::cout, actual);
    std::cout << "\n      expected: ";
    print_value(std::cout, expected);
    std::cout << "\n";
    return false;
}

class NullLogger final : public edi::ILogger {
public:
    void log(edi::LogLevel, std::string_view) override {}
};

class ManualClock final : public edi::IClock {
public:
    edi::Timestamp now{1'700'000'000'000};
    std::int64_t steady{0};

    [[nodiscard]] edi::Timestamp now_ms() const override { return now; }
    [[nodiscard]] std::int64_t steady_ms() const override { return steady; }

    void advance(std::int64_t milliseconds)
    {
        steady += milliseconds;
        now += milliseconds;
    }
};

class FakeScheduler final : public edi::ITaskScheduler {
public:
    explicit FakeScheduler(ManualClock &clock) : clock_(clock) {}

    edi::TaskToken run_later(std::uint32_t delay_ms, std::function<void()> task) override
    {
        return add(static_cast<std::int64_t>(delay_ms), 0, std::move(task));
    }

    edi::TaskToken run_timer(std::uint32_t delay_ms, std::uint32_t period_ms, std::function<void()> task) override
    {
        return add(static_cast<std::int64_t>(delay_ms), static_cast<std::int64_t>(period_ms), std::move(task));
    }

    edi::TaskToken run_async(std::function<void()> task) override
    {
        return add(0, 0, std::move(task));
    }

    void cancel(edi::TaskToken token) override
    {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->token == token) {
                entries_.erase(it);
                return;
            }
        }
    }

    [[nodiscard]] bool is_primary_thread() const override { return true; }

    void advance(std::int64_t milliseconds)
    {
        clock_.advance(milliseconds);
        bool ran = true;
        while (ran) {
            ran = false;
            for (std::size_t i = 0; i < entries_.size();) {
                Entry &entry = entries_[i];
                if (entry.due > clock_.steady) {
                    ++i;
                    continue;
                }
                std::function<void()> callback = entry.function;
                if (entry.period > 0) {
                    entry.due += entry.period;
                }
                else {
                    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
                }
                callback();
                ran = true;
                break;
            }
        }
    }

    void run_ready()
    {
        advance(0);
    }

    [[nodiscard]] std::size_t pending() const { return entries_.size(); }

private:
    edi::TaskToken add(std::int64_t delay, std::int64_t period, std::function<void()> task)
    {
        const edi::TaskToken token = ++next_;
        entries_.push_back(Entry{token, clock_.steady + delay, period, std::move(task)});
        return token;
    }

    struct Entry {
        edi::TaskToken token{0};
        std::int64_t due{0};
        std::int64_t period{0};
        std::function<void()> function;
    };

    ManualClock &clock_;
    edi::TaskToken next_{0};
    std::vector<Entry> entries_;
};

class FakeSender final : public edi::ISender {
public:
    FakeSender() = default;
    explicit FakeSender(edi::SenderKind kind) : kind_(kind) {}

    edi::SenderKind kind_{edi::SenderKind::player};
    edi::Uuid uuid_{"11111111-1111-4111-8111-111111111111"};
    std::string name_{"Steve"};
    bool allowed_{false};
    std::unordered_set<std::string> nodes;
    mutable std::vector<std::pair<bool, std::string>> output;

    [[nodiscard]] edi::SenderKind kind() const override { return kind_; }
    [[nodiscard]] bool is_player() const override { return kind_ == edi::SenderKind::player; }
    [[nodiscard]] bool is_console() const override { return kind_ == edi::SenderKind::console; }
    [[nodiscard]] std::string name() const override { return name_; }
    [[nodiscard]] edi::Uuid uuid() const override
    {
        return is_player() ? uuid_ : edi::Uuid{};
    }
    [[nodiscard]] endstone::Player *as_player() const override { return nullptr; }
    [[nodiscard]] bool has_permission(std::string_view node) const override
    {
        return allowed_ || nodes.count(std::string(node)) != 0;
    }
    void send_message(std::string_view text) const override { output.emplace_back(false, std::string(text)); }
    void send_error(std::string_view text) const override { output.emplace_back(true, std::string(text)); }
};

class FakePermissions final : public edi::IPermissionService {
public:
    bool allow_all{false};
    std::unordered_set<std::string> nodes;

    [[nodiscard]] bool has(const edi::Uuid &, std::string_view node) const override
    {
        return allow_all || nodes.count(std::string(node)) != 0;
    }
    [[nodiscard]] bool console_has(std::string_view node) const override
    {
        return allow_all || nodes.count(std::string(node)) != 0;
    }
};

}  // namespace editest

#define TEST_CASE(name)                                                       \
    static void name##_body();                                                \
    static ::editest::Registrar name##_registrar(#name, &name##_body);        \
    static void name##_body()

#define CHECK(condition) ::editest::check((condition), #condition, __FILE__, __LINE__)

#define REQUIRE(condition)                                                                    \
    do {                                                                                      \
        if (!::editest::check((condition), #condition, __FILE__, __LINE__)) {                 \
            throw ::editest::Abort{};                                                         \
        }                                                                                     \
    } while (0)

#define CHECK_EQ(actual, expected) ::editest::check_eq((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)
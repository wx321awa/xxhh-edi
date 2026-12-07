// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/runtime.h"

#include <utility>

#include "edi/core/internal/toml.h"
#include "edi/core/internal/util.h"

namespace edi {
namespace {

constexpr std::string_view kPlaceholderOpen = "${";

/// Flatten nested TOML tables back into dotted message keys, so both
/// "a.b = 1" (nested by the TOML parser) and literal flat keys resolve to the
/// same message id.
void flatten_messages(const TomlValue &table, const std::string &prefix,
                      std::unordered_map<std::string, std::string> &out, const std::string &locale,
                      std::vector<std::string> *warnings)
{
    for (const auto &entry : table.table) {
        const std::string key = prefix.empty() ? entry.first : prefix + "." + entry.first;
        if (entry.second.is_string()) {
            out[key] = entry.second.string_value;
        }
        else if (entry.second.is_table()) {
            flatten_messages(entry.second, key, out, locale, warnings);
        }
        else {
            const std::string message = locale + ".toml: messages." + key + " must be a string";
            if (warnings) {
                warnings->push_back(message);
            }
        }
    }
}

}  // namespace

MessageService::MessageService(ILogger &log, const MessagesConfig &config) : log_(log), config_(config)
{
}

void MessageService::set_locale_resolver(std::function<std::string(const Uuid &)> resolver)
{
    locale_resolver_ = std::move(resolver);
}

void MessageService::set_player_sender(std::function<void(const Uuid &, std::string_view, bool)> sender)
{
    player_sender_ = std::move(sender);
}

void MessageService::set_broadcast_sink(std::function<void(std::string_view)> sink)
{
    broadcast_sink_ = std::move(sink);
}

void MessageService::set_console_sink(std::function<void(std::string_view, bool)> sink)
{
    console_sink_ = std::move(sink);
}

void MessageService::clear()
{
    locales_.clear();
    warned_keys_.clear();
    missing_keys_ = 0;
}

void MessageService::load_locale(std::string_view locale, std::string_view toml_text,
                                 std::vector<std::string> *warnings)
{
    const TomlDocument document = parse_toml(toml_text);
    if (!document.ok) {
        const std::string message = std::string(locale) + ".toml:" + std::to_string(document.error_line) + ": " +
                                    document.error;
        if (warnings) {
            warnings->push_back(message);
        }
        log_.warning("language file not loaded: " + message);
        return;
    }
    const TomlValue *messages = document.root.find("messages");
    if (!messages || !messages->is_table()) {
        const std::string message = std::string(locale) + ".toml has no [messages] table";
        if (warnings) {
            warnings->push_back(message);
        }
        log_.warning(message);
        return;
    }
    auto &target = locales_[std::string(locale)];
    flatten_messages(*messages, "", target, std::string(locale), warnings);

    // Coverage report: a locale should cover every key of the canonical en_US
    // fallback. Missing keys still resolve through the fallback chain, but the
    // gap must be visible in the log instead of silently degrading.
    if (locale != "en_US") {
        const auto reference = locales_.find("en_US");
        if (reference != locales_.end() && reference->second != target) {
            std::vector<std::string> missing;
            for (const auto &entry : reference->second) {
                if (target.find(entry.first) == target.end()) {
                    missing.push_back(entry.first);
                }
            }
            if (!missing.empty()) {
                std::string sample;
                const std::size_t limit = missing.size() < 5 ? missing.size() : 5;
                for (std::size_t i = 0; i < limit; ++i) {
                    if (!sample.empty()) {
                        sample += ", ";
                    }
                    sample += missing[i];
                }
                if (missing.size() > limit) {
                    sample += ", ...";
                }
                log_.warning("locale '" + std::string(locale) + "' is missing " + std::to_string(missing.size()) +
                             " key(s) present in en_US: " + sample);
            }
        }
    }

    log_.debug("loaded " + std::to_string(target.size()) + " message(s) for locale " + std::string(locale));
}

void MessageService::load_builtin_locales()
{
    for (const std::string &locale : builtin_locales()) {
        load_locale(locale, builtin_lang_toml(locale), nullptr);
    }
}

const std::string *MessageService::lookup(std::string_view key, std::string_view locale) const
{
    const auto search = [&](std::string_view candidate) -> const std::string * {
        const auto locale_it = locales_.find(std::string(candidate));
        if (locale_it == locales_.end()) {
            return nullptr;
        }
        const auto key_it = locale_it->second.find(std::string(key));
        return key_it == locale_it->second.end() ? nullptr : &key_it->second;
    };

    if (!locale.empty()) {
        if (const std::string *found = search(locale)) {
            return found;
        }
    }
    if (!config_.default_locale.empty() && config_.default_locale != locale) {
        if (const std::string *found = search(config_.default_locale)) {
            return found;
        }
    }
    if (locale != "en_US" && config_.default_locale != "en_US") {
        if (const std::string *found = search("en_US")) {
            return found;
        }
    }
    return nullptr;
}

std::string MessageService::translate(std::string_view key, const Placeholders &placeholders,
                                      std::string_view locale) const
{
    const std::string *template_text = lookup(key, locale);
    if (!template_text) {
        if (warned_keys_.insert(std::string(key)).second) {
            log_.warning("missing message key '" + std::string(key) + "' for locale '" + std::string(locale) + "'");
        }
        ++missing_keys_;
        return std::string(key);
    }
    return render(*template_text, placeholders);
}

std::string MessageService::render(std::string_view template_text, const Placeholders &placeholders) const
{
    std::string out;
    out.reserve(template_text.size() + 16);
    std::size_t pos = 0;
    while (pos < template_text.size()) {
        const std::size_t open = template_text.find(kPlaceholderOpen, pos);
        if (open == std::string_view::npos) {
            out.append(template_text.substr(pos));
            break;
        }
        out.append(template_text.substr(pos, open - pos));
        const std::size_t close = template_text.find('}', open + kPlaceholderOpen.size());
        if (close == std::string_view::npos) {
            out.append(template_text.substr(open));
            break;
        }
        const std::string_view name =
            template_text.substr(open + kPlaceholderOpen.size(), close - open - kPlaceholderOpen.size());
        const std::string *value = nullptr;
        for (const Placeholder &placeholder : placeholders) {
            if (placeholder.first == name) {
                value = &placeholder.second;
                break;
            }
        }
        if (value) {
            out.append(*value);
        }
        else {
            out.append(template_text.substr(open, close - open + 1));
        }
        pos = close + 1;
    }
    return out;
}

std::string MessageService::locale_of(const Uuid &player_uuid) const
{
    if (!config_.use_player_locale || !locale_resolver_ || player_uuid.empty()) {
        return config_.default_locale;
    }
    std::string locale = locale_resolver_(player_uuid);
    if (locale.empty()) {
        return config_.default_locale;
    }
    if (locales_.find(locale) == locales_.end()) {
        log_.debug("player locale '" + locale + "' has no loaded messages; using " + config_.default_locale);
        return config_.default_locale;
    }
    return locale;
}

std::string MessageService::prefix_text(std::string_view text) const
{
    if (config_.prefix.empty()) {
        return std::string(text);
    }
    return config_.prefix + " " + std::string(text);
}

void MessageService::send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    const std::string text = prefix_text(translate(key, placeholders, locale_of(player_uuid)));
    if (player_sender_) {
        player_sender_(player_uuid, text, false);
    }
    else {
        log_.info(text);
    }
}

void MessageService::send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders)
{
    const std::string text = prefix_text(translate(key, placeholders, locale_of(player_uuid)));
    if (player_sender_) {
        player_sender_(player_uuid, text, true);
    }
    else {
        log_.error(text);
    }
}

void MessageService::send_raw(const Uuid &player_uuid, std::string_view text)
{
    if (player_sender_) {
        player_sender_(player_uuid, text, false);
    }
    else {
        log_.info(std::string(text));
    }
}

void MessageService::broadcast(std::string_view key, const Placeholders &placeholders)
{
    const std::string text = prefix_text(translate(key, placeholders, config_.default_locale));
    if (broadcast_sink_) {
        broadcast_sink_(text);
    }
    else {
        send_console(text);
    }
}

void MessageService::send_console(std::string_view text)
{
    const std::string plain = strip_section_signs(text);
    if (console_sink_) {
        console_sink_(plain, false);
    }
    else {
        log_.info(plain);
    }
}

void MessageService::send_console_error(std::string_view text)
{
    const std::string plain = strip_section_signs(text);
    if (console_sink_) {
        console_sink_(plain, true);
    }
    else {
        log_.error(plain);
    }
}

}  // namespace edi
// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/toml.h"

#include <cstdlib>
#include <limits>
#include <unordered_set>

#include "edi/core/internal/util.h"

namespace edi {
namespace {

void append_utf8(std::string &out, std::uint32_t cp)
{
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

[[nodiscard]] int hex_value(char c) noexcept
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

[[nodiscard]] bool is_bare_key_char(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

class TomlParser {
public:
    explicit TomlParser(std::string_view text) : text_(text) {}

    TomlDocument run()
    {
        TomlDocument doc;
        if (!parse_document()) {
            doc.ok = false;
            doc.error = error_;
            doc.error_line = error_line_;
            return doc;
        }
        doc.ok = true;
        doc.root = std::move(root_);
        return doc;
    }

private:
    bool fail(std::string message, int line)
    {
        if (error_.empty()) {
            error_ = std::move(message);
            error_line_ = line > 0 ? line : line_;
        }
        return false;
    }

    bool fail(std::string message) { return fail(std::move(message), line_); }

    [[nodiscard]] bool eof() const noexcept { return pos_ >= text_.size(); }
    [[nodiscard]] char cur() const noexcept { return pos_ < text_.size() ? text_[pos_] : '\0'; }
    [[nodiscard]] char peek(std::size_t offset) const noexcept
    {
        return pos_ + offset < text_.size() ? text_[pos_ + offset] : '\0';
    }

    bool eat(char c)
    {
        if (!eof() && text_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    void advance()
    {
        if (pos_ < text_.size()) {
            if (text_[pos_] == '\n') {
                ++line_;
            }
            ++pos_;
        }
    }

    void skip_spaces()
    {
        while (!eof() && (cur() == ' ' || cur() == '\t' || cur() == '\r')) {
            advance();
        }
    }

    void skip_to_line_end()
    {
        while (!eof() && cur() != '\n') {
            advance();
        }
        if (!eof()) {
            advance();  // newline
        }
    }

    /// Skip whitespace, newlines and comments (inside arrays / between tokens).
    void skip_ws_comments()
    {
        while (!eof()) {
            const char c = cur();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                advance();
            }
            else if (c == '#') {
                skip_to_line_end();
            }
            else {
                break;
            }
        }
    }

    bool parse_document()
    {
        while (true) {
            skip_ws_comments();
            if (eof()) {
                return true;
            }
            if (cur() == '[') {
                if (!parse_table_header()) {
                    return false;
                }
            }
            else {
                if (!parse_key_value()) {
                    return false;
                }
            }
            // Only spaces and a comment may follow on the same line.
            skip_spaces();
            if (!eof() && cur() == '#') {
                skip_to_line_end();
            }
            if (!eof() && cur() != '\n') {
                return fail("unexpected character after value");
            }
            if (!eof()) {
                advance();
            }
        }
    }

    bool parse_table_header()
    {
        const int header_line = line_;
        if (eat('[')) {
            const bool array_of_tables = eat('[');
            skip_spaces();
            std::vector<std::string> path;
            if (!parse_dotted_key(path)) {
                return false;
            }
            skip_spaces();
            if (!eat(']')) {
                return fail("expected ']' in table header", header_line);
            }
            if (array_of_tables && !eat(']')) {
                return fail("expected ']]' in array table header", header_line);
            }
            TomlValue *table = array_of_tables ? ensure_array_table(path, header_line) : ensure_table(path, header_line);
            if (!table) {
                return false;
            }
            current_ = table;
            return true;
        }
        return fail("expected '['");
    }

    TomlValue *ensure_table(const std::vector<std::string> &path, int line)
    {
        TomlValue *node = &root_;
        for (std::size_t i = 0; i < path.size(); ++i) {
            TomlValue *child = node->find(path[i]);
            if (!child) {
                TomlValue created;
                created.type = TomlType::table;
                node->table.emplace_back(path[i], std::move(created));
                child = &node->table.back().second;
            }
            if (child->type != TomlType::table) {
                fail("table path collides with an existing value: " + path[i], line);
                return nullptr;
            }
            node = child;
        }
        return node;
    }

    TomlValue *ensure_array_table(const std::vector<std::string> &path, int line)
    {
        if (path.empty()) {
            fail("empty array table path", line);
            return nullptr;
        }
        std::vector<std::string> parent_path(path.begin(), path.end() - 1);
        TomlValue *parent = ensure_table(parent_path, line);
        if (!parent) {
            return nullptr;
        }
        const std::string &leaf = path.back();
        TomlValue *existing = parent->find(leaf);
        if (!existing) {
            TomlValue array;
            array.type = TomlType::array;
            parent->table.emplace_back(leaf, std::move(array));
            existing = &parent->table.back().second;
        }
        if (existing->type != TomlType::array) {
            fail("array table collides with a non-array value: " + leaf, line);
            return nullptr;
        }
        TomlValue element;
        element.type = TomlType::table;
        existing->array.push_back(std::move(element));
        return &existing->array.back();
    }

    bool parse_key_value()
    {
        const int line = line_;
        std::vector<std::string> parts;
        if (!parse_dotted_key(parts)) {
            return false;
        }
        // Assignments keep dotted keys literal: the language files use ids such
        // as "common.error.player_only" as flat message keys inside [messages].
        std::string key;
        for (const std::string &part : parts) {
            if (!key.empty()) {
                key.push_back('.');
            }
            key += part;
        }
        skip_spaces();
        if (!eat('=')) {
            return fail("expected '=' after key", line);
        }
        skip_spaces();
        TomlValue value;
        if (!parse_value(value)) {
            return false;
        }
        if (key.empty()) {
            return fail("empty key", line);
        }
        if (current_->find(key)) {
            return fail("duplicate key: " + key, line);
        }
        current_->table.emplace_back(std::move(key), std::move(value));
        return true;
    }

    bool parse_dotted_key(std::vector<std::string> &path)
    {
        while (true) {
            skip_spaces();
            std::string key;
            if (!parse_single_key(key)) {
                return false;
            }
            path.push_back(std::move(key));
            skip_spaces();
            if (eat('.')) {
                continue;
            }
            return true;
        }
    }

    bool parse_single_key(std::string &out)
    {
        if (cur() == '"') {
            TomlValue value;
            if (!parse_basic_string(value)) {
                return false;
            }
            out = std::move(value.string_value);
            return true;
        }
        if (cur() == '\'') {
            TomlValue value;
            if (!parse_literal_string(value)) {
                return false;
            }
            out = std::move(value.string_value);
            return true;
        }
        const std::size_t start = pos_;
        while (!eof() && is_bare_key_char(cur())) {
            advance();
        }
        if (pos_ == start) {
            return fail("expected a key");
        }
        out.assign(text_.substr(start, pos_ - start));
        return true;
    }

    [[nodiscard]] bool matches(std::string_view token) const
    {
        return pos_ < text_.size() && text_.size() - pos_ >= token.size() &&
               text_.compare(pos_, token.size(), token) == 0;
    }

    bool parse_value(TomlValue &out)
    {
        if (eof()) {
            return fail("expected a value");
        }
        const char c = cur();
        if (c == '"') {
            return parse_basic_string(out);
        }
        if (c == '\'') {
            return parse_literal_string(out);
        }
        if (c == '[') {
            return parse_array(out);
        }
        if (matches("true")) {
            pos_ += 4;
            out.type = TomlType::boolean;
            out.bool_value = true;
            return true;
        }
        if (matches("false")) {
            pos_ += 5;
            out.type = TomlType::boolean;
            out.bool_value = false;
            return true;
        }
        return parse_number(out);
    }

    bool parse_basic_string(TomlValue &out)
    {
        if (!eat('"')) {
            return fail("expected '\"'");
        }
        std::string value;
        while (!eof()) {
            const char c = cur();
            advance();
            if (c == '"') {
                out.type = TomlType::string;
                out.string_value = std::move(value);
                return true;
            }
            if (c == '\n') {
                return fail("unterminated string", line_ - 1);
            }
            if (c != '\\') {
                value.push_back(c);
                continue;
            }
            if (eof()) {
                return fail("unterminated escape");
            }
            const char esc = cur();
            advance();
            switch (esc) {
                case '"':
                case '\\':
                    value.push_back(esc);
                    break;
                case 'b':
                    value.push_back('\b');
                    break;
                case 't':
                    value.push_back('\t');
                    break;
                case 'n':
                    value.push_back('\n');
                    break;
                case 'f':
                    value.push_back('\f');
                    break;
                case 'r':
                    value.push_back('\r');
                    break;
                case 'u':
                case 'U': {
                    const int count = esc == 'u' ? 4 : 8;
                    std::uint32_t cp = 0;
                    for (int i = 0; i < count; ++i) {
                        if (eof()) {
                            return fail("truncated unicode escape");
                        }
                        const int v = hex_value(cur());
                        if (v < 0) {
                            return fail("invalid unicode escape");
                        }
                        cp = (cp << 4) | static_cast<std::uint32_t>(v);
                        advance();
                    }
                    append_utf8(value, cp);
                    break;
                }
                default:
                    return fail("unknown escape sequence");
            }
        }
        return fail("unterminated string");
    }

    bool parse_literal_string(TomlValue &out)
    {
        if (!eat('\'')) {
            return fail("expected '''");
        }
        std::string value;
        while (!eof()) {
            const char c = cur();
            advance();
            if (c == '\'') {
                out.type = TomlType::string;
                out.string_value = std::move(value);
                return true;
            }
            if (c == '\n') {
                return fail("unterminated literal string", line_ - 1);
            }
            value.push_back(c);
        }
        return fail("unterminated literal string");
    }

    bool parse_array(TomlValue &out)
    {
        if (!eat('[')) {
            return fail("expected '['");
        }
        out.type = TomlType::array;
        skip_ws_comments();
        if (eat(']')) {
            return true;
        }
        while (true) {
            skip_ws_comments();
            TomlValue element;
            if (!parse_value(element)) {
                return false;
            }
            out.array.push_back(std::move(element));
            skip_ws_comments();
            if (eat(',')) {
                skip_ws_comments();
                if (eat(']')) {
                    return true;
                }
                continue;
            }
            if (eat(']')) {
                return true;
            }
            return fail("expected ',' or ']' in array");
        }
    }

    bool parse_number(TomlValue &out)
    {
        bool negative = false;
        if (cur() == '+' || cur() == '-') {
            negative = cur() == '-';
            advance();
        }
        std::string digits;
        bool any_digits = false;
        bool is_float = false;
        while (!eof()) {
            const char c = cur();
            if (c >= '0' && c <= '9') {
                digits.push_back(c);
                any_digits = true;
                advance();
            }
            else if (c == '_') {
                advance();
            }
            else if (c == '.') {
                is_float = true;
                digits.push_back('.');
                advance();
            }
            else if (c == 'e' || c == 'E') {
                is_float = true;
                digits.push_back('e');
                advance();
                if (!eof() && (cur() == '+' || cur() == '-')) {
                    digits.push_back(cur());
                    advance();
                }
            }
            else if (c == ':' || c == 'T' || c == 'Z') {
                return fail("datetime values are not supported", line_);
            }
            else {
                break;
            }
        }
        if (!any_digits) {
            return fail("invalid value (expected string, number, boolean or array)");
        }
        if (is_float) {
            char *end = nullptr;
            const double value = std::strtod(digits.c_str(), &end);
            if (end == nullptr || *end != '\0') {
                return fail("invalid floating point value");
            }
            out.type = TomlType::floating;
            out.float_value = negative ? -value : value;
            return true;
        }
        std::int64_t value = 0;
        for (char c : digits) {
            const int digit = c - '0';
            if (value > (std::numeric_limits<std::int64_t>::max() - digit) / 10) {
                return fail("integer overflow");
            }
            value = value * 10 + digit;
        }
        out.type = TomlType::integer;
        out.int_value = negative ? -value : value;
        return true;
    }

    std::string_view text_;
    std::size_t pos_{0};
    int line_{1};
    std::string error_;
    int error_line_{0};
    TomlValue root_{TomlType::table};
    TomlValue *current_{&root_};
};

}  // namespace

const TomlValue *TomlValue::find(std::string_view key) const noexcept
{
    for (const auto &entry : table) {
        if (entry.first == key) {
            return &entry.second;
        }
    }
    return nullptr;
}

TomlValue *TomlValue::find(std::string_view key) noexcept
{
    for (auto &entry : table) {
        if (entry.first == key) {
            return &entry.second;
        }
    }
    return nullptr;
}

const TomlValue *TomlValue::find_path(std::string_view path) const noexcept
{
    const TomlValue *node = this;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t dot = path.find('.', start);
        const std::string_view component =
            dot == std::string_view::npos ? path.substr(start) : path.substr(start, dot - start);
        if (node->type != TomlType::table) {
            return nullptr;
        }
        node = node->find(component);
        if (!node) {
            return nullptr;
        }
        if (dot == std::string_view::npos) {
            return node;
        }
        start = dot + 1;
    }
    return node;
}

TomlDocument parse_toml(std::string_view text)
{
    TomlParser parser(text);
    return parser.run();
}

std::string toml_quote(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (char c : text) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\t':
                out += "\\t";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\r':
                out += "\\r";
                break;
            default:
                out.push_back(c);
                break;
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace edi
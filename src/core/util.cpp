// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/util.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

namespace edi {
namespace {

constexpr char kHex[] = "0123456789abcdef";

[[nodiscard]] bool is_space(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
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

}  // namespace

std::string to_lower(std::string_view text)
{
    std::string out(text);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

bool iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<char>(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<char>(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> split_whitespace(std::string_view text)
{
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && is_space(text[i])) {
            ++i;
        }
        const std::size_t start = i;
        while (i < text.size() && !is_space(text[i])) {
            ++i;
        }
        if (i > start) {
            out.emplace_back(text.substr(start, i - start));
        }
    }
    return out;
}

bool parse_i64(std::string_view text, std::int64_t &out)
{
    text = trim(text);
    if (text.empty()) {
        return false;
    }
    bool negative = false;
    std::size_t i = 0;
    if (text[i] == '+' || text[i] == '-') {
        negative = text[i] == '-';
        ++i;
    }
    if (i >= text.size()) {
        return false;
    }
    std::int64_t value = 0;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c < '0' || c > '9') {
            return false;
        }
        const int digit = c - '0';
        if (value > (std::numeric_limits<std::int64_t>::max() - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    out = negative ? -value : value;
    return true;
}

bool parse_int(std::string_view text, int &out)
{
    std::int64_t value = 0;
    if (!parse_i64(text, value)) {
        return false;
    }
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool parse_uint(std::string_view text, unsigned int &out)
{
    std::int64_t value = 0;
    if (!parse_i64(text, value) || value < 0) {
        return false;
    }
    if (static_cast<std::uint64_t>(value) > std::numeric_limits<unsigned int>::max()) {
        return false;
    }
    out = static_cast<unsigned int>(value);
    return true;
}

bool parse_size(std::string_view text, std::size_t &out)
{
    std::int64_t value = 0;
    if (!parse_i64(text, value) || value < 0) {
        return false;
    }
    out = static_cast<std::size_t>(value);
    return true;
}

Timestamp system_now_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string uuid_to_string(const std::uint8_t bytes[16])
{
    std::string out;
    out.reserve(36);
    for (std::size_t i = 0; i < 16; ++i) {
        out.push_back(kHex[(bytes[i] >> 4) & 0x0F]);
        out.push_back(kHex[bytes[i] & 0x0F]);
        if (i == 3 || i == 5 || i == 7 || i == 9) {
            out.push_back('-');
        }
    }
    return out;
}

bool uuid_from_string(std::string_view text, std::uint8_t out[16])
{
    text = trim(text);
    if (text.size() == 36) {
        // canonical hyphen layout: 8-4-4-4-12
        if (text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') {
            return false;
        }
    }
    else if (text.size() != 32) {
        return false;
    }

    std::size_t written = 0;
    int high = -1;
    for (char c : text) {
        if (c == '-') {
            continue;
        }
        const int value = hex_value(c);
        if (value < 0) {
            return false;
        }
        if (high < 0) {
            high = value;
        }
        else {
            if (written >= 16) {
                return false;
            }
            out[written++] = static_cast<std::uint8_t>((high << 4) | value);
            high = -1;
        }
    }
    return written == 16 && high < 0;
}

std::string make_uuid_v4()
{
    std::array<std::uint8_t, 16> bytes{};
    std::random_device device;
    std::mt19937_64 engine(device() ^ static_cast<std::uint64_t>(system_now_ms()));
    for (std::size_t i = 0; i < bytes.size(); i += 8) {
        const std::uint64_t chunk = engine();
        for (std::size_t j = 0; j < 8 && i + j < bytes.size(); ++j) {
            bytes[i + j] = static_cast<std::uint8_t>((chunk >> (j * 8)) & 0xFF);
        }
    }
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0F) | 0x40);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3F) | 0x80);
    return uuid_to_string(bytes.data());
}

std::string strip_section_signs(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        // UTF-8 encoded U+00A7 (section sign): C2 A7
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA7) {
            i += 2;
            if (i < text.size()) {
                ++i;  // colour/format code character
            }
            continue;
        }
        if (c == 0xA7) {  // raw byte, tolerated for legacy files
            ++i;
            if (i < text.size()) {
                ++i;
            }
            continue;
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

namespace {

class ScalarJsonParser {
public:
    explicit ScalarJsonParser(std::string_view text) : text_(text) {}

    bool parse(std::vector<std::string> &out)
    {
        skip_ws();
        if (!eat('[')) {
            return false;
        }
        skip_ws();
        if (eat(']')) {
            return skip_ws(), at_end();
        }
        while (true) {
            skip_ws();
            std::string value;
            if (!parse_scalar(value)) {
                return false;
            }
            out.push_back(std::move(value));
            skip_ws();
            if (eat(',')) {
                skip_ws();
                if (eat(']')) {
                    return at_end();
                }
                continue;
            }
            if (eat(']')) {
                return at_end();
            }
            return false;
        }
    }

private:
    bool at_end() const { return pos_ >= text_.size(); }

    void skip_ws()
    {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            }
            else {
                break;
            }
        }
    }

    bool eat(char c)
    {
        if (pos_ < text_.size() && text_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool parse_scalar(std::string &out)
    {
        if (pos_ >= text_.size()) {
            return false;
        }
        const char c = text_[pos_];
        if (c == '"') {
            return parse_string(out);
        }
        if (c == '[' || c == '{') {
            return false;  // nested containers are rejected by contract
        }
        if (starts_with("true")) {
            pos_ += 4;
            out = "true";
            return true;
        }
        if (starts_with("false")) {
            pos_ += 5;
            out = "false";
            return true;
        }
        if (starts_with("null")) {
            pos_ += 4;
            out = "";
            return true;
        }
        return parse_number(out);
    }

    bool starts_with(std::string_view token) const
    {
        return text_.substr(pos_, token.size()) == token;
    }

    bool parse_number(std::string &out)
    {
        const std::size_t start = pos_;
        if (pos_ < text_.size() && (text_[pos_] == '-' || text_[pos_] == '+')) {
            ++pos_;
        }
        bool digits = false;
        while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
            digits = true;
            ++pos_;
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                digits = true;
                ++pos_;
            }
        }
        if (!digits) {
            return false;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '-' || text_[pos_] == '+')) {
                ++pos_;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                ++pos_;
            }
        }
        out.assign(text_.substr(start, pos_ - start));
        return true;
    }

    bool parse_string(std::string &out)
    {
        if (!eat('"')) {
            return false;
        }
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= text_.size()) {
                return false;
            }
            const char esc = text_[pos_++];
            switch (esc) {
                case '"':
                case '\\':
                case '/':
                    out.push_back(esc);
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    std::uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (pos_ >= text_.size()) {
                            return false;
                        }
                        const int v = hex_value(text_[pos_++]);
                        if (v < 0) {
                            return false;
                        }
                        cp = (cp << 4) | static_cast<std::uint32_t>(v);
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return false;
            }
        }
        return false;
    }

    std::string_view text_;
    std::size_t pos_{0};
};

}  // namespace

bool parse_scalar_json_array(std::string_view text, std::vector<std::string> &out)
{
    out.clear();
    ScalarJsonParser parser(text);
    return parser.parse(out);
}

}  // namespace edi
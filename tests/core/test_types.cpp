// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include <string>
#include <vector>

#include "edi/core/internal/util.h"
#include "edi/core/types.h"

#include "test_support.h"

using namespace edi;

TEST_CASE(types_player_name_validation)
{
    CHECK(is_valid_player_name("Steve"));
    CHECK(is_valid_player_name("Alex_01"));
    CHECK(!is_valid_player_name(""));
    CHECK(!is_valid_player_name(" leading"));
    CHECK(!is_valid_player_name("trailing "));
    CHECK(!is_valid_player_name("bad/name"));
    CHECK(!is_valid_player_name("12345678901234567"));
}

TEST_CASE(types_uuid_validation_and_normalization)
{
    const std::string canonical = "3f2504e0-4f89-41d3-9a0c-0305e82c3301";
    CHECK(is_valid_uuid(canonical));
    CHECK(is_valid_uuid("3F2504E0-4F89-41D3-9A0C-0305E82C3301"));
    CHECK(!is_valid_uuid("3f2504e0-4f89-41d3-9a0c-0305e82c330"));
    CHECK(!is_valid_uuid("zzzzzzzz-4f89-41d3-9a0c-0305e82c3301"));
    CHECK_EQ(normalize_uuid("3F2504E0-4F89-41D3-9A0C-0305E82C3301"), canonical);

    const std::string generated = make_uuid_v4();
    CHECK_EQ(generated.size(), static_cast<std::size_t>(36));
    CHECK(is_valid_uuid(generated));
    CHECK_EQ(normalize_uuid(generated), generated);
}

TEST_CASE(types_key_name_and_dimension)
{
    CHECK(is_valid_key_name("home"));
    CHECK(is_valid_key_name("My Base"));
    CHECK(!is_valid_key_name(""));
    CHECK(!is_valid_key_name("a/b"));
    CHECK(!is_valid_key_name(std::string(25, 'x')));
    CHECK_EQ(normalize_dimension("minecraft:overworld"), std::string("overworld"));
    CHECK_EQ(normalize_dimension("THE_END"), std::string("the_end"));
    CHECK_EQ(normalize_dimension("end"), std::string("the_end"));
}

TEST_CASE(types_money_parse_and_format)
{
    Money value = 0;
    CHECK(parse_money("1", value));
    CHECK_EQ(value, static_cast<Money>(100));
    CHECK(parse_money("1.5", value));
    CHECK_EQ(value, static_cast<Money>(150));
    CHECK(parse_money("1.23", value));
    CHECK_EQ(value, static_cast<Money>(123));
    CHECK(parse_money("-2.50", value));
    CHECK_EQ(value, static_cast<Money>(-250));
    CHECK(parse_money(" 0.01 ", value));
    CHECK_EQ(value, static_cast<Money>(1));
    CHECK(!parse_money("", value));
    CHECK(!parse_money("1.234", value));
    CHECK(!parse_money(".5", value));
    CHECK(!parse_money("1.", value));
    CHECK(!parse_money("abc", value));
    CHECK(!parse_money("1e5", value));

    CHECK_EQ(format_money(123), std::string("1.23"));
    CHECK_EQ(format_money(10000), std::string("100.00"));
    CHECK_EQ(format_money(-5), std::string("-0.05"));
    CHECK_EQ(format_money(123, "Coins"), std::string("1.23 Coins"));
    CHECK_EQ(clamp_money(-1), static_cast<Money>(0));
    CHECK_EQ(clamp_money(kMaxMoney + 1), kMaxMoney);
}

TEST_CASE(util_strings_and_section_signs)
{
    CHECK_EQ(to_lower("AbC"), std::string("abc"));
    CHECK_EQ(trim("  x  "), std::string_view("x"));
    CHECK(iequals("ABC", "abc"));
    const std::vector<std::string> tokens = split_whitespace("  a  b\tc ");
    REQUIRE(tokens.size() == 3);
    CHECK_EQ(tokens[1], std::string("b"));
    CHECK_EQ(strip_section_signs("\xC2\xA7" "aRed\xC2\xA7" "rPlain"), std::string("RedPlain"));
    int parsed = 0;
    CHECK(parse_int("-42", parsed));
    CHECK_EQ(parsed, -42);
    CHECK(!parse_int("4x", parsed));
}

TEST_CASE(util_json_scalar_array)
{
    std::vector<std::string> values;
    CHECK(parse_scalar_json_array(R"(["apple", 3, true, null, 1.5])", values));
    REQUIRE(values.size() == 5);
    CHECK_EQ(values[0], std::string("apple"));
    CHECK_EQ(values[1], std::string("3"));
    CHECK_EQ(values[2], std::string("true"));
    CHECK_EQ(values[3], std::string(""));
    CHECK_EQ(values[4], std::string("1.5"));
    CHECK(parse_scalar_json_array("[]", values));
    CHECK(values.empty());
    CHECK(!parse_scalar_json_array("{}", values));
    CHECK(!parse_scalar_json_array(R"([["nested"]])", values));
    CHECK(!parse_scalar_json_array(R"(["unterminated])", values));
}
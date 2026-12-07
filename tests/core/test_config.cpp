// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include <string>
#include <vector>

#include "edi/core/config.h"
#include "edi/core/internal/toml.h"

#include "test_support.h"

using namespace edi;

TEST_CASE(config_defaults_round_trip)
{
    const std::string text = default_config_toml();
    Config config;
    ConfigLoadResult result = load_config(text, config);
    REQUIRE(result.status.ok());
    CHECK_EQ(config.config_version, 1);
    CHECK(config.modules.teleport);
    CHECK(config.modules.economy);
    CHECK_EQ(config.spawn.dimension, std::string("overworld"));
    CHECK_EQ(config.teleport.tpa_cooldown_seconds, 60u);
    CHECK_EQ(config.homes.max_homes, 3);
    CHECK_EQ(config.economy.starting_balance, static_cast<Money>(10000));
    CHECK_EQ(config.economy.max_balance, static_cast<Money>(100000000000000LL));
    CHECK_EQ(config.economy.currency_name, std::string("金币"));
    CHECK_EQ(config.economy.currency_symbol, std::string("¤"));
    CHECK_EQ(config.shop.items.size(), static_cast<std::size_t>(2));
    CHECK_EQ(config.shop.items[0].id, std::string("apple"));
    CHECK_EQ(config.shop.items[0].buy_price, static_cast<Money>(1000));
    CHECK_EQ(config.shop.items[0].display_name, std::string("苹果 x16"));
    CHECK_EQ(config.shop.items[1].display_name, std::string("火把 x32"));
    CHECK_EQ(config.menu.clock_display_name, std::string("xxhh 菜单"));
    REQUIRE(config.menu.clock_lore.size() == 1);
    CHECK_EQ(config.menu.clock_lore[0], std::string("右键打开菜单"));
    CHECK_EQ(config.messages.default_locale, std::string("zh_CN"));
    REQUIRE(!config.messages.locales.empty());
    CHECK_EQ(config.messages.locales[0], std::string("zh_CN"));
    CHECK_EQ(config.messages.prefix, std::string("【xxhh】"));
    CHECK_EQ(config.storage.database_file, std::string("xxhh_edi.db"));
}

TEST_CASE(config_generated_defaults_are_chinese)
{
    const std::string text = default_config_toml();
    // The generated document itself (not only the parsed struct) must carry the
    // Chinese defaults so a fresh install does not need manual editing.
    CHECK(text.find("default_locale = \"zh_CN\"") != std::string::npos);
    CHECK(text.find("locales = [\"zh_CN\", \"en_US\"]") != std::string::npos);
    CHECK(text.find("currency_name = \"金币\"") != std::string::npos);
    CHECK(text.find("display_name = \"苹果 x16\"") != std::string::npos);
    CHECK(text.find("display_name = \"火把 x32\"") != std::string::npos);
    CHECK(text.find("clock_display_name = \"xxhh 菜单\"") != std::string::npos);
    CHECK(text.find("clock_lore = [\"右键打开菜单\"]") != std::string::npos);
    CHECK(text.find("prefix = \"【xxhh】\"") != std::string::npos);

    TomlDocument document = parse_toml(text);
    REQUIRE(document.ok);
    const TomlValue *messages = document.root.find("messages");
    REQUIRE(messages != nullptr);
    CHECK_EQ(messages->find("default_locale")->string_value, std::string("zh_CN"));
}

TEST_CASE(config_overrides_and_warnings)
{
    const std::string text = R"TOML(
config_version = 1

[economy]
starting_balance = "5.25"
allow_offline_pay = false

[messages]
default_locale = "en_US"
locales = ["en_US"]

[unknown_section]
value = 1
)TOML";
    Config config;
    ConfigLoadResult result = load_config(text, config);
    REQUIRE(result.status.ok());
    CHECK_EQ(config.economy.starting_balance, static_cast<Money>(525));
    CHECK(!config.economy.allow_offline_pay);
    bool warned_unknown = false;
    for (const std::string &warning : result.warnings) {
        if (warning.find("unknown_section") != std::string::npos) {
            warned_unknown = true;
        }
    }
    CHECK(warned_unknown);
}

TEST_CASE(config_rejects_invalid_values_with_path)
{
    Config config;
    ConfigLoadResult result = load_config("[economy]\nstarting_balance = \"abc\"\n", config);
    CHECK(!result.status.ok());
    CHECK(result.status.message.find("economy.starting_balance") != std::string::npos);

    Config other;
    ConfigLoadResult mismatch = load_config("config_version = 99\n", other);
    CHECK(!mismatch.status.ok());
    CHECK(mismatch.status.message.find("config_version") != std::string::npos);

    Config bad_type;
    ConfigLoadResult type = load_config("[teleport]\nmax_pending_requests = true\n", bad_type);
    CHECK(!type.status.ok());
    CHECK(type.status.message.find("teleport.max_pending_requests") != std::string::npos);
}

TEST_CASE(toml_parser_features)
{
    const std::string text = R"TOML(
# comment
title = "hello \"world\""
count = 42
ratio = 1.5
enabled = true

[table]
a = 1
b = [1, 2, 3]
strings = ["x", "y",]

[[items]]
name = "one"

[[items]]
name = "two"
)TOML";
    TomlDocument doc = parse_toml(text);
    REQUIRE(doc.ok);
    REQUIRE(doc.root.find("title") != nullptr);
    CHECK_EQ(doc.root.find("title")->string_value, std::string("hello \"world\""));
    CHECK_EQ(doc.root.find("count")->int_value, static_cast<std::int64_t>(42));
    CHECK(doc.root.find("ratio")->is_floating());
    CHECK(doc.root.find("enabled")->bool_value);
    const TomlValue *table = doc.root.find("table");
    REQUIRE(table != nullptr);
    CHECK_EQ(table->find("b")->array.size(), static_cast<std::size_t>(3));
    const TomlValue *items = doc.root.find("items");
    REQUIRE(items != nullptr);
    CHECK_EQ(items->array.size(), static_cast<std::size_t>(2));
    CHECK_EQ(items->array[1].find("name")->string_value, std::string("two"));
}

TEST_CASE(toml_parser_rejects_malformed_input)
{
    TomlDocument doc = parse_toml("key = \n");
    CHECK(!doc.ok);
    CHECK(doc.error_line >= 1);
    TomlDocument duplicate = parse_toml("a = 1\na = 2\n");
    CHECK(!duplicate.ok);
    CHECK(duplicate.error.find("duplicate") != std::string::npos);
    TomlDocument unterminated = parse_toml("a = \"x\n");
    CHECK(!unterminated.ok);
}
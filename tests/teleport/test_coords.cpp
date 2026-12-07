// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Coordinate parsing / normalisation used by the teleport, home and warp
// modules (parse_position_text, format_position, normalize_dimension).

#include <string>

#include "modules/teleport/teleport_common.h"

#include "teleport_fixture.h"

TEST_CASE(coordinates_parse_dimension_and_values)
{
    edi::Position position;
    REQUIRE(edi::teleport::parse_position_text("10 64 -3.5", position));
    CHECK_EQ(position.dimension, std::string("overworld"));
    CHECK_EQ(position.pos.x, 10.0);
    CHECK_EQ(position.pos.y, 64.0);
    CHECK_EQ(position.pos.z, -3.5);

    REQUIRE(edi::teleport::parse_position_text("minecraft:nether 1.25 80 -7", position));
    CHECK_EQ(position.dimension, std::string("nether"));
    CHECK_EQ(position.pos.x, 1.25);
    CHECK_EQ(position.pos.y, 80.0);

    REQUIRE(edi::teleport::parse_position_text("the_end 0 100 0", position));
    CHECK_EQ(position.dimension, std::string("the_end"));

    // Leading/trailing whitespace and tabs are tolerated.
    REQUIRE(edi::teleport::parse_position_text("  4\t65   8  ", position));
    CHECK_EQ(position.pos.x, 4.0);
    CHECK_EQ(position.pos.z, 8.0);
}

TEST_CASE(coordinates_reject_malformed_input)
{
    edi::Position position;
    CHECK(!edi::teleport::parse_position_text("", position));
    CHECK(!edi::teleport::parse_position_text("1 2", position));
    CHECK(!edi::teleport::parse_position_text("1 2 3 4 5", position));
    CHECK(!edi::teleport::parse_position_text("overworld 1 2", position));
    CHECK(!edi::teleport::parse_position_text("overworld one 2 3", position));
    CHECK(!edi::teleport::parse_position_text("moon 1 2 3", position));
    CHECK(!edi::teleport::parse_position_text("1 2 three", position));
    CHECK(!edi::teleport::parse_position_text("nan 2 3", position));
    CHECK(!edi::teleport::parse_position_text("1e12 2 3", position));
    CHECK(!edi::teleport::parse_position_text("1 2 3x", position));
}

TEST_CASE(coordinates_format_and_normalise)
{
    CHECK_EQ(edi::teleport::format_position(teleporttest::make_position("overworld", 10.5, 64.0, -3.5)),
             std::string("overworld 10.5 64.0 -3.5"));
    CHECK_EQ(edi::teleport::format_position(teleporttest::make_position("", 0.0, 0.0, 0.0)),
             std::string("overworld 0.0 0.0 0.0"));

    CHECK_EQ(edi::normalize_dimension("minecraft:the_nether"), std::string("nether"));
    CHECK_EQ(edi::normalize_dimension("END"), std::string("the_end"));
    CHECK_EQ(edi::normalize_dimension(""), std::string("overworld"));

    edi::Position position;
    REQUIRE(edi::teleport::parse_position_text("nether 5 40 -5", position));
    CHECK_EQ(edi::teleport::format_position(position), std::string("nether 5.0 40.0 -5.0"));
}

TEST_CASE(coordinates_helpers_localise_and_prefix)
{
    editest::NullLogger log;
    edi::MessagesConfig messages;
    edi::MessageService service(log, messages);
    service.load_builtin_locales();

    CHECK_EQ(edi::teleport::key_or(service, "teleport.tpa.sent", "en_US", "fallback", "兜底"),
             std::string("Teleport request sent to ${target}."));
    CHECK_EQ(edi::teleport::key_or(service, "teleport.not.a.key", "zh_CN", "fallback", "兜底"),
             std::string("兜底"));

    edi::Config config;
    config.messages.prefix = "[t]";
    CHECK_EQ(edi::teleport::prefix_text(config, "hello"), std::string("[t] hello"));
    config.messages.prefix.clear();
    CHECK_EQ(edi::teleport::prefix_text(config, "hello"), std::string("hello"));
}
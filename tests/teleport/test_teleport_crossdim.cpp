// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Explicit failure messages for /tpaccept: a cross-dimension request refused by
// policy, and a requester that went offline before the request was accepted.

#include <string>
#include <vector>

#include "teleport_fixture.h"

using namespace teleporttest;

namespace {
bool out_has(const editest::FakeSender &sender, std::string_view needle)
{
    for (const auto &line : sender.output) {
        if (line.second.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}
}  // namespace

TEST_CASE(teleport_tpaccept_reports_cross_dimension_and_offline_requester)
{
    TestEnv env;
    env.config.teleport.allow_cross_dimension = false;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    env.add_player(alice, make_position("overworld", 1.0, 64.0, 1.0));
    env.add_player(bob, make_position("nether", 10.0, 50.0, -5.0));

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.tpa");
    editest::FakeSender bs = env.person(bob);
    bs.nodes.insert("xxhh_edi.command.tpaccept");

    CHECK(env.dispatch("tpa", as, {"Bob"}));
    CHECK(env.world.teleports.empty());

    // Accepting a request that would cross a dimension is refused with a clear
    // message, and nothing is teleported.
    CHECK(env.dispatch("tpaccept", bs, {}));
    CHECK(out_has(bs, "Cross-dimension teleport is disabled"));
    CHECK(env.world.teleports.empty());

    // The requester going offline before the click is reported explicitly.
    env.world.remove_player(alice.uuid);
    CHECK(env.dispatch("tpaccept", bs, {}));
    CHECK(out_has(bs, "The requesting player is no longer online"));
    CHECK(env.world.teleports.empty());
}
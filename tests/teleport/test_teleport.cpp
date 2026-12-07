// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Teleport command tests: /tpa, /tpahere, /tpaccept, /tpdeny, /back, /spawn,
// /tphere (the plugin does not provide /tp). They run through the real registry
// permission nodes, cooldown gate) and the real CooldownService (warmup timer),
// so the tests cover exactly the path used on the server.

#include <string>
#include <vector>

#include "modules/teleport/teleport_common.h"
#include "modules/teleport/teleport_service_impl.h"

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

TEST_CASE(teleport_tpa_request_accept_and_direction)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    env.add_player(alice, make_position("overworld", 1.0, 64.0, 2.0));
    env.add_player(bob, make_position("overworld", 100.0, 64.0, -50.0));

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.tpa");
    editest::FakeSender bs = env.person(bob);
    bs.nodes.insert("xxhh_edi.command.tpaccept");

    CHECK(env.dispatch("tpa", as, {"Bob"}));
    CHECK(env.messages.saw(alice.uuid, "Teleport request sent to Bob"));
    CHECK(env.messages.saw(bob.uuid, "Alice requested to teleport to you"));

    // Unknown player is rejected without creating a request. A separate sender
    // avoids the /tpa cooldown gate so the handler actually runs.
    const edi::PlayerRef dave = make_player("dddddddd-dddd-4ddd-8ddd-dddddddddddd", "Dave");
    const edi::PlayerRef eve = make_player("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee", "Eve");
    editest::FakeSender dave_sender = env.person(dave);
    dave_sender.nodes.insert("xxhh_edi.command.tpa");
    CHECK(env.dispatch("tpa", dave_sender, {"Ghost"}));
    CHECK(env.messages.saw(dave.uuid, "Unknown player: Ghost"));

    // Self requests are rejected with a clear message (sent straight to chat).
    editest::FakeSender eve_sender = env.person(eve);
    eve_sender.nodes.insert("xxhh_edi.command.tpa");
    CHECK(env.dispatch("tpa", eve_sender, {"Eve"}));
    REQUIRE(!eve_sender.output.empty());
    CHECK(eve_sender.output.back().second.find("cannot send a teleport request") != std::string::npos);

    // Accepting moves the requester to the destination player.
    CHECK(env.dispatch("tpaccept", bs, {"Alice"}));
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].uuid, alice.uuid);
    CHECK_EQ(env.world.teleports[0].destination.dimension, std::string("overworld"));
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 100.5);
    CHECK_EQ(env.world.teleports[0].destination.pos.y, 65.0);
    CHECK_EQ(env.world.teleports[0].destination.pos.z, -49.5);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::tpa));
    CHECK(env.messages.saw(bob.uuid, "Accepted the teleport request from Alice"));

    CHECK(env.dispatch("tpaccept", bs, {}));
    CHECK(env.messages.saw(bob.uuid, "There is no pending teleport request"));
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));

    // /tpahere flips the direction: the accepter travels to the requester.
    editest::FakeSender as_here = env.person(alice);
    as_here.nodes.insert("xxhh_edi.command.tpahere");
    CHECK(env.dispatch("tpahere", as_here, {"Bob"}));
    CHECK(env.messages.saw(bob.uuid, "Alice asks you to teleport to them"));
    CHECK(env.dispatch("tpaccept", bs, {}));
    REQUIRE(env.world.teleports.size() == 2);
    CHECK_EQ(env.world.teleports[1].uuid, bob.uuid);
    CHECK_EQ(env.world.teleports[1].destination.pos.x, 100.5);
    CHECK_EQ(env.world.teleports[1].destination.pos.z, -49.5);
}

TEST_CASE(teleport_tpa_limit_expiry_and_deny)
{
    TestEnv env;
    env.config.teleport.max_pending_requests = 1;
    env.config.teleport.tpa_request_ttl_seconds = 120;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    const edi::PlayerRef carol = make_player(kUuidCarol, "Carol");
    env.add_player(alice, make_position("overworld", 1.0, 64.0, 1.0));
    env.add_player(bob, make_position("overworld", 2.0, 64.0, 2.0));
    env.add_player(carol, make_position("overworld", 3.0, 64.0, 3.0));

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.tpa");
    editest::FakeSender cs = env.person(carol);
    cs.nodes.insert("xxhh_edi.command.tpa");
    editest::FakeSender bs_accept = env.person(bob);
    bs_accept.nodes.insert("xxhh_edi.command.tpaccept");
    editest::FakeSender bs_deny = env.person(bob);
    bs_deny.nodes.insert("xxhh_edi.command.tpdeny");

    // Dedupe: a repeated request from the same requester replaces the old one and
    // does not count all that toward the target's pending limit.
    CHECK(env.dispatch("tpa", as, {"Bob"}));
    env.clock.advance(61000);
    CHECK(env.dispatch("tpa", as, {"Bob"}));
    CHECK(env.dispatch("tpa", cs, {"Bob"}));
    CHECK(env.messages.saw(carol.uuid, "Too many pending teleport requests"));

    CHECK(env.dispatch("tpdeny", bs_deny, {"Alice"}));
    CHECK(env.messages.saw(alice.uuid, "Bob denied your teleport request"));
    CHECK(env.dispatch("tpdeny", bs_deny, {}));
    CHECK(env.messages.saw(bob.uuid, "There is no pending teleport request"));

    // A request can only be accepted by the player it targets.
    CHECK(env.dispatch("tpa", as, {"Bob"}));
    editest::FakeSender cs_accept = env.person(carol);
    cs_accept.nodes.insert("xxhh_edi.command.tpaccept");
    CHECK(env.dispatch("tpaccept", cs_accept, {}));
    CHECK(env.messages.saw(carol.uuid, "There is no pending teleport request"));
    CHECK(env.world.teleports.empty());

    // TTL expiry is detected lazily when the request is accepted.
    env.clock.advance(61000);
    CHECK(env.dispatch("tpa", as, {"Bob"}));
    env.clock.advance(121000);
    CHECK(env.dispatch("tpaccept", bs_accept, {}));
    CHECK(env.messages.saw(bob.uuid, "The teleport request expired"));
    CHECK(env.world.teleports.empty());
}

TEST_CASE(teleport_spawn_warmup_cooldown_and_bypass)
{
    TestEnv env;
    env.config.teleport.warmup_seconds = 3;
    env.config.teleport.spawn_cooldown_seconds = 60;
    env.config.spawn.dimension = "overworld";
    env.config.spawn.position = edi::Vec3{0.0, 64.0, 0.0};
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 30.0, 64.0, 30.0));

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.spawn");
    CHECK(env.dispatch("spawn", as, {}));
    CHECK(env.world.teleports.empty());
    CHECK(env.messages.saw(alice.uuid, "Teleporting in 3s"));
    CHECK(env.cooldowns.remaining_ms(alice.uuid, "spawn") > 0);

    env.scheduler.advance(3000);
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 0.5);
    CHECK_EQ(env.world.teleports[0].destination.pos.y, 65.0);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::spawn));
    CHECK(env.messages.saw(alice.uuid, "Teleported to spawn"));

    CHECK(env.dispatch("spawn", as, {}));
    CHECK(out_has(as, "Please wait"));
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));

    // The operator bypass nodes skip the cooldown and the warmup. The service
    // checks IPermissionService, so seed the nodes there as well.
    env.permissions.nodes.insert("xxhh_edi.teleport.bypass.cooldown");
    env.permissions.nodes.insert("xxhh_edi.teleport.bypass.warmup");
    editest::FakeSender op = env.person(alice);
    op.nodes.insert("xxhh_edi.command.spawn");
    op.nodes.insert("xxhh_edi.teleport.bypass.cooldown");
    op.nodes.insert("xxhh_edi.teleport.bypass.warmup");
    CHECK(env.dispatch("spawn", op, {}));
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(2));
}

TEST_CASE(teleport_home_cross_dimension_safe_landing)
{
    TestEnv env;
    env.config.homes.warmup_seconds = 0;
    env.config.homes.cooldown_seconds = 0;
    env.config.teleport.allow_cross_dimension = true;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));

    edi::HomeRecord home;
    home.owner_uuid = alice.uuid;
    home.name = "nether";
    home.position = make_position("nether", 10.0, 50.0, -5.0);
    home.created_at = 1;
    home.updated_at = 1;
    REQUIRE(env.homes_repo.upsert(home).ok());
    env.world.highest_y["nether"] = 80;

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.home");
    CHECK(env.dispatch("home", as, {"nether"}));

    REQUIRE(env.world.safe_queries.size() == 1);
    CHECK_EQ(env.world.safe_queries[0].dimension, std::string("nether"));
    REQUIRE(env.world.teleports.size() == 1);
    const edi::Position &landing = env.world.teleports[0].destination;
    CHECK_EQ(landing.dimension, std::string("nether"));
    CHECK_EQ(landing.pos.x, 10.5);
    CHECK_EQ(landing.pos.y, 81.0);
    CHECK_EQ(landing.pos.z, -4.5);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::home));

    // The service refuses a cross-dimension teleport when the policy is off, and
    // refuses a destination with no safe landing, with clear status messages.
    edi::teleport::TeleportDeps deps{env.config,    env.log,      env.clock,     env.messages,
                                     env.cooldowns, env.world,    env.permissions, env.player_state};
    edi::teleport::TeleportService service(deps);
    env.config.teleport.allow_cross_dimension = false;
    edi::Status crossed = service.start_teleport(alice, make_position("overworld", 10.0, 50.0, -5.0),
                                                 edi::TeleportCause::home, "home", 0, 0);
    CHECK(!crossed.ok());
    CHECK(crossed.message.find("cross-dimension") != std::string::npos);
    env.config.teleport.allow_cross_dimension = true;
    env.world.safe_fails = true;
    edi::Status unsafe = service.start_teleport(alice, make_position("nether", 10.0, 50.0, -5.0),
                                                edi::TeleportCause::home, "home", 0, 0);
    CHECK(!unsafe.ok());
    CHECK(unsafe.message.find("safe landing") != std::string::npos);
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));
}

TEST_CASE(teleport_service_charges_cooldown_only_after_safe_landing)
{
    TestEnv env;
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));

    edi::teleport::TeleportDeps deps{env.config,    env.log,      env.clock,     env.messages,
                                     env.cooldowns, env.world,    env.permissions, env.player_state};
    edi::teleport::TeleportService service(deps);

    env.world.safe_fails = true;
    const edi::Status failed = service.start_teleport(alice, make_position("overworld", 5.0, 64.0, 5.0),
                                                      edi::TeleportCause::home, "home", 30, 0);
    CHECK(!failed.ok());
    CHECK_EQ(env.cooldowns.remaining_ms(alice.uuid, "home"), static_cast<std::int64_t>(0));
    CHECK(env.world.teleports.empty());

    env.world.safe_fails = false;
    const edi::Status started = service.start_teleport(alice, make_position("overworld", 5.0, 64.0, 5.0),
                                                       edi::TeleportCause::home, "home", 30, 0);
    CHECK(started.ok());
    CHECK(env.cooldowns.remaining_ms(alice.uuid, "home") > 0);

    const edi::Status again = service.start_teleport(alice, make_position("overworld", 6.0, 64.0, 6.0),
                                                     edi::TeleportCause::home, "home", 30, 0);
    CHECK(!again.ok());
    CHECK_EQ(again.code, edi::StatusCode::cooldown);
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));
}

TEST_CASE(teleport_back_reads_death_or_teleport_state)
{
    TestEnv env;
    env.config.teleport.back_cooldown_seconds = 10;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef carol = make_player(kUuidCarol, "Carol");
    env.add_player(alice, make_position("overworld", 1.0, 64.0, 1.0));
    env.add_player(carol, make_position("overworld", 2.0, 64.0, 2.0));
    env.world.highest_y["nether"] = 40;

    edi::PlayerStateRecord state;
    state.uuid = alice.uuid;
    state.back_kind = edi::BackKind::death;
    state.back_position = make_position("nether", 5.0, 30.0, 5.0);
    state.back_at = 1000;
    state.updated_at = 1000;
    REQUIRE(env.player_state.record_back(state).ok());

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.back");
    CHECK(env.dispatch("back", as, {}));
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].destination.dimension, std::string("nether"));
    CHECK_EQ(env.world.teleports[0].destination.pos.y, 41.0);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::back));

    CHECK(env.dispatch("back", as, {}));
    CHECK(out_has(as, "Please wait 10s"));
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));

    editest::FakeSender cs = env.person(carol);
    cs.nodes.insert("xxhh_edi.command.back");
    CHECK(env.dispatch("back", cs, {}));
    CHECK(env.messages.saw(carol.uuid, "There is no previous location to return to"));
}

TEST_CASE(teleport_admin_tphere_and_player_only_rules)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    env.add_player(alice, make_position("overworld", 10.0, 64.0, 10.0));
    env.add_player(bob, make_position("overworld", 20.0, 70.0, 20.0));

    editest::FakeSender bob_alien = env.person(bob);
    CHECK(!env.dispatch("tphere", bob_alien, {"Alice"}));
    REQUIRE(!bob_alien.output.empty());
    CHECK(bob_alien.output.back().second.find("permission") != std::string::npos);

    editest::FakeSender bob_op = env.person(bob);
    bob_op.nodes.insert("xxhh_edi.command.tphere");
    CHECK(env.dispatch("tphere", bob_op, {"Alice"}));
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].uuid, alice.uuid);
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 20.5);

    editest::FakeSender console = env.console(true);


    editest::FakeSender console_here = env.console(true);
    CHECK(!env.dispatch("tphere", console_here, {"Alice"}));
    CHECK(!env.dispatch("back", console, {}));
    CHECK(!env.dispatch("tpa", console, {"Alice"}));
    CHECK(!env.dispatch("home", console, {}));
    CHECK(!env.dispatch("setwarp", console, {"x"}));
}

TEST_CASE(teleport_module_binds_and_shuts_down_cleanly)
{
    TestEnv env;
    env.enable_modules();

    CHECK(env.module(edi::ModuleId::teleport) != nullptr);
    CHECK(env.module(edi::ModuleId::home) != nullptr);
    CHECK(env.module(edi::ModuleId::suicide) != nullptr);
    CHECK_EQ(env.commands.bound_count(), static_cast<std::size_t>(16));
    for (std::string_view command : {"tpa", "tpahere", "tpaccept", "tpdeny", "tphere", "back", "spawn"}) {
        CHECK(env.commands.is_bound(command));
    }
    CHECK(!env.commands.is_bound("tp"));  // /tp is the built-in server command
    CHECK(env.menu.size() >= 3);

    const std::size_t subscribers = env.events.subscriber_count();
    CHECK(subscribers >= 3);

    env.shutdown_modules();
    CHECK_EQ(env.events.subscriber_count(), static_cast<std::size_t>(0));
    CHECK_EQ(env.menu.size(), static_cast<std::size_t>(0));
}
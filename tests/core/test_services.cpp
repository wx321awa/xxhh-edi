// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "edi/core/internal/module_catalog.h"
#include "edi/core/internal/runtime.h"
#include "edi/core/internal/toml.h"

#include "test_support.h"

using namespace edi;
using namespace editest;

namespace {

class DummyForms final : public IFormService {
public:
    Status open(const Uuid &, const FormModel &, FormSubmitHandler) override
    {
        return Status::failure(StatusCode::not_available, "forms are not used in this test");
    }
    void close(const Uuid &) override {}
    void forget(const Uuid &) override {}
    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view, bool &valid) const override
    {
        valid = false;
        return {};
    }
};

class FakeModule final : public IModule {
public:
    [[nodiscard]] ModuleId id() const override { return ModuleId::suicide; }
    [[nodiscard]] std::string_view name() const override { return "fake"; }
    Status initialize(ModuleContext &) override
    {
        ++initialized;
        return Status::success();
    }
    void shutdown() override { ++shutdowns; }

    int initialized{0};
    int shutdowns{0};
};

}  // namespace

TEST_CASE(messaging_placeholders_and_fallbacks)
{
    NullLogger log;
    MessagesConfig config;
    config.default_locale = "en_US";
    config.locales = {"en_US", "zh_CN"};
    config.use_player_locale = true;
    config.prefix = "[xxhh]";
    MessageService messages(log, config);
    messages.load_builtin_locales();

    CHECK_EQ(messages.translate("home.set", {{"name", "base"}}, "en_US"),
             std::string("Home \"base\" has been set."));
    CHECK(messages.translate("home.set", {{"name", "base"}}, "zh_CN").find("base") != std::string::npos);
    CHECK_EQ(messages.translate("missing.key", {}, "en_US"), std::string("missing.key"));
    CHECK_EQ(messages.translate("home.set", {{"name", "x"}}, "fr_FR"),
             std::string("Home \"x\" has been set."));

    CHECK_EQ(messages.render("${a}/${b}/${c}", {{"a", "1"}, {"b", "2"}}), std::string("1/2/${c}"));

    std::vector<std::string> delivered;
    std::vector<bool> errors;
    messages.set_player_sender([&](const Uuid &, std::string_view text, bool error) {
        delivered.emplace_back(text);
        errors.push_back(error);
    });
    messages.set_locale_resolver([](const Uuid &) { return std::string("zh_CN"); });
    messages.send("11111111-1111-4111-8111-111111111111", "home.set", {{"name", "x"}});
    REQUIRE(delivered.size() == 1);
    CHECK(delivered[0].rfind("[xxhh] ", 0) == 0);
    CHECK(!errors[0]);
    messages.send_error("11111111-1111-4111-8111-111111111111", "common.error.no_permission");
    REQUIRE(delivered.size() == 2);
    CHECK(errors[1]);
    CHECK_EQ(messages.locale_of("11111111-1111-4111-8111-111111111111"), std::string("zh_CN"));
    CHECK(messages.missing_key_count() >= 1);
}

TEST_CASE(messaging_custom_locale_overrides)
{
    NullLogger log;
    MessagesConfig config;
    config.default_locale = "en_US";
    config.locales = {"en_US"};
    MessageService messages(log, config);
    messages.load_builtin_locales();
    std::vector<std::string> warnings;
    messages.load_locale("en_US", "[messages]\nhome.set = \"Custom ${name}\"\n", &warnings);
    CHECK(warnings.empty());
    CHECK_EQ(messages.translate("home.set", {{"name", "y"}}, "en_US"), std::string("Custom y"));
    CHECK(messages.translate("home.deleted", {{"name", "y"}}, "en_US").find("deleted") != std::string::npos);
}

TEST_CASE(cooldown_service_basics)
{
    ManualClock clock;
    FakeScheduler scheduler(clock);
    CooldownService cooldowns(clock, scheduler);
    const Uuid player = "11111111-1111-4111-8111-111111111111";

    CHECK_EQ(cooldowns.remaining_ms(player, "home"), static_cast<std::int64_t>(0));
    cooldowns.set(player, "home", 10);
    CHECK_EQ(cooldowns.remaining_ms(player, "home"), static_cast<std::int64_t>(10'000));
    clock.advance(4'000);
    CHECK_EQ(cooldowns.remaining_ms(player, "home"), static_cast<std::int64_t>(6'000));
    clock.advance(6'000);
    CHECK_EQ(cooldowns.remaining_ms(player, "home"), static_cast<std::int64_t>(0));

    cooldowns.set(player, "spawn", 60);
    cooldowns.clear(player);
    CHECK_EQ(cooldowns.remaining_ms(player, "spawn"), static_cast<std::int64_t>(0));
}

TEST_CASE(cooldown_warmup_complete_and_cancel)
{
    ManualClock clock;
    FakeScheduler scheduler(clock);
    CooldownService cooldowns(clock, scheduler);
    const PlayerRef player{"11111111-1111-4111-8111-111111111111", "Steve"};
    Position anchor;
    anchor.dimension = "overworld";
    anchor.pos = Vec3{0.0, 64.0, 0.0};

    int completions = 0;
    REQUIRE(cooldowns.begin_warmup(player, anchor, 3, [&completions]() { ++completions; }).ok());
    CHECK(cooldowns.is_warming_up(player.uuid));
    scheduler.advance(2'999);
    CHECK_EQ(completions, 0);
    scheduler.advance(1);
    CHECK_EQ(completions, 1);
    CHECK(!cooldowns.is_warming_up(player.uuid));

    Position moved = anchor;
    moved.pos.x = 5.0;
    REQUIRE(cooldowns.begin_warmup(player, anchor, 3, [&completions]() { ++completions; }).ok());
    cooldowns.on_player_move(player.uuid, moved, 0.75);
    CHECK(!cooldowns.is_warming_up(player.uuid));
    scheduler.advance(5'000);
    CHECK_EQ(completions, 1);

    Position nudged = anchor;
    nudged.pos.x = 0.25;
    REQUIRE(cooldowns.begin_warmup(player, anchor, 3, [&completions]() { ++completions; }).ok());
    cooldowns.on_player_move(player.uuid, nudged, 0.75);
    CHECK(cooldowns.is_warming_up(player.uuid));
    cooldowns.cancel_warmup(player.uuid, "test");
    CHECK(!cooldowns.is_warming_up(player.uuid));
}

TEST_CASE(command_registry_lookup_and_binding)
{
    NullLogger log;
    CommandRegistry registry(log);
    CHECK(registry.find("xedi") != nullptr);
    CHECK(registry.find("XEDI") != nullptr);
    CHECK(registry.find("bal") != nullptr);
    CHECK_EQ(std::string(registry.find("money")->name), std::string("balance"));
    CHECK(registry.find("nope") == nullptr);
    CHECK(!registry.is_bound("tpa"));

    registry.bind("tpa", [](CommandInvocation &) { return true; });
    CHECK(registry.is_bound("tpa"));
    // Binding an alias resolves to the canonical command.
    registry.bind("bal", [](CommandInvocation &) { return true; });
    CHECK(registry.is_bound("balance"));

    registry.bind("unknown_command", [](CommandInvocation &) { return true; });
    CHECK_EQ(registry.bound_count(), static_cast<std::size_t>(2));
}

TEST_CASE(command_dispatch_validation_order)
{
    NullLogger log;
    MessagesConfig config;
    config.default_locale = "en_US";
    MessageService messages(log, config);
    messages.load_builtin_locales();
    CommandRegistry registry(log);
    ManualClock clock;
    FakeScheduler scheduler(clock);
    CooldownService cooldowns(clock, scheduler);
    FakePermissions permissions;

    std::vector<std::string> received;
    registry.bind("tpa", [&received](CommandInvocation &invocation) {
        for (const std::string &arg : invocation.args) {
            received.push_back(arg);
        }
        return true;
    });

    FakeSender player;
    player.nodes = {"xxhh_edi.command.tpa"};
    CHECK(registry.dispatch("tpa", player, {"Alex"}, permissions, cooldowns, messages));
    REQUIRE(received.size() == 1);
    CHECK_EQ(received[0], std::string("Alex"));

    FakeSender console(SenderKind::console);
    console.nodes = {"xxhh_edi.command.tpa"};
    CHECK(!registry.dispatch("tpa", console, {"Alex"}, permissions, cooldowns, messages));
    CHECK(!console.output.empty());

    FakeSender denied;
    denied.nodes = {};
    CHECK(!registry.dispatch("tpa", denied, {"Alex"}, permissions, cooldowns, messages));
    CHECK(!denied.output.empty());
    CHECK(denied.output.back().first);  // error channel

    FakeSender unknown;
    CHECK(!registry.dispatch("doesnotexist", unknown, {}, permissions, cooldowns, messages));

    // A handler returning false produces the usage line.
    registry.bind("xedi", [](CommandInvocation &) { return false; });
    FakeSender usage_sender;
    CHECK(!registry.dispatch("xedi", usage_sender, {}, permissions, cooldowns, messages));
    CHECK(!usage_sender.output.empty());
    CHECK(usage_sender.output.back().second.find("/xedi") != std::string::npos);
}

TEST_CASE(command_dispatch_applies_cooldown)
{
    NullLogger log;
    MessagesConfig config;
    config.default_locale = "en_US";
    MessageService messages(log, config);
    messages.load_builtin_locales();
    CommandRegistry registry(log);
    ManualClock clock;
    FakeScheduler scheduler(clock);
    CooldownService cooldowns(clock, scheduler);
    FakePermissions permissions;

    int calls = 0;
    registry.bind("spawn", [&calls](CommandInvocation &) {
        ++calls;
        return true;
    });

    FakeSender player;
    player.nodes = {"xxhh_edi.command.spawn"};  // no bypass node
    CHECK(registry.dispatch("spawn", player, {}, permissions, cooldowns, messages));
    CHECK_EQ(calls, 1);
    CHECK(cooldowns.remaining_ms(player.uuid_, "spawn") > 0);

    CHECK(registry.dispatch("spawn", player, {}, permissions, cooldowns, messages));
    CHECK_EQ(calls, 1);  // handler not called again
    CHECK(!player.output.empty());
    CHECK(player.output.back().second.find("wait") != std::string::npos);

    // The bypass permission skips enforcement.
    player.nodes.insert("xxhh_edi.teleport.bypass.cooldown");
    CHECK(registry.dispatch("spawn", player, {}, permissions, cooldowns, messages));
    CHECK_EQ(calls, 2);
}

TEST_CASE(menu_registry_filters_and_orders)
{
    NullLogger log;
    MessagesConfig config;
    MessageService messages(log, config);
    messages.load_builtin_locales();
    DummyForms forms;
    FakePermissions permissions;
    MenuEntryRegistry entries;

    MenuEntry first;
    first.id = "shop";
    first.label = "Shop";
    first.order = 300;
    entries.add(first);
    MenuEntry second;
    second.id = "home";
    second.label = "Homes";
    second.order = 100;
    second.permission = "xxhh_edi.command.home";
    entries.add(second);
    MenuEntry third;
    third.id = "balance";
    third.label = "Balance";
    third.order = 200;
    third.visible = [](const MenuContext &) { return false; };
    entries.add(third);
    entries.add(second);  // replace, not duplicate
    CHECK_EQ(entries.size(), static_cast<std::size_t>(3));

    MenuContext context{PlayerRef{"11111111-1111-4111-8111-111111111111", "Steve"}, messages, forms, permissions};
    std::vector<MenuEntry> visible = entries.visible_entries(context);
    REQUIRE(visible.size() == 1);
    CHECK_EQ(visible[0].id, std::string("shop"));

    permissions.nodes.insert("xxhh_edi.command.home");
    visible = entries.visible_entries(context);
    REQUIRE(visible.size() == 2);
    CHECK_EQ(visible[0].id, std::string("home"));
    CHECK_EQ(visible[1].id, std::string("shop"));

    entries.remove("shop");
    CHECK_EQ(entries.size(), static_cast<std::size_t>(2));
}

TEST_CASE(event_hub_order_and_unsubscribe)
{
    EventHub hub;
    std::vector<int> order;
    const EventToken first = hub.subscribe_join([&order](const JoinEvent &) { order.push_back(1); });
    hub.subscribe_join([&order](const JoinEvent &) {
        order.push_back(2);
        throw std::runtime_error("subscriber failure");
    });
    hub.subscribe_join([&order](const JoinEvent &) { order.push_back(3); });

    JoinEvent event;
    event.player = PlayerRef{"11111111-1111-4111-8111-111111111111", "Steve"};
    hub.dispatch_join(event);
    REQUIRE(order.size() == 3);
    CHECK_EQ(order[0], 1);
    CHECK_EQ(order[2], 3);

    hub.unsubscribe(first);
    order.clear();
    hub.dispatch_join(event);
    REQUIRE(order.size() == 2);
    CHECK_EQ(order[0], 2);

    CHECK_EQ(hub.subscriber_count(), static_cast<std::size_t>(2));
    hub.clear();
    CHECK_EQ(hub.subscriber_count(), static_cast<std::size_t>(0));
}

TEST_CASE(localization_builtin_key_coverage)
{
    const std::string_view en_text = builtin_lang_toml("en_US");
    const std::string_view zh_text = builtin_lang_toml("zh_CN");
    REQUIRE(!en_text.empty());
    REQUIRE(!zh_text.empty());

    TomlDocument en = parse_toml(en_text);
    TomlDocument zh = parse_toml(zh_text);
    REQUIRE(en.ok);
    REQUIRE(zh.ok);
    const TomlValue *en_messages = en.root.find("messages");
    const TomlValue *zh_messages = zh.root.find("messages");
    REQUIRE(en_messages != nullptr);
    REQUIRE(zh_messages != nullptr);

    std::unordered_set<std::string> en_keys;
    std::unordered_set<std::string> zh_keys;
    for (const auto &entry : en_messages->table) {
        en_keys.insert(entry.first);
    }
    for (const auto &entry : zh_messages->table) {
        zh_keys.insert(entry.first);
    }
    CHECK(!en_keys.empty());
    CHECK_EQ(zh_keys.size(), en_keys.size());
    for (const std::string &key : en_keys) {
        CHECK(zh_keys.count(key) != 0);
    }

    // Keys consumed by the feature modules must be present in both locales.
    for (const char *key : {"common.error.no_permission", "economy.balance", "economy.baltop.header",
                            "menu.entry.home", "menu.entry.shop", "menu.balance.line", "shop.title",
                            "shop.item", "shop.buy", "shop.sell", "shop.confirm.title", "warp.list.header"}) {
        CHECK(en_keys.count(key) != 0);
        CHECK(zh_keys.count(key) != 0);
    }

    // Spot-check actual Chinese translations rather than only key presence.
    CHECK_EQ(zh_messages->find("shop.title")->string_value, std::string("商店"));
    CHECK_EQ(zh_messages->find("menu.entry.home")->string_value, std::string("家"));
    CHECK_EQ(zh_messages->find("common.error.no_permission")->string_value,
             std::string("你没有权限这样做。"));
}

TEST_CASE(module_catalog_instantiation)
{
    register_module_factory(ModuleId::suicide, []() -> std::unique_ptr<IModule> {
        return std::make_unique<FakeModule>();
    });
    Config config;
    config.modules.suicide = true;
    config.modules.home = false;
    std::vector<std::unique_ptr<IModule>> modules = instantiate_modules(config);
    REQUIRE(!modules.empty());
    bool found = false;
    for (const std::unique_ptr<IModule> &module : modules) {
        if (module->id() == ModuleId::suicide) {
            found = true;
        }
    }
    CHECK(found);

    config.modules.suicide = false;
    for (const std::unique_ptr<IModule> &module : instantiate_modules(config)) {
        CHECK(module->id() != ModuleId::suicide);
    }
}
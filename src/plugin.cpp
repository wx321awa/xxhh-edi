// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Plugin composition root: lifecycle, configuration, services, module
// bootstrap and the /xedi administrative subcommands.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/adapters.h"
#include "core/registration.h"

#include "edi/core/internal/module_catalog.h"
#include "edi/core/internal/util.h"

namespace {

constexpr std::string_view kPermissionAdminReload = "xxhh_edi.admin.reload";
constexpr std::string_view kPermissionAdminStatus = "xxhh_edi.admin.status";

[[nodiscard]] std::string read_text_file(const std::filesystem::path &path, bool &ok)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        ok = false;
        return {};
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    ok = true;
    return buffer.str();
}

[[nodiscard]] bool write_text_file(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return false;
    }
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(stream);
}

/// SQLite on Windows expects UTF-8 paths; std::filesystem::path::string() is
/// in the ANSI code page, so convert through the UTF-8 form.
[[nodiscard]] std::string path_to_utf8(const std::filesystem::path &path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}

}  // namespace

namespace edi {

class XxhhEdiPlugin : public endstone::Plugin {
public:
    XxhhEdiPlugin() = default;

    void onLoad() override;
    void onEnable() override;
    void onDisable() override;

    bool onCommand(endstone::CommandSender &sender, const endstone::Command &command,
                   const std::vector<std::string> &args) override;

private:
    bool prepare_data_folder();
    bool load_config_file();
    bool open_database();
    void build_services();
    void subscribe_core_events();
    bool initialize_modules();
    void schedule_maintenance();
    void shutdown_all();

    bool handle_xedi(CommandInvocation &invocation);
    Status reload();
    [[nodiscard]] std::string status_text() const;
    void load_language_files();
    void backup_database();
    void purge_transactions();

    [[nodiscard]] endstone::Player *find_player(const Uuid &uuid) const;
    [[nodiscard]] std::string locale_for(const Uuid &uuid) const;

    edi::Config config_{};
    bool config_ok_{false};
    bool ready_{false};
    bool enabling_{false};
    bool disabling_{false};
    std::filesystem::path data_folder_{};

    std::unique_ptr<EndstoneLogger> logger_;
    SteadyClock clock_{};

    std::unique_ptr<SqliteDatabase> db_;
    std::unique_ptr<HomeRepository> homes_;
    std::unique_ptr<WarpRepository> warps_;
    std::unique_ptr<AccountRepository> accounts_;
    std::unique_ptr<TransactionLog> transactions_;
    std::unique_ptr<DeathRepository> deaths_;
    std::unique_ptr<PlayerStateRepository> player_state_;
    std::unique_ptr<ShopRepository> shop_;
    std::unique_ptr<AuditLog> audit_;

    std::unique_ptr<MessageService> messages_;
    std::unique_ptr<CommandRegistry> commands_;
    std::unique_ptr<CooldownService> cooldowns_;
    std::unique_ptr<EventHub> events_;
    std::unique_ptr<MenuEntryRegistry> menu_entries_;
    std::unique_ptr<EndstoneScheduler> tasks_;
    std::unique_ptr<EndstoneWorldAccess> world_;
    std::unique_ptr<EndstonePermissions> permissions_;
    std::unique_ptr<EndstoneFormService> forms_;
    std::unique_ptr<EndstoneEventBus> event_bus_;

    std::vector<std::unique_ptr<IModule>> modules_;
    std::vector<IModule *> initialized_;
};

void XxhhEdiPlugin::onLoad()
{
    getLogger().info("Loading xxhh_edi v{} for Endstone API {}", std::string(kPluginVersion),
                     std::string(kEndstoneApiVersion));
}

bool XxhhEdiPlugin::prepare_data_folder()
{
    data_folder_ = getDataFolder();
    if (data_folder_.empty()) {
        return false;
    }
    std::error_code error;
    std::filesystem::create_directories(data_folder_, error);
    if (error) {
        return false;
    }
    std::filesystem::create_directories(data_folder_ / std::string(kLangFolderName), error);
    std::filesystem::create_directories(data_folder_ / "backups", error);
    return !error;
}

bool XxhhEdiPlugin::load_config_file()
{
    const std::filesystem::path path = data_folder_ / std::string(kConfigFileName);
    if (!std::filesystem::exists(path)) {
        if (!write_text_file(path, default_config_toml())) {
            logger_->error("cannot create default config file: " + path.string());
            return false;
        }
        logger_->info("created default configuration: " + path.string());
    }
    bool read_ok = false;
    const std::string text = read_text_file(path, read_ok);
    if (!read_ok) {
        logger_->error("cannot read configuration: " + path.string());
        return false;
    }
    ConfigLoadResult result = load_config(text, config_);
    for (const std::string &warning : result.warnings) {
        logger_->warning("config: " + warning);
    }
    if (!result.status) {
        logger_->error("configuration rejected: " + result.status.message);
        return false;
    }
    config_ok_ = true;
    return true;
}

bool XxhhEdiPlugin::open_database()
{
    db_ = std::make_unique<SqliteDatabase>(*logger_, config_.storage);
    const std::filesystem::path path = data_folder_ / config_.storage.database_file;
    const Status status = db_->open(path_to_utf8(path));
    if (!status) {
        logger_->error("database unavailable: " + status.message);
        db_.reset();
        return false;
    }
    return true;
}

void XxhhEdiPlugin::load_language_files()
{
    for (const std::string &locale : config_.messages.locales) {
        const std::filesystem::path path =
            data_folder_ / std::string(kLangFolderName) / (locale + std::string(".toml"));
        if (std::filesystem::exists(path)) {
            bool read_ok = false;
            const std::string text = read_text_file(path, read_ok);
            if (!read_ok) {
                logger_->warning("cannot read language file: " + path.string());
                continue;
            }
            std::vector<std::string> warnings;
            messages_->load_locale(locale, text, &warnings);
            for (const std::string &warning : warnings) {
                logger_->warning("lang: " + warning);
            }
            continue;
        }
        const std::string_view builtin = builtin_lang_toml(locale);
        if (!builtin.empty() && !std::filesystem::exists(path)) {
            if (write_text_file(path, builtin)) {
                logger_->info("created language file: " + path.string());
            }
        }
    }
}

void XxhhEdiPlugin::build_services()
{
    homes_ = std::make_unique<HomeRepository>(*db_);
    warps_ = std::make_unique<WarpRepository>(*db_);
    accounts_ =
        std::make_unique<AccountRepository>(*db_, config_.economy.allow_negative, config_.economy.max_balance);
    transactions_ = std::make_unique<TransactionLog>(*db_);
    deaths_ = std::make_unique<DeathRepository>(*db_);
    player_state_ = std::make_unique<PlayerStateRepository>(*db_);
    shop_ = std::make_unique<ShopRepository>(*db_);
    audit_ = std::make_unique<AuditLog>(*db_);

    messages_ = std::make_unique<MessageService>(*logger_, config_.messages);
    messages_->load_builtin_locales();
    load_language_files();
    messages_->set_locale_resolver([this](const Uuid &uuid) { return locale_for(uuid); });
    messages_->set_player_sender([this](const Uuid &uuid, std::string_view text, bool error) {
        if (endstone::Player *player = find_player(uuid)) {
            const endstone::Message message = std::string(text);
            if (error) {
                player->sendErrorMessage(message);
            }
            else {
                player->sendMessage(message);
            }
        }
    });
    messages_->set_broadcast_sink([this](std::string_view text) {
        getServer().broadcastMessage(endstone::Message(std::string(text)));
    });
    messages_->set_console_sink([this](std::string_view text, bool error) {
        if (error) {
            logger_->error(text);
        }
        else {
            logger_->info(text);
        }
    });

    commands_ = std::make_unique<CommandRegistry>(*logger_);
    events_ = std::make_unique<EventHub>();
    events_->set_logger(logger_.get());
    menu_entries_ = std::make_unique<MenuEntryRegistry>();
    tasks_ = std::make_unique<EndstoneScheduler>(*this, getServer());
    cooldowns_ = std::make_unique<CooldownService>(clock_, *tasks_);
    world_ = std::make_unique<EndstoneWorldAccess>(getServer(), *player_state_, *logger_);
    permissions_ = std::make_unique<EndstonePermissions>(getServer());
    forms_ = std::make_unique<EndstoneFormService>(getServer(), clock_, *logger_);
    event_bus_ = std::make_unique<EndstoneEventBus>(*this, *events_, *logger_);
}

std::string XxhhEdiPlugin::locale_for(const Uuid &uuid) const
{
    Outcome<AccountRecord> account = accounts_->get(uuid);
    return account ? account.value.locale : std::string();
}

endstone::Player *XxhhEdiPlugin::find_player(const Uuid &uuid) const
{
    endstone::UUID id{};
    if (!to_endstone_uuid(uuid, id)) {
        return nullptr;
    }
    return getServer().getPlayer(id);
}

void XxhhEdiPlugin::subscribe_core_events()
{
    event_bus_->subscribe_join([this](const JoinEvent &event) {
        Outcome<AccountRecord> account =
            accounts_->get_or_create(event.player, config_.economy.starting_balance);
        if (!account) {
            logger_->warning("could not create account for " + event.player.name + ": " + account.status.message);
            return;
        }
        if (account.value.locale.empty()) {
            accounts_->touch_login(event.player.uuid, event.player.name, config_.messages.default_locale, event.at);
        }
        else {
            accounts_->touch_login(event.player.uuid, event.player.name, account.value.locale, event.at);
        }
    });

    event_bus_->subscribe_quit([this](const QuitEvent &event) {
        Outcome<AccountRecord> account = accounts_->get(event.player.uuid);
        if (account) {
            accounts_->touch_login(event.player.uuid, event.player.name, account.value.locale, event.at);
        }
        cooldowns_->on_player_gone(event.player.uuid);
        forms_->forget(event.player.uuid);
    });

    event_bus_->subscribe_death([this](const DeathEvent &event) {
        DeathRecord record;
        record.uuid = event.player.uuid;
        record.name = event.player.name;
        record.position = event.position;
        record.cause = event.cause.empty() ? std::string("unknown") : event.cause;
        record.killer_uuid = event.killer.uuid;
        record.killer_name = event.killer.name;
        record.at = event.at;
        const Status stored = deaths_->record(record);
        if (!stored) {
            logger_->warning("could not record death: " + stored.message);
        }

        PlayerStateRecord state;
        state.uuid = event.player.uuid;
        state.back_kind = BackKind::death;
        state.back_position = event.position;
        state.back_at = event.at;
        state.updated_at = event.at;
        const Status back = player_state_->record_back(state);
        if (!back) {
            logger_->debug("could not store death back position: " + back.message);
        }
        cooldowns_->cancel_warmup(event.player.uuid, "death");
    });

    event_bus_->subscribe_move([this](const MoveEvent &event) {
        if (!cooldowns_->is_warming_up(event.player.uuid)) {
            return;
        }
        cooldowns_->on_player_move(event.player.uuid, event.to, config_.teleport.warmup_move_tolerance);
    });

    event_bus_->subscribe_teleport([](const TeleportEvent &) {
        // /back state is recorded by EndstoneWorldAccess::teleport(); this
        // subscription exists so modules can observe teleports in order.
    });
}

bool XxhhEdiPlugin::initialize_modules()
{
    modules_ = instantiate_modules(config_);
    if (modules_.empty()) {
        logger_->info("no feature modules linked into this build");
        return true;
    }
    ModuleContext context{config_,          *logger_,      clock_,
                          *db_,             *homes_,       *warps_,
                          *accounts_,       *transactions_, *deaths_,
                          *player_state_,   *shop_,         *audit_,
                          *commands_,       *event_bus_,    *forms_,
                          *messages_,       *cooldowns_,    *tasks_,
                          *world_,          *permissions_,  *menu_entries_};
    for (std::unique_ptr<IModule> &module : modules_) {
        const Status status = module->initialize(context);
        if (!status) {
            logger_->error("module " + std::string(module->name()) + " failed to initialize: " + status.message);
            return false;
        }
        initialized_.push_back(module.get());
        logger_->info("module initialized: " + std::string(module->name()));
    }
    return true;
}

void XxhhEdiPlugin::schedule_maintenance()
{
    if (config_.storage.backup_interval_minutes > 0) {
        const std::uint32_t period = config_.storage.backup_interval_minutes * 60U;
        tasks_->run_timer(60U * 1000U, period * 1000U, [this]() {
            if (ready_ && !disabling_) {
                backup_database();
            }
        });
    }
    if (config_.storage.transaction_retention_days > 0) {
        tasks_->run_timer(5U * 60U * 1000U, 60U * 60U * 1000U, [this]() {
            if (ready_ && !disabling_) {
                purge_transactions();
            }
        });
    }
}

void XxhhEdiPlugin::backup_database()
{
    if (!db_ || !db_->is_open()) {
        return;
    }
    const std::filesystem::path folder = data_folder_ / "backups";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::string name = "xxhh_edi-" + std::to_string(system_now_ms()) + ".db";
    const std::filesystem::path target = folder / name;
    const Status status = db_->backup_to(path_to_utf8(target));
    if (!status) {
        logger_->warning("database backup failed: " + status.message);
        return;
    }
    logger_->info("database backup written: " + target.string());
    std::vector<std::filesystem::path> snapshots;
    for (const auto &entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.is_regular_file() && entry.path().extension() == ".db") {
            snapshots.push_back(entry.path());
        }
    }
    std::sort(snapshots.begin(), snapshots.end());
    while (static_cast<int>(snapshots.size()) > config_.storage.backup_keep) {
        std::filesystem::remove(snapshots.front(), error);
        snapshots.erase(snapshots.begin());
    }
}

void XxhhEdiPlugin::purge_transactions()
{
    if (!db_ || !db_->is_open()) {
        return;
    }
    const Timestamp cutoff =
        system_now_ms() - static_cast<Timestamp>(config_.storage.transaction_retention_days) * 24 * 60 * 60 * 1000;
    Outcome<int> removed = transactions_->purge_before(cutoff);
    if (removed && removed.value > 0) {
        logger_->info("purged " + std::to_string(removed.value) + " old transaction(s)");
    }
}

void XxhhEdiPlugin::onEnable()
{
    if (enabling_ || ready_) {
        return;
    }
    enabling_ = true;
    const auto started = std::chrono::steady_clock::now();
    logger_ = std::make_unique<EndstoneLogger>(getLogger());

    const auto fail = [this]() {
        logger_->error("xxhh_edi enable aborted; see the messages above");
        shutdown_all();
        enabling_ = false;
    };

    if (!prepare_data_folder()) {
        logger_->error("plugin data folder is not available");
        fail();
        return;
    }
    if (!load_config_file()) {
        fail();
        return;
    }
    if (!open_database()) {
        fail();
        return;
    }
    build_services();
    subscribe_core_events();
    commands_->bind(kMainCommand, [this](CommandInvocation &invocation) { return handle_xedi(invocation); });

    if (!initialize_modules()) {
        fail();
        return;
    }
    schedule_maintenance();
    ready_ = true;
    enabling_ = false;
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    logger_->info("xxhh_edi enabled in " + std::to_string(elapsed) + " ms (schema " + std::to_string(db_->schema_version()) +
                  ", " + std::to_string(modules_.size()) + " module(s), " + std::to_string(commands_->bound_count()) +
                  " command handler(s))");
}

void XxhhEdiPlugin::onDisable()
{
    if (disabling_) {
        return;
    }
    disabling_ = true;
    ready_ = false;
    const auto started = std::chrono::steady_clock::now();
    shutdown_all();
    if (logger_) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        logger_->info("xxhh_edi disabled in " + std::to_string(elapsed) + " ms");
    }
}

void XxhhEdiPlugin::shutdown_all()
{
    // Close form sessions before destroying modules: every form handler
    // captures the module that opened it, so a late submission after
    // modules_.clear() would call into freed memory.
    if (forms_) {
        forms_->forget_all();
    }
    for (auto it = initialized_.rbegin(); it != initialized_.rend(); ++it) {
        try {
            (*it)->shutdown();
        }
        catch (const std::exception &e) {
            logger_->error("module shutdown threw: " + std::string(e.what()));
        }
        catch (...) {
            logger_->error("module shutdown threw an unknown exception");
        }
    }
    initialized_.clear();
    modules_.clear();

    try {
        getServer().getScheduler().cancelTasks(*this);
    }
    catch (...) {
        // The scheduler may already be shutting down.
    }
    if (cooldowns_) {
        cooldowns_->clear_all();
    }
    if (events_) {
        events_->clear();
    }
    if (menu_entries_) {
        menu_entries_->clear();
    }
    if (db_) {
        if (db_->is_open()) {
            db_->checkpoint();
            db_->close();
        }
        db_.reset();
    }
    event_bus_.reset();
    forms_.reset();
    permissions_.reset();
    world_.reset();
    tasks_.reset();
    cooldowns_.reset();
    menu_entries_.reset();
    events_.reset();
    commands_.reset();
    messages_.reset();
    audit_.reset();
    shop_.reset();
    player_state_.reset();
    deaths_.reset();
    transactions_.reset();
    accounts_.reset();
    warps_.reset();
    homes_.reset();
    logger_.reset();
}

bool XxhhEdiPlugin::onCommand(endstone::CommandSender &sender, const endstone::Command &command,
                              const std::vector<std::string> &args)
{
    if (!ready_ || disabling_ || !commands_) {
        return false;
    }
    EndstoneSender adapter(sender);
    try {
        return commands_->dispatch(command.getName(), adapter, args, *permissions_, *cooldowns_, *messages_);
    }
    catch (const std::exception &e) {
        logger_->error("command dispatch failed: " + std::string(e.what()));
        return false;
    }
}

bool XxhhEdiPlugin::handle_xedi(CommandInvocation &invocation)
{
    ISender &sender = invocation.sender;
    std::string sub;
    if (!invocation.args.empty()) {
        sub = to_lower(invocation.args.front());
    }

    const auto help = [&sender]() {
        sender.send_message("xxhh_edi " + std::string(kPluginVersion) + " commands:");
        for (const CommandSpec &spec : kCommands) {
            sender.send_message(std::string(spec.usage) + " - " + std::string(spec.description));
        }
        return true;
    };

    if (invocation.args.empty()) {
        if (endstone::Player *player = sender.as_player()) {
            if (player->performCommand("menu")) {
                return true;
            }
        }
        return help();
    }
    if (sub == "help") {
        return help();
    }
    if (sub == "reload") {
        if (!sender.has_permission(kPermissionAdminReload)) {
            sender.send_error(messages_->translate("common.error.no_permission", {}, locale_for(sender.uuid())));
            return false;
        }
        const Status status = reload();
        if (!status) {
            sender.send_error("Reload failed: " + status.message);
            return false;
        }
        sender.send_message("xxhh_edi configuration and languages reloaded.");
        return true;
    }
    if (sub == "status") {
        if (!sender.has_permission(kPermissionAdminStatus)) {
            sender.send_error(messages_->translate("common.error.no_permission", {}, locale_for(sender.uuid())));
            return false;
        }
        sender.send_message(status_text());
        return true;
    }
    sender.send_error("Unknown subcommand. " + std::string(kCommands[0].usage));
    return false;
}

Status XxhhEdiPlugin::reload()
{
    const std::filesystem::path path = data_folder_ / std::string(kConfigFileName);
    bool read_ok = false;
    const std::string text = read_text_file(path, read_ok);
    if (!read_ok) {
        return Status::failure(StatusCode::internal_error, "cannot read " + path.string());
    }
    Config candidate;
    ConfigLoadResult result = load_config(text, candidate);
    if (!result.status) {
        for (const std::string &warning : result.warnings) {
            logger_->warning("config: " + warning);
        }
        return result.status;
    }
    for (const std::string &warning : result.warnings) {
        logger_->warning("config: " + warning);
    }
    const bool storage_changed = candidate.storage.database_file != config_.storage.database_file ||
                                 candidate.storage.wal != config_.storage.wal ||
                                 candidate.storage.busy_timeout_ms != config_.storage.busy_timeout_ms;
    const bool modules_changed = candidate.modules.teleport != config_.modules.teleport ||
                                 candidate.modules.home != config_.modules.home ||
                                 candidate.modules.economy != config_.modules.economy ||
                                 candidate.modules.shop != config_.modules.shop ||
                                 candidate.modules.menu != config_.modules.menu ||
                                 candidate.modules.suicide != config_.modules.suicide;
    if (storage_changed) {
        logger_->warning("storage.* changes require a server restart and were not applied");
    }
    if (modules_changed) {
        logger_->warning("modules.* changes require a server restart and were not applied");
    }
    config_ = candidate;
    accounts_->set_limits(config_.economy.allow_negative, config_.economy.max_balance);
    messages_->set_config(config_.messages);
    messages_->clear();
    messages_->load_builtin_locales();
    load_language_files();
    return Status::success();
}

std::string XxhhEdiPlugin::status_text() const
{
    std::string text = "xxhh_edi " + std::string(kPluginVersion);
    text += " | schema=" + std::to_string(db_ ? db_->schema_version() : 0);
    if (accounts_) {
        Outcome<int> accounts = accounts_->count_accounts();
        text += " | accounts=" + std::to_string(accounts ? accounts.value : -1);
    }
    if (warps_) {
        Outcome<std::vector<WarpRecord>> warps = warps_->list();
        text += " | warps=" + std::to_string(warps ? static_cast<int>(warps.value.size()) : -1);
    }
    if (deaths_) {
        text += " | modules=" + std::to_string(modules_.size());
    }
    text += " | commands=" + std::to_string(commands_ ? commands_->bound_count() : 0) + "/" +
            std::to_string(commands_ ? commands_->command_count() : 0);
    if (db_) {
        const Status integrity = const_cast<SqliteDatabase &>(*db_).integrity_check();
        text += std::string(" | integrity=") + (integrity ? "ok" : integrity.message);
    }
    return text;
}

}  // namespace edi

ENDSTONE_PLUGIN("xxhh_edi", "0.1.0", edi::XxhhEdiPlugin)
{
    description = "Teleport, homes/warps, economy, shop, /suicide and the clock menu.";
    authors = {"xxhh"};
    prefix = "xxhh_edi";
    load = endstone::PluginLoadOrder::PostWorld;
    edi::detail::describe_plugin(*this);
}
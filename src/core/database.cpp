// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// SQLite persistence: connection, PRAGMAs, forward-only migration v1 and the
// repositories declared in edi/core/database.h. The amalgamation header is only
// included here, as required by docs/architecture.md section 8.2.

#include "edi/core/internal/runtime.h"

#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>

#include "sqlite3.h"

#include "edi/core/internal/util.h"

namespace edi {
namespace {

constexpr char kDdl[] = R"SQL(
CREATE TABLE IF NOT EXISTS meta (
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
) STRICT;

CREATE TABLE IF NOT EXISTS players (
  uuid       TEXT PRIMARY KEY,
  name       TEXT NOT NULL,
  locale     TEXT NOT NULL DEFAULT 'en_US',
  balance    INTEGER NOT NULL DEFAULT 0 CHECK (balance >= 0),
  first_seen INTEGER NOT NULL,
  last_seen  INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
) STRICT;
CREATE INDEX IF NOT EXISTS players_name_idx ON players (name COLLATE NOCASE);
CREATE INDEX IF NOT EXISTS players_balance_idx ON players (balance DESC, uuid);

CREATE TABLE IF NOT EXISTS homes (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  owner_uuid TEXT NOT NULL REFERENCES players(uuid) ON DELETE CASCADE,
  name       TEXT NOT NULL COLLATE NOCASE,
  dimension  TEXT NOT NULL,
  x          REAL NOT NULL,
  y          REAL NOT NULL,
  z          REAL NOT NULL,
  yaw        REAL NOT NULL DEFAULT 0,
  pitch      REAL NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  UNIQUE (owner_uuid, name)
) STRICT;
CREATE INDEX IF NOT EXISTS homes_owner_idx ON homes (owner_uuid, name);

CREATE TABLE IF NOT EXISTS warps (
  name       TEXT PRIMARY KEY COLLATE NOCASE,
  dimension  TEXT NOT NULL,
  x          REAL NOT NULL,
  y          REAL NOT NULL,
  z          REAL NOT NULL,
  yaw        REAL NOT NULL DEFAULT 0,
  pitch      REAL NOT NULL DEFAULT 0,
  created_by TEXT,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE IF NOT EXISTS economy_transactions (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  at            INTEGER NOT NULL,
  uuid          TEXT NOT NULL,
  delta         INTEGER NOT NULL,
  balance_after INTEGER NOT NULL,
  reason        TEXT NOT NULL,
  counterparty  TEXT,
  ref           TEXT,
  detail        TEXT
) STRICT;
CREATE INDEX IF NOT EXISTS economy_tx_uuid_at_idx ON economy_transactions (uuid, at DESC);
CREATE UNIQUE INDEX IF NOT EXISTS economy_tx_ref_uuid_idx ON economy_transactions (ref, uuid) WHERE ref IS NOT NULL;

CREATE TABLE IF NOT EXISTS deaths (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  uuid        TEXT NOT NULL,
  name        TEXT NOT NULL,
  dimension   TEXT NOT NULL,
  x           REAL NOT NULL,
  y           REAL NOT NULL,
  z           REAL NOT NULL,
  yaw         REAL NOT NULL DEFAULT 0,
  pitch       REAL NOT NULL DEFAULT 0,
  cause       TEXT NOT NULL,
  killer_uuid TEXT,
  killer_name TEXT,
  message     TEXT,
  at          INTEGER NOT NULL
) STRICT;
CREATE INDEX IF NOT EXISTS deaths_uuid_at_idx ON deaths (uuid, at DESC);

CREATE TABLE IF NOT EXISTS player_state (
  uuid       TEXT PRIMARY KEY REFERENCES players(uuid) ON DELETE CASCADE,
  back_kind  TEXT NOT NULL CHECK (back_kind IN ('death', 'teleport')),
  dimension  TEXT NOT NULL,
  x          REAL NOT NULL,
  y          REAL NOT NULL,
  z          REAL NOT NULL,
  yaw        REAL NOT NULL DEFAULT 0,
  pitch      REAL NOT NULL DEFAULT 0,
  back_at    INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE IF NOT EXISTS shop_stock (
  item_id    TEXT PRIMARY KEY,
  stock      INTEGER NOT NULL CHECK (stock >= 0),
  updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE IF NOT EXISTS shop_ledger (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  at            INTEGER NOT NULL,
  uuid          TEXT NOT NULL,
  item_id       TEXT NOT NULL,
  direction     TEXT NOT NULL CHECK (direction IN ('buy', 'sell')),
  quantity      INTEGER NOT NULL CHECK (quantity > 0),
  unit_price    INTEGER NOT NULL,
  total         INTEGER NOT NULL,
  stock_after   INTEGER NOT NULL,
  balance_after INTEGER NOT NULL
) STRICT;
CREATE INDEX IF NOT EXISTS shop_ledger_item_at_idx ON shop_ledger (item_id, at DESC);
CREATE INDEX IF NOT EXISTS shop_ledger_uuid_at_idx ON shop_ledger (uuid, at DESC);

CREATE TABLE IF NOT EXISTS audit_log (
  id     INTEGER PRIMARY KEY AUTOINCREMENT,
  at     INTEGER NOT NULL,
  actor  TEXT NOT NULL,
  action TEXT NOT NULL,
  target TEXT,
  detail TEXT
) STRICT;
)SQL";

[[nodiscard]] Status failure(StatusCode code, std::string message)
{
    return Status::failure(code, std::move(message));
}

[[nodiscard]] std::string sqlite_message(sqlite3 *db)
{
    return db ? std::string(sqlite3_errmsg(db)) : std::string("sqlite connection is not open");
}

class Statement {
public:
    Statement() = default;
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;
    ~Statement()
    {
        if (stmt_) {
            sqlite3_finalize(stmt_);
        }
    }

    [[nodiscard]] bool prepare(sqlite3 *db, std::string_view sql, std::string &error)
    {
        const int rc = sqlite3_prepare_v2(db, sql.data(), static_cast<int>(sql.size()), &stmt_, nullptr);
        if (rc != SQLITE_OK) {
            error = sqlite_message(db);
            return false;
        }
        return true;
    }

    [[nodiscard]] sqlite3_stmt *get() const noexcept { return stmt_; }
    [[nodiscard]] bool valid() const noexcept { return stmt_ != nullptr; }

    [[nodiscard]] int step()
    {
        const int rc = sqlite3_step(stmt_);
        return rc;
    }

private:
    sqlite3_stmt *stmt_{nullptr};
};

void bind_text(sqlite3_stmt *stmt, int index, std::string_view value)
{
    sqlite3_bind_text(stmt, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
}

void bind_optional_text(sqlite3_stmt *stmt, int index, std::string_view value)
{
    if (value.empty()) {
        sqlite3_bind_null(stmt, index);
    }
    else {
        bind_text(stmt, index, value);
    }
}

void bind_i64(sqlite3_stmt *stmt, int index, std::int64_t value)
{
    sqlite3_bind_int64(stmt, index, value);
}

void bind_int(sqlite3_stmt *stmt, int index, int value)
{
    sqlite3_bind_int(stmt, index, value);
}

void bind_double(sqlite3_stmt *stmt, int index, double value)
{
    sqlite3_bind_double(stmt, index, value);
}

[[nodiscard]] std::string column_text(sqlite3_stmt *stmt, int index)
{
    const unsigned char *text = sqlite3_column_text(stmt, index);
    if (!text) {
        return std::string();
    }
    const int size = sqlite3_column_bytes(stmt, index);
    return std::string(reinterpret_cast<const char *>(text), static_cast<std::size_t>(size));
}

[[nodiscard]] std::int64_t column_i64(sqlite3_stmt *stmt, int index)
{
    return sqlite3_column_int64(stmt, index);
}

[[nodiscard]] int column_int(sqlite3_stmt *stmt, int index)
{
    return sqlite3_column_int(stmt, index);
}

[[nodiscard]] double column_double(sqlite3_stmt *stmt, int index)
{
    return sqlite3_column_double(stmt, index);
}

[[nodiscard]] bool exec_sql(sqlite3 *db, std::string_view sql, std::string &error)
{
    const std::string copy(sql);
    char *message = nullptr;
    const int rc = sqlite3_exec(db, copy.c_str(), nullptr, nullptr, &message);
    if (rc != SQLITE_OK) {
        error = message ? std::string(message) : sqlite_message(db);
        if (message) {
            sqlite3_free(message);
        }
        return false;
    }
    if (message) {
        sqlite3_free(message);
    }
    return true;
}

[[nodiscard]] bool select_account(sqlite3 *db, const Uuid &uuid, AccountRecord &out, Status &status)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db, "SELECT uuid, name, locale, balance, first_seen, last_seen FROM players WHERE uuid = ?", error)) {
        status = failure(StatusCode::internal_error, "players select failed: " + error);
        return false;
    }
    bind_text(stmt.get(), 1, uuid);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        out.uuid = column_text(stmt.get(), 0);
        out.name = column_text(stmt.get(), 1);
        out.locale = column_text(stmt.get(), 2);
        out.balance = column_i64(stmt.get(), 3);
        out.first_seen = column_i64(stmt.get(), 4);
        out.last_seen = column_i64(stmt.get(), 5);
        return true;
    }
    if (rc == SQLITE_DONE) {
        status = failure(StatusCode::not_found, "account does not exist: " + uuid);
        return false;
    }
    status = failure(StatusCode::internal_error, "players select failed: " + sqlite_message(db));
    return false;
}

template <typename T>
[[nodiscard]] Outcome<T> failed_outcome(Status status)
{
    Outcome<T> out;
    out.status = std::move(status);
    return out;
}

[[nodiscard]] Status check_write(sqlite3 *db, int rc, std::string_view context)
{
    if (rc == SQLITE_DONE || rc == SQLITE_OK) {
        return Status::success();
    }
    return failure(StatusCode::internal_error, std::string(context) + ": " + sqlite_message(db));
}

constexpr std::string_view kBackKindDeath = "death";
constexpr std::string_view kBackKindTeleport = "teleport";

[[nodiscard]] std::string_view back_kind_text(BackKind kind)
{
    return kind == BackKind::death ? kBackKindDeath : kBackKindTeleport;
}

[[nodiscard]] BackKind parse_back_kind(std::string_view text)
{
    return text == kBackKindDeath ? BackKind::death : BackKind::teleport;
}

}  // namespace

// ---------------------------------------------------------------------------
// SqliteDatabase
// ---------------------------------------------------------------------------

SqliteDatabase::SqliteDatabase(ILogger &log, const StorageConfig &storage) : log_(log), storage_(storage)
{
}

SqliteDatabase::~SqliteDatabase()
{
    close();
}

Status SqliteDatabase::open(std::string_view file_path)
{
    close();
    const std::string path(file_path);
    const int rc = sqlite3_open_v2(path.c_str(), &db_,
                                   SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        last_error_ = db_ ? sqlite_message(db_) : "sqlite3_open_v2 failed";
        if (db_) {
            sqlite3_close_v2(db_);
            db_ = nullptr;
        }
        return failure(StatusCode::internal_error, "cannot open database " + path + ": " + last_error_);
    }
    sqlite3_extended_result_codes(db_, 1);

    Status status = apply_pragmas();
    if (!status) {
        close();
        return status;
    }

    int version = 0;
    {
        Statement stmt;
        std::string error;
        if (!stmt.prepare(db_, "PRAGMA user_version", error)) {
            status = failure(StatusCode::internal_error, "PRAGMA user_version failed: " + error);
            close();
            return status;
        }
        if (stmt.step() == SQLITE_ROW) {
            version = column_int(stmt.get(), 0);
        }
    }
    if (version == 0) {
        status = migrate();
        if (!status) {
            close();
            return status;
        }
    }
    else if (version != kSchemaVersion) {
        status = failure(StatusCode::internal_error,
                         "database schema " + std::to_string(version) + " is not supported (expected " +
                             std::to_string(kSchemaVersion) + ")");
        close();
        return status;
    }
    schema_version_ = kSchemaVersion;

    {
        Statement stmt;
        std::string error;
        if (stmt.prepare(db_, "INSERT OR REPLACE INTO meta (key, value) VALUES ('plugin_version', ?)", error)) {
            bind_text(stmt.get(), 1, kPluginVersion);
            (void)stmt.step();
        }
    }

    if (storage_.integrity_check_on_start) {
        status = integrity_check();
        if (!status) {
            close();
            return status;
        }
    }
    log_.debug("SQLite database ready: " + path + " (schema " + std::to_string(schema_version_) + ")");
    return Status::success();
}

Status SqliteDatabase::apply_pragmas()
{
    std::string error;
    const auto run = [&](std::string_view sql) -> bool { return exec_sql(db_, sql, error); };

    if (!run(storage_.wal ? "PRAGMA journal_mode = WAL" : "PRAGMA journal_mode = DELETE")) {
        return failure(StatusCode::internal_error, "PRAGMA journal_mode failed: " + error);
    }
    if (!run("PRAGMA synchronous = NORMAL")) {
        return failure(StatusCode::internal_error, "PRAGMA synchronous failed: " + error);
    }
    if (!run("PRAGMA foreign_keys = ON")) {
        return failure(StatusCode::internal_error, "PRAGMA foreign_keys failed: " + error);
    }
    sqlite3_busy_timeout(db_, static_cast<int>(storage_.busy_timeout_ms));
    if (!run("PRAGMA temp_store = MEMORY")) {
        return failure(StatusCode::internal_error, "PRAGMA temp_store failed: " + error);
    }
    if (storage_.wal && !run("PRAGMA wal_autocheckpoint = 1000")) {
        return failure(StatusCode::internal_error, "PRAGMA wal_autocheckpoint failed: " + error);
    }
    return Status::success();
}

Status SqliteDatabase::migrate()
{
    Status status = transaction([&]() -> Status {
        std::string error;
        if (!exec_sql(db_, kDdl, error)) {
            return failure(StatusCode::internal_error, "schema migration failed: " + error);
        }
        if (!exec_sql(db_, "PRAGMA user_version = 1", error)) {
            return failure(StatusCode::internal_error, "cannot store schema version: " + error);
        }
        Statement stmt;
        if (!stmt.prepare(db_, "INSERT OR REPLACE INTO meta (key, value) VALUES (?, ?)", error)) {
            return failure(StatusCode::internal_error, "meta insert failed: " + error);
        }
        const auto put = [&](std::string_view key, std::string_view value) {
            sqlite3_reset(stmt.get());
            bind_text(stmt.get(), 1, key);
            bind_text(stmt.get(), 2, value);
            (void)stmt.step();
        };
        const std::string now = std::to_string(system_now_ms());
        put("schema_version", std::to_string(kSchemaVersion));
        put("plugin_version", std::string(kPluginVersion));
        put("created_at", now);
        put("currency_name", "Coins");
        return Status::success();
    });
    if (!status) {
        return status;
    }
    log_.info("SQLite schema migrated to version " + std::to_string(kSchemaVersion));
    return Status::success();
}

void SqliteDatabase::close()
{
    if (!db_) {
        return;
    }
    if (transaction_depth_ > 0) {
        std::string ignored;
        (void)exec_sql(db_, "ROLLBACK", ignored);
        transaction_depth_ = 0;
    }
    // Best effort WAL checkpoint before the connection goes away.
    std::string ignored;
    (void)exec_sql(db_, "PRAGMA wal_checkpoint(TRUNCATE)", ignored);
    sqlite3_close_v2(db_);
    db_ = nullptr;
}

bool SqliteDatabase::is_open() const
{
    return db_ != nullptr;
}

int SqliteDatabase::schema_version() const
{
    return schema_version_;
}

Status SqliteDatabase::transaction(const std::function<Status()> &body)
{
    if (!db_) {
        return failure(StatusCode::internal_error, "database is not open");
    }
    if (!body) {
        return Status::success();
    }

    const bool outer = transaction_depth_ == 0;
    int savepoint = 0;
    std::string error;
    if (outer) {
        if (!exec_sql(db_, "BEGIN IMMEDIATE", error)) {
            return failure(StatusCode::internal_error, "BEGIN IMMEDIATE failed: " + error);
        }
    }
    else {
        savepoint = ++savepoint_seq_;
        if (!exec_sql(db_, "SAVEPOINT edi_sp_" + std::to_string(savepoint), error)) {
            return failure(StatusCode::internal_error, "SAVEPOINT failed: " + error);
        }
    }
    ++transaction_depth_;

    Status status;
    try {
        status = body();
    }
    catch (const std::exception &e) {
        status = failure(StatusCode::internal_error, e.what());
    }
    catch (...) {
        status = failure(StatusCode::internal_error, "unknown exception inside transaction");
    }

    --transaction_depth_;
    if (status.ok()) {
        if (outer) {
            if (!exec_sql(db_, "COMMIT", error)) {
                std::string ignored;
                (void)exec_sql(db_, "ROLLBACK", ignored);
                return failure(StatusCode::internal_error, "COMMIT failed: " + error);
            }
        }
        else {
            std::string ignored;
            (void)exec_sql(db_, "RELEASE SAVEPOINT edi_sp_" + std::to_string(savepoint), ignored);
        }
        return status;
    }

    if (outer) {
        std::string ignored;
        (void)exec_sql(db_, "ROLLBACK", ignored);
    }
    else {
        std::string ignored;
        (void)exec_sql(db_, "ROLLBACK TO SAVEPOINT edi_sp_" + std::to_string(savepoint), ignored);
        (void)exec_sql(db_, "RELEASE SAVEPOINT edi_sp_" + std::to_string(savepoint), ignored);
    }
    return status;
}

Status SqliteDatabase::integrity_check()
{
    if (!db_) {
        return failure(StatusCode::internal_error, "database is not open");
    }
    {
        Statement stmt;
        std::string error;
        if (!stmt.prepare(db_, "PRAGMA quick_check", error)) {
            return failure(StatusCode::internal_error, "quick_check failed: " + error);
        }
        int rc = SQLITE_ROW;
        while ((rc = stmt.step()) == SQLITE_ROW) {
            const std::string row = column_text(stmt.get(), 0);
            if (row != "ok") {
                return failure(StatusCode::internal_error, "quick_check: " + row);
            }
        }
        if (rc != SQLITE_DONE) {
            return failure(StatusCode::internal_error, "quick_check failed: " + sqlite_message(db_));
        }
    }
    std::string details;
    if (foreign_key_check(details)) {
        return Status::success();
    }
    return failure(StatusCode::internal_error, "foreign_key_check: " + details);
}

bool SqliteDatabase::foreign_key_check(std::string &details)
{
    if (!db_) {
        details = "database is not open";
        return false;
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_, "PRAGMA foreign_key_check", error)) {
        details = error;
        return false;
    }
    int rc = SQLITE_ROW;
    std::string collected;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        collected += "table=" + column_text(stmt.get(), 0) + " rowid=" + column_text(stmt.get(), 1) + "; ";
    }
    if (rc != SQLITE_DONE) {
        details = sqlite_message(db_);
        return false;
    }
    details = std::move(collected);
    return details.empty();
}

Status SqliteDatabase::checkpoint()
{
    if (!db_) {
        return failure(StatusCode::internal_error, "database is not open");
    }
    std::string error;
    if (!exec_sql(db_, "PRAGMA wal_checkpoint(TRUNCATE)", error)) {
        return failure(StatusCode::internal_error, "wal_checkpoint failed: " + error);
    }
    return Status::success();
}

Status SqliteDatabase::backup_to(std::string_view destination)
{
    if (!db_) {
        return failure(StatusCode::internal_error, "database is not open");
    }
    if (transaction_depth_ > 0) {
        return failure(StatusCode::invalid_argument, "backup must run outside a transaction");
    }
    const std::string path(destination);
    sqlite3 *dest = nullptr;
    const int open_rc = sqlite3_open_v2(path.c_str(), &dest,
                                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (open_rc != SQLITE_OK) {
        const std::string message = dest ? sqlite_message(dest) : "cannot open backup destination";
        if (dest) {
            sqlite3_close_v2(dest);
        }
        return failure(StatusCode::internal_error, "backup destination: " + message);
    }
    sqlite3_backup *backup = sqlite3_backup_init(dest, "main", db_, "main");
    if (!backup) {
        const std::string message = sqlite_message(dest);
        sqlite3_close_v2(dest);
        return failure(StatusCode::internal_error, "sqlite3_backup_init failed: " + message);
    }
    int rc;
    do {
        rc = sqlite3_backup_step(backup, -1);
        if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
            sqlite3_sleep(50);
        }
    } while (rc == SQLITE_BUSY || rc == SQLITE_LOCKED);
    sqlite3_backup_finish(backup);
    const std::string message = rc == SQLITE_DONE ? std::string() : sqlite_message(dest);
    sqlite3_close_v2(dest);
    if (rc != SQLITE_DONE) {
        return failure(StatusCode::internal_error, "sqlite3_backup failed: " + message);
    }
    return Status::success();
}

std::string SqliteDatabase::last_error() const
{
    return last_error_;
}

int SqliteDatabase::changes() const noexcept
{
    return db_ ? sqlite3_changes(db_) : 0;
}

std::int64_t SqliteDatabase::last_insert_rowid() const noexcept
{
    return db_ ? sqlite3_last_insert_rowid(db_) : 0;
}

Status SqliteDatabase::execute(std::string_view sql)
{
    if (!db_) {
        return failure(StatusCode::internal_error, "database is not open");
    }
    std::string error;
    if (!exec_sql(db_, sql, error)) {
        return failure(StatusCode::internal_error, error);
    }
    return Status::success();
}

// ---------------------------------------------------------------------------
// HomeRepository
// ---------------------------------------------------------------------------

Outcome<std::vector<HomeRecord>> HomeRepository::list(const Uuid &owner_uuid)
{
    Outcome<std::vector<HomeRecord>> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT id, owner_uuid, name, dimension, x, y, z, yaw, pitch, created_at, updated_at "
                      "FROM homes WHERE owner_uuid = ? ORDER BY name COLLATE NOCASE",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, owner_uuid);
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        HomeRecord home;
        home.id = column_i64(stmt.get(), 0);
        home.owner_uuid = column_text(stmt.get(), 1);
        home.name = column_text(stmt.get(), 2);
        home.position.dimension = column_text(stmt.get(), 3);
        home.position.pos.x = column_double(stmt.get(), 4);
        home.position.pos.y = column_double(stmt.get(), 5);
        home.position.pos.z = column_double(stmt.get(), 6);
        home.position.rot.yaw = static_cast<float>(column_double(stmt.get(), 7));
        home.position.rot.pitch = static_cast<float>(column_double(stmt.get(), 8));
        home.created_at = column_i64(stmt.get(), 9);
        home.updated_at = column_i64(stmt.get(), 10);
        out.value.push_back(std::move(home));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

Outcome<HomeRecord> HomeRepository::get(const Uuid &owner_uuid, std::string_view name)
{
    Outcome<HomeRecord> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT id, owner_uuid, name, dimension, x, y, z, yaw, pitch, created_at, updated_at "
                      "FROM homes WHERE owner_uuid = ? AND name = ?",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, owner_uuid);
    bind_text(stmt.get(), 2, name);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        out.value.id = column_i64(stmt.get(), 0);
        out.value.owner_uuid = column_text(stmt.get(), 1);
        out.value.name = column_text(stmt.get(), 2);
        out.value.position.dimension = column_text(stmt.get(), 3);
        out.value.position.pos.x = column_double(stmt.get(), 4);
        out.value.position.pos.y = column_double(stmt.get(), 5);
        out.value.position.pos.z = column_double(stmt.get(), 6);
        out.value.position.rot.yaw = static_cast<float>(column_double(stmt.get(), 7));
        out.value.position.rot.pitch = static_cast<float>(column_double(stmt.get(), 8));
        out.value.created_at = column_i64(stmt.get(), 9);
        out.value.updated_at = column_i64(stmt.get(), 10);
        out.status = Status::success();
        return out;
    }
    if (rc == SQLITE_DONE) {
        out.status = failure(StatusCode::not_found, "home not found: " + std::string(name));
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Outcome<int> HomeRepository::count(const Uuid &owner_uuid)
{
    Outcome<int> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "SELECT COUNT(*) FROM homes WHERE owner_uuid = ?", error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, owner_uuid);
    if (stmt.step() == SQLITE_ROW) {
        out.value = column_int(stmt.get(), 0);
        out.status = Status::success();
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Status HomeRepository::upsert(const HomeRecord &home)
{
    return db_.transaction([&]() -> Status {
        Statement stmt;
        std::string error;
        if (!stmt.prepare(db_.handle(),
                          "INSERT INTO homes (owner_uuid, name, dimension, x, y, z, yaw, pitch, created_at, updated_at) "
                          "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                          "ON CONFLICT(owner_uuid, name) DO UPDATE SET dimension = excluded.dimension, "
                          "x = excluded.x, y = excluded.y, z = excluded.z, yaw = excluded.yaw, "
                          "pitch = excluded.pitch, updated_at = excluded.updated_at",
                          error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_text(stmt.get(), 1, home.owner_uuid);
        bind_text(stmt.get(), 2, home.name);
        bind_text(stmt.get(), 3, home.position.dimension);
        bind_double(stmt.get(), 4, home.position.pos.x);
        bind_double(stmt.get(), 5, home.position.pos.y);
        bind_double(stmt.get(), 6, home.position.pos.z);
        bind_double(stmt.get(), 7, home.position.rot.yaw);
        bind_double(stmt.get(), 8, home.position.rot.pitch);
        bind_i64(stmt.get(), 9, home.created_at);
        bind_i64(stmt.get(), 10, home.updated_at);
        const int rc = stmt.step();
        return check_write(db_.handle(), rc, "home upsert");
    });
}

Status HomeRepository::erase(const Uuid &owner_uuid, std::string_view name)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "DELETE FROM homes WHERE owner_uuid = ? AND name = ?", error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, owner_uuid);
    bind_text(stmt.get(), 2, name);
    const int rc = stmt.step();
    if (rc != SQLITE_DONE) {
        return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    }
    if (sqlite3_changes(db_.handle()) == 0) {
        return failure(StatusCode::not_found, "home not found: " + std::string(name));
    }
    return Status::success();
}

Status HomeRepository::erase_all(const Uuid &owner_uuid)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "DELETE FROM homes WHERE owner_uuid = ?", error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, owner_uuid);
    const int rc = stmt.step();
    return check_write(db_.handle(), rc, "homes delete");
}

// ---------------------------------------------------------------------------
// WarpRepository
// ---------------------------------------------------------------------------

Outcome<std::vector<WarpRecord>> WarpRepository::list()
{
    Outcome<std::vector<WarpRecord>> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT name, dimension, x, y, z, yaw, pitch, created_by, created_at, updated_at "
                      "FROM warps ORDER BY name COLLATE NOCASE",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        WarpRecord warp;
        warp.name = column_text(stmt.get(), 0);
        warp.position.dimension = column_text(stmt.get(), 1);
        warp.position.pos.x = column_double(stmt.get(), 2);
        warp.position.pos.y = column_double(stmt.get(), 3);
        warp.position.pos.z = column_double(stmt.get(), 4);
        warp.position.rot.yaw = static_cast<float>(column_double(stmt.get(), 5));
        warp.position.rot.pitch = static_cast<float>(column_double(stmt.get(), 6));
        warp.created_by = column_text(stmt.get(), 7);
        warp.created_at = column_i64(stmt.get(), 8);
        warp.updated_at = column_i64(stmt.get(), 9);
        out.value.push_back(std::move(warp));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

Outcome<WarpRecord> WarpRepository::get(std::string_view name)
{
    Outcome<WarpRecord> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT name, dimension, x, y, z, yaw, pitch, created_by, created_at, updated_at "
                      "FROM warps WHERE name = ?",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, name);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        out.value.name = column_text(stmt.get(), 0);
        out.value.position.dimension = column_text(stmt.get(), 1);
        out.value.position.pos.x = column_double(stmt.get(), 2);
        out.value.position.pos.y = column_double(stmt.get(), 3);
        out.value.position.pos.z = column_double(stmt.get(), 4);
        out.value.position.rot.yaw = static_cast<float>(column_double(stmt.get(), 5));
        out.value.position.rot.pitch = static_cast<float>(column_double(stmt.get(), 6));
        out.value.created_by = column_text(stmt.get(), 7);
        out.value.created_at = column_i64(stmt.get(), 8);
        out.value.updated_at = column_i64(stmt.get(), 9);
        out.status = Status::success();
        return out;
    }
    if (rc == SQLITE_DONE) {
        out.status = failure(StatusCode::not_found, "warp not found: " + std::string(name));
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Status WarpRepository::upsert(const WarpRecord &warp)
{
    return db_.transaction([&]() -> Status {
        Statement stmt;
        std::string error;
        if (!stmt.prepare(db_.handle(),
                          "INSERT INTO warps (name, dimension, x, y, z, yaw, pitch, created_by, created_at, updated_at) "
                          "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                          "ON CONFLICT(name) DO UPDATE SET dimension = excluded.dimension, x = excluded.x, "
                          "y = excluded.y, z = excluded.z, yaw = excluded.yaw, pitch = excluded.pitch, "
                          "created_by = excluded.created_by, updated_at = excluded.updated_at",
                          error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_text(stmt.get(), 1, warp.name);
        bind_text(stmt.get(), 2, warp.position.dimension);
        bind_double(stmt.get(), 3, warp.position.pos.x);
        bind_double(stmt.get(), 4, warp.position.pos.y);
        bind_double(stmt.get(), 5, warp.position.pos.z);
        bind_double(stmt.get(), 6, warp.position.rot.yaw);
        bind_double(stmt.get(), 7, warp.position.rot.pitch);
        bind_optional_text(stmt.get(), 8, warp.created_by);
        bind_i64(stmt.get(), 9, warp.created_at);
        bind_i64(stmt.get(), 10, warp.updated_at);
        const int rc = stmt.step();
        return check_write(db_.handle(), rc, "warp upsert");
    });
}

Status WarpRepository::erase(std::string_view name)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "DELETE FROM warps WHERE name = ?", error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, name);
    const int rc = stmt.step();
    if (rc != SQLITE_DONE) {
        return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    }
    if (sqlite3_changes(db_.handle()) == 0) {
        return failure(StatusCode::not_found, "warp not found: " + std::string(name));
    }
    return Status::success();
}

// ---------------------------------------------------------------------------
// AccountRepository
// ---------------------------------------------------------------------------

Outcome<AccountRecord> AccountRepository::get_or_create(const PlayerRef &player, Money starting_balance)
{
    Outcome<AccountRecord> out;
    const Timestamp now = system_now_ms();
    Status status = db_.transaction([&]() -> Status {
        Status probe;
        AccountRecord existing;
        if (select_account(db_.handle(), player.uuid, existing, probe)) {
            Statement stmt;
            std::string error;
            if (!stmt.prepare(db_.handle(),
                              "UPDATE players SET name = ?, last_seen = ?, updated_at = ? WHERE uuid = ?", error)) {
                return failure(StatusCode::internal_error, error);
            }
            bind_text(stmt.get(), 1, player.name);
            bind_i64(stmt.get(), 2, now);
            bind_i64(stmt.get(), 3, now);
            bind_text(stmt.get(), 4, player.uuid);
            return check_write(db_.handle(), stmt.step(), "account refresh");
        }
        if (probe.code != StatusCode::not_found) {
            return probe;
        }
        Statement stmt;
        std::string error;
        if (!stmt.prepare(db_.handle(),
                          "INSERT INTO players (uuid, name, locale, balance, first_seen, last_seen, updated_at) "
                          "VALUES (?, ?, '', ?, ?, ?, ?)",
                          error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_text(stmt.get(), 1, player.uuid);
        bind_text(stmt.get(), 2, player.name);
        bind_i64(stmt.get(), 3, clamp_money(starting_balance));
        bind_i64(stmt.get(), 4, now);
        bind_i64(stmt.get(), 5, now);
        bind_i64(stmt.get(), 6, now);
        return check_write(db_.handle(), stmt.step(), "account insert");
    });
    if (!status) {
        out.status = std::move(status);
        return out;
    }
    Status read_status;
    AccountRecord account;
    if (!select_account(db_.handle(), player.uuid, account, read_status)) {
        out.status = std::move(read_status);
        return out;
    }
    out.value = std::move(account);
    out.status = Status::success();
    return out;
}

Outcome<AccountRecord> AccountRepository::get(const Uuid &uuid)
{
    Outcome<AccountRecord> out;
    Status status;
    if (!select_account(db_.handle(), uuid, out.value, status)) {
        out.status = std::move(status);
        return out;
    }
    out.status = Status::success();
    return out;
}

Outcome<AccountRecord> AccountRepository::get_by_name(std::string_view name)
{
    Outcome<AccountRecord> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT uuid, name, locale, balance, first_seen, last_seen FROM players "
                      "WHERE name = ? COLLATE NOCASE ORDER BY last_seen DESC LIMIT 1",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, name);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        out.value.uuid = column_text(stmt.get(), 0);
        out.value.name = column_text(stmt.get(), 1);
        out.value.locale = column_text(stmt.get(), 2);
        out.value.balance = column_i64(stmt.get(), 3);
        out.value.first_seen = column_i64(stmt.get(), 4);
        out.value.last_seen = column_i64(stmt.get(), 5);
        out.status = Status::success();
        return out;
    }
    if (rc == SQLITE_DONE) {
        out.status = failure(StatusCode::not_found, "account not found: " + std::string(name));
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Outcome<Money> AccountRepository::apply_delta(const Uuid &uuid, Money delta, std::string_view reason,
                                              std::string_view counterparty, std::string_view ref,
                                              std::string_view detail)
{
    Outcome<Money> out;
    Money balance_after = 0;
    Status status = db_.transaction([&]() -> Status {
        Status read_status;
        AccountRecord account;
        if (!select_account(db_.handle(), uuid, account, read_status)) {
            return read_status;
        }
        if (!ref.empty()) {
            Statement dup;
            std::string error;
            if (!dup.prepare(db_.handle(),
                             "SELECT balance_after FROM economy_transactions WHERE ref = ? AND uuid = ? LIMIT 1",
                             error)) {
                return failure(StatusCode::internal_error, error);
            }
            bind_text(dup.get(), 1, ref);
            bind_text(dup.get(), 2, uuid);
            const int rc = dup.step();
            if (rc == SQLITE_ROW) {
                balance_after = column_i64(dup.get(), 0);
                return Status::success();  // idempotent replay
            }
            if (rc != SQLITE_DONE) {
                return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
            }
        }

        const __int128 candidate = static_cast<__int128>(account.balance) + static_cast<__int128>(delta);
        if (candidate > static_cast<__int128>(max_balance_)) {
            return failure(StatusCode::invalid_argument, "resulting balance would exceed the configured maximum");
        }
        if (candidate < 0 && !allow_negative_) {
            return failure(StatusCode::insufficient_funds, "account balance would become negative");
        }
        if (candidate < std::numeric_limits<std::int64_t>::min() ||
            candidate > std::numeric_limits<std::int64_t>::max()) {
            return failure(StatusCode::invalid_argument, "resulting balance overflows");
        }
        balance_after = static_cast<Money>(candidate);

        {
            Statement update;
            std::string error;
            if (!update.prepare(db_.handle(), "UPDATE players SET balance = ?, updated_at = ? WHERE uuid = ?",
                                error)) {
                return failure(StatusCode::internal_error, error);
            }
            bind_i64(update.get(), 1, balance_after);
            bind_i64(update.get(), 2, system_now_ms());
            bind_text(update.get(), 3, uuid);
            Status write = check_write(db_.handle(), update.step(), "balance update");
            if (!write) {
                return write;
            }
        }
        {
            Statement ledger;
            std::string error;
            if (!ledger.prepare(db_.handle(),
                                "INSERT INTO economy_transactions "
                                "(at, uuid, delta, balance_after, reason, counterparty, ref, detail) "
                                "VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                                error)) {
                return failure(StatusCode::internal_error, error);
            }
            bind_i64(ledger.get(), 1, system_now_ms());
            bind_text(ledger.get(), 2, uuid);
            bind_i64(ledger.get(), 3, delta);
            bind_i64(ledger.get(), 4, balance_after);
            bind_text(ledger.get(), 5, reason);
            bind_optional_text(ledger.get(), 6, counterparty);
            bind_optional_text(ledger.get(), 7, ref);
            bind_optional_text(ledger.get(), 8, detail);
            Status write = check_write(db_.handle(), ledger.step(), "ledger insert");
            if (!write) {
                return write;
            }
        }
        return Status::success();
    });
    if (!status) {
        out.status = std::move(status);
        return out;
    }
    out.value = balance_after;
    out.status = Status::success();
    return out;
}

Status AccountRepository::transfer(const Uuid &from_uuid, const Uuid &to_uuid, Money amount,
                                   std::string_view reason, std::string_view ref)
{
    if (amount <= 0) {
        return failure(StatusCode::invalid_argument, "transfer amount must be positive");
    }
    if (from_uuid == to_uuid) {
        return failure(StatusCode::invalid_argument, "cannot transfer to the same account");
    }
    return db_.transaction([&]() -> Status {
        Outcome<Money> debit = apply_delta(from_uuid, -amount, reason, to_uuid, ref, "");
        if (!debit) {
            return debit.status;
        }
        Outcome<Money> credit = apply_delta(to_uuid, amount, reason, from_uuid, ref, "");
        if (!credit) {
            return credit.status;
        }
        return Status::success();
    });
}

Status AccountRepository::set_balance(const Uuid &uuid, Money balance, std::string_view reason,
                                      std::string_view counterparty, std::string_view ref)
{
    if (balance < 0 && !allow_negative_) {
        return failure(StatusCode::invalid_argument, "balance must not be negative");
    }
    if (balance > max_balance_) {
        return failure(StatusCode::invalid_argument, "balance exceeds the configured maximum");
    }
    return db_.transaction([&]() -> Status {
        Status read_status;
        AccountRecord account;
        if (!select_account(db_.handle(), uuid, account, read_status)) {
            return read_status;
        }
        Outcome<Money> applied = apply_delta(uuid, balance - account.balance, reason, counterparty, ref, "");
        if (!applied) {
            return applied.status;
        }
        return Status::success();
    });
}

Outcome<std::vector<BalanceEntry>> AccountRepository::top_balances(int limit, int offset)
{
    Outcome<std::vector<BalanceEntry>> out;
    if (limit <= 0 || offset < 0) {
        out.status = failure(StatusCode::invalid_argument, "limit must be positive and offset non-negative");
        return out;
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT uuid, name, balance FROM players ORDER BY balance DESC, uuid LIMIT ? OFFSET ?", error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_int(stmt.get(), 1, limit);
    bind_int(stmt.get(), 2, offset);
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        BalanceEntry entry;
        entry.uuid = column_text(stmt.get(), 0);
        entry.name = column_text(stmt.get(), 1);
        entry.balance = column_i64(stmt.get(), 2);
        out.value.push_back(std::move(entry));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

Outcome<int> AccountRepository::count_accounts()
{
    Outcome<int> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "SELECT COUNT(*) FROM players", error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    if (stmt.step() == SQLITE_ROW) {
        out.value = column_int(stmt.get(), 0);
        out.status = Status::success();
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Status AccountRepository::touch_login(const Uuid &uuid, std::string_view name, std::string_view locale, Timestamp now)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "UPDATE players SET name = ?, locale = ?, last_seen = ?, updated_at = ? WHERE uuid = ?", error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, name);
    bind_text(stmt.get(), 2, locale);
    bind_i64(stmt.get(), 3, now);
    bind_i64(stmt.get(), 4, now);
    bind_text(stmt.get(), 5, uuid);
    const int rc = stmt.step();
    if (rc != SQLITE_DONE) {
        return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    }
    if (sqlite3_changes(db_.handle()) == 0) {
        return failure(StatusCode::not_found, "account does not exist: " + uuid);
    }
    return Status::success();
}

// ---------------------------------------------------------------------------
// TransactionLog
// ---------------------------------------------------------------------------

Outcome<std::vector<TransactionRecord>> TransactionLog::list(const Uuid &uuid, int limit, int offset)
{
    Outcome<std::vector<TransactionRecord>> out;
    if (limit <= 0 || offset < 0) {
        out.status = failure(StatusCode::invalid_argument, "limit must be positive and offset non-negative");
        return out;
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT id, at, uuid, delta, balance_after, reason, counterparty, ref, detail "
                      "FROM economy_transactions WHERE uuid = ? ORDER BY at DESC, id DESC LIMIT ? OFFSET ?",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, uuid);
    bind_int(stmt.get(), 2, limit);
    bind_int(stmt.get(), 3, offset);
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        TransactionRecord record;
        record.id = column_i64(stmt.get(), 0);
        record.at = column_i64(stmt.get(), 1);
        record.uuid = column_text(stmt.get(), 2);
        record.delta = column_i64(stmt.get(), 3);
        record.balance_after = column_i64(stmt.get(), 4);
        record.reason = column_text(stmt.get(), 5);
        record.counterparty = column_text(stmt.get(), 6);
        record.ref = column_text(stmt.get(), 7);
        record.detail = column_text(stmt.get(), 8);
        out.value.push_back(std::move(record));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

Status TransactionLog::append(const TransactionRecord &record)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "INSERT INTO economy_transactions "
                      "(at, uuid, delta, balance_after, reason, counterparty, ref, detail) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                      error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_i64(stmt.get(), 1, record.at);
    bind_text(stmt.get(), 2, record.uuid);
    bind_i64(stmt.get(), 3, record.delta);
    bind_i64(stmt.get(), 4, record.balance_after);
    bind_text(stmt.get(), 5, record.reason);
    bind_optional_text(stmt.get(), 6, record.counterparty);
    bind_optional_text(stmt.get(), 7, record.ref);
    bind_optional_text(stmt.get(), 8, record.detail);
    return check_write(db_.handle(), stmt.step(), "transaction append");
}

Outcome<int> TransactionLog::purge_before(Timestamp cutoff)
{
    Outcome<int> out;
    Status status = db_.transaction([&]() -> Status {
        std::string error;
        if (!exec_sql(db_.handle(),
                      "DELETE FROM economy_transactions WHERE id IN "
                      "(SELECT id FROM economy_transactions WHERE at < " + std::to_string(cutoff) + " LIMIT 500)",
                      error)) {
            return failure(StatusCode::internal_error, error);
        }
        return Status::success();
    });
    if (!status) {
        out.status = std::move(status);
        return out;
    }
    out.value = sqlite3_changes(db_.handle());
    out.status = Status::success();
    return out;
}

// ---------------------------------------------------------------------------
// DeathRepository
// ---------------------------------------------------------------------------

Status DeathRepository::record(const DeathRecord &death)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "INSERT INTO deaths (uuid, name, dimension, x, y, z, yaw, pitch, cause, killer_uuid, "
                      "killer_name, message, at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                      error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, death.uuid);
    bind_text(stmt.get(), 2, death.name);
    bind_text(stmt.get(), 3, death.position.dimension);
    bind_double(stmt.get(), 4, death.position.pos.x);
    bind_double(stmt.get(), 5, death.position.pos.y);
    bind_double(stmt.get(), 6, death.position.pos.z);
    bind_double(stmt.get(), 7, death.position.rot.yaw);
    bind_double(stmt.get(), 8, death.position.rot.pitch);
    bind_text(stmt.get(), 9, death.cause);
    bind_optional_text(stmt.get(), 10, death.killer_uuid);
    bind_optional_text(stmt.get(), 11, death.killer_name);
    bind_optional_text(stmt.get(), 12, death.message);
    bind_i64(stmt.get(), 13, death.at);
    return check_write(db_.handle(), stmt.step(), "death insert");
}

Outcome<DeathRecord> DeathRepository::last_death(const Uuid &uuid)
{
    Outcome<DeathRecord> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT id, uuid, name, dimension, x, y, z, yaw, pitch, cause, killer_uuid, killer_name, "
                      "message, at FROM deaths WHERE uuid = ? ORDER BY at DESC, id DESC LIMIT 1",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, uuid);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        out.value.id = column_i64(stmt.get(), 0);
        out.value.uuid = column_text(stmt.get(), 1);
        out.value.name = column_text(stmt.get(), 2);
        out.value.position.dimension = column_text(stmt.get(), 3);
        out.value.position.pos.x = column_double(stmt.get(), 4);
        out.value.position.pos.y = column_double(stmt.get(), 5);
        out.value.position.pos.z = column_double(stmt.get(), 6);
        out.value.position.rot.yaw = static_cast<float>(column_double(stmt.get(), 7));
        out.value.position.rot.pitch = static_cast<float>(column_double(stmt.get(), 8));
        out.value.cause = column_text(stmt.get(), 9);
        out.value.killer_uuid = column_text(stmt.get(), 10);
        out.value.killer_name = column_text(stmt.get(), 11);
        out.value.message = column_text(stmt.get(), 12);
        out.value.at = column_i64(stmt.get(), 13);
        out.status = Status::success();
        return out;
    }
    if (rc == SQLITE_DONE) {
        out.status = failure(StatusCode::not_found, "no death recorded for " + uuid);
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Outcome<std::vector<DeathRecord>> DeathRepository::list(const Uuid &uuid, int limit)
{
    Outcome<std::vector<DeathRecord>> out;
    if (limit <= 0) {
        out.status = failure(StatusCode::invalid_argument, "limit must be positive");
        return out;
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT id, uuid, name, dimension, x, y, z, yaw, pitch, cause, killer_uuid, killer_name, "
                      "message, at FROM deaths WHERE uuid = ? ORDER BY at DESC, id DESC LIMIT ?",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, uuid);
    bind_int(stmt.get(), 2, limit);
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        DeathRecord death;
        death.id = column_i64(stmt.get(), 0);
        death.uuid = column_text(stmt.get(), 1);
        death.name = column_text(stmt.get(), 2);
        death.position.dimension = column_text(stmt.get(), 3);
        death.position.pos.x = column_double(stmt.get(), 4);
        death.position.pos.y = column_double(stmt.get(), 5);
        death.position.pos.z = column_double(stmt.get(), 6);
        death.position.rot.yaw = static_cast<float>(column_double(stmt.get(), 7));
        death.position.rot.pitch = static_cast<float>(column_double(stmt.get(), 8));
        death.cause = column_text(stmt.get(), 9);
        death.killer_uuid = column_text(stmt.get(), 10);
        death.killer_name = column_text(stmt.get(), 11);
        death.message = column_text(stmt.get(), 12);
        death.at = column_i64(stmt.get(), 13);
        out.value.push_back(std::move(death));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

// ---------------------------------------------------------------------------
// PlayerStateRepository
// ---------------------------------------------------------------------------

Outcome<PlayerStateRecord> PlayerStateRepository::get(const Uuid &uuid)
{
    Outcome<PlayerStateRecord> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT uuid, back_kind, dimension, x, y, z, yaw, pitch, back_at, updated_at "
                      "FROM player_state WHERE uuid = ?",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, uuid);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        out.value.uuid = column_text(stmt.get(), 0);
        out.value.back_kind = parse_back_kind(column_text(stmt.get(), 1));
        out.value.back_position.dimension = column_text(stmt.get(), 2);
        out.value.back_position.pos.x = column_double(stmt.get(), 3);
        out.value.back_position.pos.y = column_double(stmt.get(), 4);
        out.value.back_position.pos.z = column_double(stmt.get(), 5);
        out.value.back_position.rot.yaw = static_cast<float>(column_double(stmt.get(), 6));
        out.value.back_position.rot.pitch = static_cast<float>(column_double(stmt.get(), 7));
        out.value.back_at = column_i64(stmt.get(), 8);
        out.value.updated_at = column_i64(stmt.get(), 9);
        out.status = Status::success();
        return out;
    }
    if (rc == SQLITE_DONE) {
        out.status = failure(StatusCode::not_found, "no back state for " + uuid);
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Status PlayerStateRepository::record_back(const PlayerStateRecord &state)
{
    return db_.transaction([&]() -> Status {
        Statement stmt;
        std::string error;
        if (!stmt.prepare(db_.handle(),
                          "INSERT INTO player_state (uuid, back_kind, dimension, x, y, z, yaw, pitch, back_at, "
                          "updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                          "ON CONFLICT(uuid) DO UPDATE SET back_kind = excluded.back_kind, "
                          "dimension = excluded.dimension, x = excluded.x, y = excluded.y, z = excluded.z, "
                          "yaw = excluded.yaw, pitch = excluded.pitch, back_at = excluded.back_at, "
                          "updated_at = excluded.updated_at WHERE excluded.back_at >= player_state.back_at",
                          error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_text(stmt.get(), 1, state.uuid);
        bind_text(stmt.get(), 2, back_kind_text(state.back_kind));
        bind_text(stmt.get(), 3, state.back_position.dimension);
        bind_double(stmt.get(), 4, state.back_position.pos.x);
        bind_double(stmt.get(), 5, state.back_position.pos.y);
        bind_double(stmt.get(), 6, state.back_position.pos.z);
        bind_double(stmt.get(), 7, state.back_position.rot.yaw);
        bind_double(stmt.get(), 8, state.back_position.rot.pitch);
        bind_i64(stmt.get(), 9, state.back_at);
        bind_i64(stmt.get(), 10, state.updated_at);
        const int rc = stmt.step();
        if (rc == SQLITE_CONSTRAINT) {
            // Player state requires an account row (foreign key). Report precisely.
            return failure(StatusCode::not_found, "player_state requires an existing account: " + state.uuid);
        }
        return check_write(db_.handle(), rc, "player_state upsert");
    });
}

Status PlayerStateRepository::erase(const Uuid &uuid)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "DELETE FROM player_state WHERE uuid = ?", error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, uuid);
    return check_write(db_.handle(), stmt.step(), "player_state delete");
}

// ---------------------------------------------------------------------------
// ShopRepository
// ---------------------------------------------------------------------------

Outcome<std::optional<ShopStockRecord>> ShopRepository::get_stock(std::string_view item_id)
{
    Outcome<std::optional<ShopStockRecord>> out;
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(), "SELECT item_id, stock, updated_at FROM shop_stock WHERE item_id = ?", error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, item_id);
    const int rc = stmt.step();
    if (rc == SQLITE_ROW) {
        ShopStockRecord record;
        record.item_id = column_text(stmt.get(), 0);
        record.stock = column_int(stmt.get(), 1);
        record.updated_at = column_i64(stmt.get(), 2);
        out.value = std::move(record);
        out.status = Status::success();
        return out;
    }
    if (rc == SQLITE_DONE) {
        out.value = std::nullopt;
        out.status = Status::success();
        return out;
    }
    out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    return out;
}

Status ShopRepository::set_stock(std::string_view item_id, int stock)
{
    if (stock < 0) {
        return failure(StatusCode::invalid_argument, "stock must not be negative");
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "INSERT INTO shop_stock (item_id, stock, updated_at) VALUES (?, ?, ?) "
                      "ON CONFLICT(item_id) DO UPDATE SET stock = excluded.stock, updated_at = excluded.updated_at",
                      error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_text(stmt.get(), 1, item_id);
    bind_int(stmt.get(), 2, stock);
    bind_i64(stmt.get(), 3, system_now_ms());
    return check_write(db_.handle(), stmt.step(), "shop_stock upsert");
}

Outcome<int> ShopRepository::try_consume(std::string_view item_id, int quantity)
{
    Outcome<int> out;
    if (quantity <= 0) {
        out.status = failure(StatusCode::invalid_argument, "quantity must be positive");
        return out;
    }
    int stock = -1;
    Status status = db_.transaction([&]() -> Status {
        Statement update;
        std::string error;
        if (!update.prepare(db_.handle(),
                            "UPDATE shop_stock SET stock = stock - ?, updated_at = ? WHERE item_id = ? AND stock >= ?",
                            error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_int(update.get(), 1, quantity);
        bind_i64(update.get(), 2, system_now_ms());
        bind_text(update.get(), 3, item_id);
        bind_int(update.get(), 4, quantity);
        const int rc = update.step();
        if (rc != SQLITE_DONE) {
            return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        }
        if (sqlite3_changes(db_.handle()) == 0) {
            return failure(StatusCode::out_of_stock, "insufficient stock for " + std::string(item_id));
        }
        Statement select;
        if (!select.prepare(db_.handle(), "SELECT stock FROM shop_stock WHERE item_id = ?", error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_text(select.get(), 1, item_id);
        if (select.step() == SQLITE_ROW) {
            stock = column_int(select.get(), 0);
            return Status::success();
        }
        return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
    });
    if (!status) {
        out.status = std::move(status);
        return out;
    }
    out.value = stock;
    out.status = Status::success();
    return out;
}

Outcome<int> ShopRepository::increase(std::string_view item_id, int quantity, int max_stock)
{
    Outcome<int> out;
    if (quantity <= 0) {
        out.status = failure(StatusCode::invalid_argument, "quantity must be positive");
        return out;
    }
    if (max_stock < -1) {
        out.status = failure(StatusCode::invalid_argument, "max_stock must be -1 or greater");
        return out;
    }
    int new_stock = 0;
    Status status = db_.transaction([&]() -> Status {
        Statement select;
        std::string error;
        if (!select.prepare(db_.handle(), "SELECT stock FROM shop_stock WHERE item_id = ?", error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_text(select.get(), 1, item_id);
        const int rc = select.step();
        int stock = 0;
        bool exists = false;
        if (rc == SQLITE_ROW) {
            stock = column_int(select.get(), 0);
            exists = true;
        }
        else if (rc != SQLITE_DONE) {
            return failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        }
        const __int128 candidate = static_cast<__int128>(stock) + quantity;
        if (max_stock >= 0 && candidate > max_stock) {
            new_stock = max_stock;
        }
        else {
            new_stock = static_cast<int>(candidate);
        }
        if (!exists) {
            Statement insert;
            if (!insert.prepare(db_.handle(),
                                "INSERT INTO shop_stock (item_id, stock, updated_at) VALUES (?, ?, ?)", error)) {
                return failure(StatusCode::internal_error, error);
            }
            bind_text(insert.get(), 1, item_id);
            bind_int(insert.get(), 2, new_stock);
            bind_i64(insert.get(), 3, system_now_ms());
            return check_write(db_.handle(), insert.step(), "shop_stock insert");
        }
        Statement update;
        if (!update.prepare(db_.handle(),
                            "UPDATE shop_stock SET stock = ?, updated_at = ? WHERE item_id = ?", error)) {
            return failure(StatusCode::internal_error, error);
        }
        bind_int(update.get(), 1, new_stock);
        bind_i64(update.get(), 2, system_now_ms());
        bind_text(update.get(), 3, item_id);
        return check_write(db_.handle(), update.step(), "shop_stock update");
    });
    if (!status) {
        out.status = std::move(status);
        return out;
    }
    out.value = new_stock;
    out.status = Status::success();
    return out;
}

Status ShopRepository::append_ledger(const ShopLedgerRecord &record)
{
    if (record.quantity <= 0) {
        return failure(StatusCode::invalid_argument, "ledger quantity must be positive");
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "INSERT INTO shop_ledger (at, uuid, item_id, direction, quantity, unit_price, total, "
                      "stock_after, balance_after) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                      error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_i64(stmt.get(), 1, record.at);
    bind_text(stmt.get(), 2, record.uuid);
    bind_text(stmt.get(), 3, record.item_id);
    bind_text(stmt.get(), 4, record.is_buy ? "buy" : "sell");
    bind_int(stmt.get(), 5, record.quantity);
    bind_i64(stmt.get(), 6, record.unit_price);
    bind_i64(stmt.get(), 7, record.total);
    bind_int(stmt.get(), 8, record.stock_after);
    bind_i64(stmt.get(), 9, record.balance_after);
    return check_write(db_.handle(), stmt.step(), "shop_ledger insert");
}

Outcome<std::vector<ShopLedgerRecord>> ShopRepository::list_ledger(const Uuid &uuid, int limit)
{
    Outcome<std::vector<ShopLedgerRecord>> out;
    if (limit <= 0) {
        out.status = failure(StatusCode::invalid_argument, "limit must be positive");
        return out;
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT id, at, uuid, item_id, direction, quantity, unit_price, total, stock_after, "
                      "balance_after FROM shop_ledger WHERE uuid = ? ORDER BY at DESC, id DESC LIMIT ?",
                      error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_text(stmt.get(), 1, uuid);
    bind_int(stmt.get(), 2, limit);
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        ShopLedgerRecord record;
        record.id = column_i64(stmt.get(), 0);
        record.at = column_i64(stmt.get(), 1);
        record.uuid = column_text(stmt.get(), 2);
        record.item_id = column_text(stmt.get(), 3);
        record.is_buy = column_text(stmt.get(), 4) == "buy";
        record.quantity = column_int(stmt.get(), 5);
        record.unit_price = column_i64(stmt.get(), 6);
        record.total = column_i64(stmt.get(), 7);
        record.stock_after = column_int(stmt.get(), 8);
        record.balance_after = column_i64(stmt.get(), 9);
        out.value.push_back(std::move(record));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

// ---------------------------------------------------------------------------
// AuditLog
// ---------------------------------------------------------------------------

Status AuditLog::append(std::string_view actor, std::string_view action, std::string_view target,
                        std::string_view detail, Timestamp at)
{
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "INSERT INTO audit_log (at, actor, action, target, detail) VALUES (?, ?, ?, ?, ?)", error)) {
        return failure(StatusCode::internal_error, error);
    }
    bind_i64(stmt.get(), 1, at);
    bind_text(stmt.get(), 2, actor);
    bind_text(stmt.get(), 3, action);
    bind_optional_text(stmt.get(), 4, target);
    bind_optional_text(stmt.get(), 5, detail);
    return check_write(db_.handle(), stmt.step(), "audit insert");
}

Outcome<std::vector<std::string>> AuditLog::list(int limit)
{
    Outcome<std::vector<std::string>> out;
    if (limit <= 0) {
        out.status = failure(StatusCode::invalid_argument, "limit must be positive");
        return out;
    }
    Statement stmt;
    std::string error;
    if (!stmt.prepare(db_.handle(),
                      "SELECT at, actor, action, target, detail FROM audit_log ORDER BY id DESC LIMIT ?", error)) {
        out.status = failure(StatusCode::internal_error, error);
        return out;
    }
    bind_int(stmt.get(), 1, limit);
    int rc = SQLITE_ROW;
    while ((rc = stmt.step()) == SQLITE_ROW) {
        out.value.push_back(std::to_string(column_i64(stmt.get(), 0)) + "\t" + column_text(stmt.get(), 1) + "\t" +
                            column_text(stmt.get(), 2) + "\t" + column_text(stmt.get(), 3) + "\t" +
                            column_text(stmt.get(), 4));
    }
    if (rc != SQLITE_DONE) {
        out.status = failure(StatusCode::internal_error, sqlite_message(db_.handle()));
        return out;
    }
    out.status = Status::success();
    return out;
}

}  // namespace edi
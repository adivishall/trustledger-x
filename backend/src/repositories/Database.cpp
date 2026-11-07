// TETL — repositories/Database.cpp
#include "repositories/Database.h"

#include <sqlite3.h>

#include <utility>

namespace tetl {

Database::Database(const std::string& path) {
    const int rc = sqlite3_open(path.c_str(), &m_db);
    if (rc != SQLITE_OK) {
        std::string msg = m_db ? sqlite3_errmsg(m_db) : "unknown error";
        if (m_db) sqlite3_close(m_db);
        m_db = nullptr;
        throw sqlite_error("Database open failed: " + msg);
    }
    // Wait up to 5s on locks instead of failing a request mid-write.
    sqlite3_busy_timeout(m_db, 5000);
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA foreign_keys=ON;");
    exec("PRAGMA synchronous=NORMAL;");
}

Database::~Database() {
    if (m_db) sqlite3_close(m_db);
}

Database::Database(Database&& other) noexcept : m_db(other.m_db), m_error(std::move(other.m_error)) {
    other.m_db = nullptr;
}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        if (m_db) sqlite3_close(m_db);
        m_db = other.m_db;
        m_error = std::move(other.m_error);
        other.m_db = nullptr;
    }
    return *this;
}

void Database::exec(const std::string& sql) {
    char* err = nullptr;
    const int rc = sqlite3_exec(m_db, sql.c_str(), nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string msg = err ? err : sqlite3_errmsg(m_db);
        sqlite3_free(err);
        throw sqlite_error("SQL failed: " + msg);
    }
    sqlite3_free(err);
}

Database::Statement::Statement(sqlite3* db, const std::string& sql)
    : m_db(db) {
    if (sqlite3_prepare_v2(db, sql.c_str(), static_cast<int>(sql.size()) + 1,
                           &m_stmt, nullptr) != SQLITE_OK) {
        throw sqlite_error("SQL prepare failed: " + std::string(sqlite3_errmsg(db)) +
                           " [" + sql + "]");
    }
}

Database::Statement::~Statement() {
    if (m_stmt) sqlite3_finalize(m_stmt);
}

void Database::Statement::bind(int idx, const std::string& value) {
    if (sqlite3_bind_text(m_stmt, idx, value.data(),
                          static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) {
        throw sqlite_error("SQL bind text failed");
    }
}

void Database::Statement::bind(int idx, std::int64_t value) {
    if (sqlite3_bind_int64(m_stmt, idx, value) != SQLITE_OK) {
        throw sqlite_error("SQL bind int failed");
    }
}

void Database::Statement::bind(int idx, const void* blob, std::size_t bytes) {
    if (bytes == 0) {
        // Avoid bind_blob with a zero-length non-null blob → use zeroblob-like marker
        if (sqlite3_bind_zeroblob(m_stmt, idx, 0) != SQLITE_OK) {
            throw sqlite_error("SQL bind empty blob failed");
        }
        return;
    }
    if (sqlite3_bind_blob(m_stmt, idx, blob, static_cast<int>(bytes),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
        throw sqlite_error("SQL bind blob failed");
    }
}

void Database::Statement::bindNull(int idx) {
    if (sqlite3_bind_null(m_stmt, idx) != SQLITE_OK) {
        throw sqlite_error("SQL bind null failed");
    }
}

int Database::Statement::step() {
    const int rc = sqlite3_step(m_stmt);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        throw sqlite_error(std::string("SQL step failed: ") + sqlite3_errmsg(m_db));
    }
    return rc;
}

bool Database::Statement::stepRow() {
    return step() == SQLITE_ROW;
}

void Database::Statement::reset() {
    sqlite3_reset(m_stmt);
    sqlite3_clear_bindings(m_stmt);
}

std::string Database::Statement::columnText(int idx) const {
    const auto* txt = reinterpret_cast<const unsigned char*>(sqlite3_column_text(m_stmt, idx));
    if (!txt) return "";
    const int bytes = sqlite3_column_bytes(m_stmt, idx);
    return std::string(reinterpret_cast<const char*>(txt), static_cast<std::size_t>(bytes));
}

std::string Database::Statement::columnBlob(int idx) const {
    const void* ptr = sqlite3_column_blob(m_stmt, idx);
    if (!ptr) return "";
    const int bytes = sqlite3_column_bytes(m_stmt, idx);
    return std::string(static_cast<const char*>(ptr), static_cast<std::size_t>(bytes));
}

std::int64_t Database::Statement::columnInt(int idx) const {
    return sqlite3_column_int64(m_stmt, idx);
}

bool Database::Statement::columnIsNull(int idx) const {
    return sqlite3_column_type(m_stmt, idx) == SQLITE_NULL;
}

Database::Statement Database::statement(const std::string& sql) {
    return Statement(m_db, sql);
}

std::int64_t Database::lastInsertRowid() noexcept {
    return sqlite3_last_insert_rowid(m_db);
}

int Database::changes() const noexcept {
    return sqlite3_changes(m_db);
}

std::string Database::lastError() const {
    return m_db ? sqlite3_errmsg(m_db) : "database closed";
}

bool Database::openGuard() noexcept {
    try {
        exec("BEGIN IMMEDIATE;");
        return true;
    } catch (const sqlite_error&) {
        return false;
    }
}

void Database::rollbackGuard() noexcept {
    try {
        exec("ROLLBACK;");
    } catch (const sqlite_error&) {
        // best effort
    }
}

Database::TransactionGuard::TransactionGuard(Database& db) : m_db(db) {
    m_open = m_db.openGuard();
    if (!m_open) {
        throw sqlite_error("Database busy: unable to begin transaction (another writer held the lock too long)");
    }
}

void Database::TransactionGuard::commit() {
    if (!m_open) return;
    m_db.exec("COMMIT;");
    m_open = false;
}

Database::TransactionGuard::~TransactionGuard() {
    if (m_open) m_db.rollbackGuard();
}

} // namespace tetl

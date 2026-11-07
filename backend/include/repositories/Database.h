#pragma once
// ===========================================================================
// TETL — repositories/Database.h
//
// Thin RAII wrapper around sqlite3* (Improvement 5: own resources, never
// leak) providing:
//   * open + PRAGMA initialisation (journal_mode=WAL, foreign_keys=ON)
//   * prepared statements (compile-once, reuse; SQL injection safe)
//   * BEGIN/COMMIT/ROLLBACK guard object (SQLite transactions)
//   * `busy_timeout` so concurrent HTTP requests wait instead of failing
//   * any captured error text for the API layer to surface
// ===========================================================================

struct sqlite3;
struct sqlite3_stmt;

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace tetl {

class Database {
public:
    explicit Database(const std::string& path);   // throws sqlite_error
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&&) noexcept;
    Database& operator=(Database&&) noexcept;

    sqlite3* handle() noexcept { return m_db; }

    void exec(const std::string& sql);            // throws sqlite_error

    // Prepared statement handle: compiles now, finalizes on destruction.
    class Statement {
    public:
        Statement(sqlite3* db, const std::string& sql);
        ~Statement();
        Statement(const Statement&) = delete;
        Statement& operator=(const Statement&) = delete;

        sqlite3_stmt* stmt() noexcept { return m_stmt; }

        void bind(int idx, const std::string& value);
        void bind(int idx, std::int64_t value);
        void bind(int idx, const void* blob, std::size_t bytes); // unusable for nullptr
        void bindNull(int idx);
        // step(): SQLITE_ROW / SQLITE_DONE or throws sqlite_error
        int step();
        bool stepRow();   // true when a row is ready
        void bindZeroBlob(int idx, std::size_t bytes);
        std::string columnText(int idx) const;
        std::string columnBlob(int idx) const;      // raw bytes
        std::int64_t columnInt(int idx) const;
        bool columnIsNull(int idx) const;          // TrustLedger X: nullable columns
        void reset();        // + clear bindings
    private:
        sqlite3* m_db;
        sqlite3_stmt* m_stmt;
    };

    Statement statement(const std::string& sql);

    std::int64_t lastInsertRowid() noexcept;
    int          changes() const noexcept;   // rows touched by the last step
    std::string  lastError() const;

    // ---------------------------------------------------------------------------
    class TransactionGuard {
    public:
        explicit TransactionGuard(Database& db);  // BEGIN IMMEDIATE (throws when busy)
        void commit();                            // COMMIT
        ~TransactionGuard();                      // ROLLBACK when open
        TransactionGuard(const TransactionGuard&) = delete;
        TransactionGuard& operator=(const TransactionGuard&) = delete;
        bool active() const noexcept { return m_open; }
    private:
        Database& m_db;
        bool m_open;
    };

private:
    bool openGuard() noexcept;           // BEGIN IMMEDIATE, throws on failure
    void rollbackGuard() noexcept;

    sqlite3* m_db{nullptr};
    std::string m_error;
};

class sqlite_error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

} // namespace tetl

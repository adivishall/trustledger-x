#pragma once
// ===========================================================================
// TrustLedger X — storage/Store.h
//
// Store = owner of the SQLite connection for the TrustLedger X database plus
// versioned schema migrations and PII sealing.
//
//  * RAII: the tetl::Database member closes the connection in its destructor.
//  * Migrations are an ordered list applied inside one SQLite transaction
//    each and recorded in tlx_schema_migrations, so an upgraded binary can
//    open an older database file (backward compatibility requirement).
//  * PII (account holder names, memos) is sealed with AES-256-GCM using the
//    original project's EncryptionManager before it touches disk.
//  * Append-only tables (journal, chain, approvals) are protected by SQLite
//    triggers. This blocks ACCIDENTAL modification by application code; it is
//    NOT a security boundary against someone with raw file access — that is
//    what the hash chain + external witness checkpoints are for.
// ===========================================================================

#include <string>

#include "repositories/Database.h"

namespace tetl {
class EncryptionManager;
}

namespace tlx {

class Store {
public:
    Store(const std::string& path, const tetl::EncryptionManager& piiCrypto);
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    tetl::Database& db() noexcept { return m_db; }
    const std::string& path() const noexcept { return m_path; }
    int schemaVersion();

    std::string sealPii(const std::string& plaintext) const;
    std::string openPii(const std::string& sealed) const;   // returns "[unreadable]" on failure

    // Scoped SQLite transaction: BEGIN IMMEDIATE ... COMMIT, ROLLBACK on unwind.
    using Transaction = tetl::Database::TransactionGuard;

private:
    void migrate();

    std::string m_path;
    tetl::Database m_db;
    const tetl::EncryptionManager& m_pii;
};

} // namespace tlx

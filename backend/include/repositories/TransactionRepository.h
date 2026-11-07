#pragma once
// ===========================================================================
// TETL — repositories/TransactionRepository.h
//
// Append-only store for chain records. Transaction payload columns are
// immutable: no UPDATE is offered at all. Verification results live in the
// integrity tables, so this repository is append + read only.
//
// Every write is inside one SQLite transaction (record + nothing else);
// uniqueness of txn_id is enforced in the database schema as well as in the
// service layer.
// ===========================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "models/ChainRecord.h"

namespace tetl {

class Database;

class TransactionRepository {
public:
    explicit TransactionRepository(Database& db) : m_db(&db) {}

    // Creates the schema if missing (v1). Throws sqlite_error.
    static void initializeSchema(Database& db);

    // Appends `rec` as the next chain entry (fills `seq` on success).
    // Throws tetl::sqlite_error on failure; throws std::runtime_error("duplicate
    // transaction id") when txnId already exists. The caller has already made
    // the hash.
    void append(ChainRecord& rec);

    // Latest record (highest seq), empty optional when the chain is empty.
    std::optional<ChainRecord> latest() const;

    // Whole chain, ordered by seq ascending.
    std::vector<ChainRecord> all() const;

    // By exact DB seq.
    std::optional<ChainRecord> bySeq(std::int64_t seq) const;

    // By exact txn id.
    std::optional<ChainRecord> byTxnId(const std::string& txnId) const;

    bool txnIdExists(const std::string& txnId) const;

    // Total number of records.
    std::int64_t count() const;

    // Earliest / latest createdAt as ISO strings (empty when none).
    std::pair<std::string, std::string> createdAtRange() const;

private:
    Database* m_db;
};

} // namespace tetl

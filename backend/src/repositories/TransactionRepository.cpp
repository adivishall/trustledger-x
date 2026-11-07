// TETL — repositories/TransactionRepository.cpp
#include "repositories/TransactionRepository.h"

#include "repositories/Database.h"

#include <stdexcept>

namespace tetl {

void TransactionRepository::initializeSchema(Database& db) {
    db.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS transactions (
            seq           INTEGER PRIMARY KEY AUTOINCREMENT,
            txn_id        TEXT    NOT NULL UNIQUE,
            type          TEXT    NOT NULL CHECK (type IN ('credit','debit')),
            amount_paise  INTEGER NOT NULL CHECK (amount_paise > 0),
            enc_nonce     BLOB    NOT NULL CHECK (length(enc_nonce) = 12),
            enc_tag       BLOB    NOT NULL CHECK (length(enc_tag) = 16),
            enc_data      BLOB    NOT NULL,
            previous_hash TEXT    NOT NULL CHECK (length(previous_hash) = 64),
            hash          TEXT    NOT NULL CHECK (length(hash) = 64),
            created_at    TEXT    NOT NULL,
            is_sample     INTEGER NOT NULL DEFAULT 0,
            legacy_source TEXT    NOT NULL DEFAULT ''
        );

        CREATE INDEX IF NOT EXISTS idx_transactions_created_at ON transactions(created_at);
        CREATE INDEX IF NOT EXISTS idx_transactions_type       ON transactions(type);

        -- Chain-integrity guardrails at the DB level: hashes must be hex.
        CREATE TRIGGER IF NOT EXISTS trg_txn_prev_hash_hex
        BEFORE INSERT ON transactions
        WHEN NEW.previous_hash GLOB '*[^0-9a-f]*'
        BEGIN
            SELECT RAISE(ABORT, 'previous_hash must be lowercase hex');
        END;

        CREATE TRIGGER IF NOT EXISTS trg_txn_hash_hex
        BEFORE INSERT ON transactions
        WHEN NEW.hash GLOB '*[^0-9a-f]*'
        BEGIN
            SELECT RAISE(ABORT, 'hash must be lowercase hex');
        END;
    )SQL");
}

void TransactionRepository::append(ChainRecord& rec) {
    if (txnIdExists(rec.txnId)) {
        throw std::runtime_error("duplicate transaction id");
    }

    Database::Statement st = m_db->statement(
        "INSERT INTO transactions "
        "(txn_id, type, amount_paise, enc_nonce, enc_tag, enc_data, "
        " previous_hash, hash, created_at, is_sample, legacy_source) "
        "VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)");
    st.bind(1, rec.txnId);
    st.bind(2, transactionTypeName(rec.type));
    st.bind(3, rec.amount.paise);
    st.bind(4, rec.encNonce.data(), rec.encNonce.size());
    st.bind(5, rec.encTag.data(), rec.encTag.size());
    st.bind(6, rec.encData.data(), rec.encData.size());
    st.bind(7, rec.previousHash);
    st.bind(8, rec.hash);
    st.bind(9, rec.createdAtIso);
    st.bind(10, rec.isSample ? 1LL : 0LL);
    st.bind(11, rec.legacySource);
    st.step(); // SQLITE_DONE or throws

    rec.seq = m_db->lastInsertRowid();
}

static ChainRecord rowToRecord(Database::Statement& st) {
    ChainRecord rec;
    rec.seq             = st.columnInt(0);
    rec.txnId           = st.columnText(1);
    const std::string t = st.columnText(2);
    transactionTypeFromName(t, rec.type);
    rec.amount.paise    = st.columnInt(3);
    rec.encNonce        = st.columnBlob(4);
    rec.encTag          = st.columnBlob(5);
    rec.encData         = st.columnBlob(6);
    rec.previousHash    = st.columnText(7);
    rec.hash            = st.columnText(8);
    rec.createdAtIso    = st.columnText(9);
    rec.isSample        = st.columnInt(10) != 0;
    rec.legacySource    = st.columnText(11);
    return rec;
}

static const std::string kSelectColumns =
    "seq, txn_id, type, amount_paise, enc_nonce, enc_tag, enc_data, "
    "previous_hash, hash, created_at, is_sample, legacy_source";

std::optional<ChainRecord> TransactionRepository::latest() const {
    Database::Statement st = m_db->statement(
        "SELECT " + kSelectColumns + " FROM transactions ORDER BY seq DESC LIMIT 1");
    if (!st.stepRow()) return std::nullopt;
    return rowToRecord(st);
}

std::vector<ChainRecord> TransactionRepository::all() const {
    Database::Statement st = m_db->statement(
        "SELECT " + kSelectColumns + " FROM transactions ORDER BY seq ASC");
    std::vector<ChainRecord> out;
    while (st.stepRow()) out.push_back(rowToRecord(st));
    return out;
}

std::optional<ChainRecord> TransactionRepository::bySeq(std::int64_t seq) const {
    Database::Statement st = m_db->statement(
        "SELECT " + kSelectColumns + " FROM transactions WHERE seq = ?1");
    st.bind(1, seq);
    if (!st.stepRow()) return std::nullopt;
    return rowToRecord(st);
}

std::optional<ChainRecord> TransactionRepository::byTxnId(const std::string& txnId) const {
    Database::Statement st = m_db->statement(
        "SELECT " + kSelectColumns + " FROM transactions WHERE txn_id = ?1");
    st.bind(1, txnId);
    if (!st.stepRow()) return std::nullopt;
    return rowToRecord(st);
}

bool TransactionRepository::txnIdExists(const std::string& txnId) const {
    Database::Statement st = m_db->statement(
        "SELECT 1 FROM transactions WHERE txn_id = ?1 LIMIT 1");
    st.bind(1, txnId);
    return st.stepRow();
}

std::int64_t TransactionRepository::count() const {
    Database::Statement st = m_db->statement("SELECT COUNT(*) FROM transactions");
    st.stepRow();
    return st.columnInt(0);
}

std::pair<std::string, std::string> TransactionRepository::createdAtRange() const {
    Database::Statement st = m_db->statement(
        "SELECT MIN(created_at), MAX(created_at) FROM transactions");
    st.stepRow();
    return {st.columnText(0), st.columnText(1)};
}

} // namespace tetl

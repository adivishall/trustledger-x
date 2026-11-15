// TrustLedger X — storage/Store.cpp
#include "tlx/storage/Store.h"

#include "services/EncryptionManager.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/core/SecureFiles.h"
#include "util/Hex.h"

#include <vector>

namespace tlx {

namespace {

struct Migration {
    int version;
    const char* description;
    const char* sql;
};

const std::vector<Migration>& migrations() {
    static const std::vector<Migration> list = {
        {1, "core financial schema", R"SQL(
CREATE TABLE tlx_accounts (
    id               TEXT PRIMARY KEY,
    holder_sealed    TEXT NOT NULL,
    currency         TEXT NOT NULL,
    kind             TEXT NOT NULL CHECK (kind IN ('customer','internal','external')),
    status           TEXT NOT NULL CHECK (status IN ('active','frozen','closed')),
    balance_minor    INTEGER NOT NULL,
    per_txn_limit    INTEGER,
    daily_limit      INTEGER,
    created_at       INTEGER NOT NULL,
    updated_at       INTEGER NOT NULL,
    version          INTEGER NOT NULL DEFAULT 0,
    CHECK (kind = 'external' OR balance_minor >= 0)
);

CREATE TABLE tlx_transactions (
    id                 TEXT PRIMARY KEY,
    kind               TEXT NOT NULL,
    state              TEXT NOT NULL,
    amount_minor       INTEGER NOT NULL CHECK (amount_minor > 0),
    currency           TEXT NOT NULL,
    source_id          TEXT NOT NULL DEFAULT '',
    destination_id     TEXT NOT NULL DEFAULT '',
    original_id        TEXT NOT NULL DEFAULT '',
    memo_sealed        TEXT NOT NULL DEFAULT '',
    category           TEXT NOT NULL DEFAULT 'general',
    created_by         TEXT NOT NULL,
    idempotency_key    TEXT NOT NULL DEFAULT '',
    request_hash       TEXT NOT NULL DEFAULT '',
    scheduled_for      INTEGER,
    origin_device      TEXT NOT NULL DEFAULT '',
    required_approvals INTEGER NOT NULL DEFAULT 0,
    version            INTEGER NOT NULL DEFAULT 1,
    digest             TEXT NOT NULL,
    refunded_minor     INTEGER NOT NULL DEFAULT 0,
    failure_reason     TEXT NOT NULL DEFAULT '',
    created_at         INTEGER NOT NULL,
    updated_at         INTEGER NOT NULL,
    executed_at        INTEGER
);
CREATE UNIQUE INDEX ux_tlx_txn_idem ON tlx_transactions(created_by, idempotency_key) WHERE idempotency_key <> '';
CREATE INDEX ix_tlx_txn_state ON tlx_transactions(state);
CREATE INDEX ix_tlx_txn_created ON tlx_transactions(created_at);
CREATE INDEX ix_tlx_txn_source ON tlx_transactions(source_id);
CREATE INDEX ix_tlx_txn_dest ON tlx_transactions(destination_id);
CREATE INDEX ix_tlx_txn_original ON tlx_transactions(original_id);

CREATE TABLE tlx_journal (
    line_id        INTEGER PRIMARY KEY AUTOINCREMENT,
    journal_id     TEXT NOT NULL,
    transaction_id TEXT NOT NULL REFERENCES tlx_transactions(id),
    account_id     TEXT NOT NULL REFERENCES tlx_accounts(id),
    side           TEXT NOT NULL CHECK (side IN ('debit','credit')),
    amount_minor   INTEGER NOT NULL CHECK (amount_minor > 0),
    currency       TEXT NOT NULL,
    created_at     INTEGER NOT NULL
);
CREATE INDEX ix_tlx_journal_txn ON tlx_journal(transaction_id);
CREATE INDEX ix_tlx_journal_account ON tlx_journal(account_id);
CREATE TRIGGER trg_tlx_journal_no_update BEFORE UPDATE ON tlx_journal
BEGIN SELECT RAISE(ABORT, 'tlx_journal is append-only'); END;
CREATE TRIGGER trg_tlx_journal_no_delete BEFORE DELETE ON tlx_journal
BEGIN SELECT RAISE(ABORT, 'tlx_journal is append-only'); END;

CREATE TABLE tlx_users (
    id            TEXT PRIMARY KEY,
    username      TEXT NOT NULL UNIQUE,
    display_name  TEXT NOT NULL,
    roles         TEXT NOT NULL,
    password_hash TEXT NOT NULL,
    signing_pub   TEXT NOT NULL,
    signing_sealed TEXT NOT NULL,
    key_salt      TEXT NOT NULL,
    active        INTEGER NOT NULL DEFAULT 1,
    created_at    INTEGER NOT NULL
);

CREATE TABLE tlx_sessions (
    token_hash TEXT PRIMARY KEY,
    user_id    TEXT NOT NULL REFERENCES tlx_users(id),
    created_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL
);

CREATE TABLE tlx_approvals (
    id             TEXT PRIMARY KEY,
    transaction_id TEXT NOT NULL REFERENCES tlx_transactions(id),
    txn_version    INTEGER NOT NULL,
    txn_digest     TEXT NOT NULL,
    approver_id    TEXT NOT NULL REFERENCES tlx_users(id),
    decision       TEXT NOT NULL CHECK (decision IN ('approve','reject')),
    reason         TEXT NOT NULL DEFAULT '',
    signed_at      INTEGER NOT NULL,
    expires_at     INTEGER NOT NULL,
    public_key     TEXT NOT NULL,
    signature      TEXT NOT NULL,
    UNIQUE (transaction_id, txn_version, approver_id)
);
CREATE TRIGGER trg_tlx_approvals_no_update BEFORE UPDATE ON tlx_approvals
BEGIN SELECT RAISE(ABORT, 'approval records are immutable'); END;
CREATE TRIGGER trg_tlx_approvals_no_delete BEFORE DELETE ON tlx_approvals
BEGIN SELECT RAISE(ABORT, 'approval records are immutable'); END;

CREATE TABLE tlx_policy_rules (
    currency           TEXT NOT NULL,
    min_amount_minor   INTEGER NOT NULL,
    required_approvals INTEGER NOT NULL,
    PRIMARY KEY (currency, min_amount_minor)
);

CREATE TABLE tlx_settings (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE tlx_chain (
    seq          INTEGER PRIMARY KEY,
    event_id     TEXT NOT NULL UNIQUE,
    event_type   TEXT NOT NULL,
    subject_id   TEXT NOT NULL DEFAULT '',
    payload      TEXT NOT NULL,
    payload_hash TEXT NOT NULL,
    prev_hash    TEXT NOT NULL,
    hash         TEXT NOT NULL,
    created_at   INTEGER NOT NULL
);
CREATE INDEX ix_tlx_chain_subject ON tlx_chain(subject_id);
CREATE TRIGGER trg_tlx_chain_no_update BEFORE UPDATE ON tlx_chain
BEGIN SELECT RAISE(ABORT, 'tlx_chain is append-only'); END;
CREATE TRIGGER trg_tlx_chain_no_delete BEFORE DELETE ON tlx_chain
BEGIN SELECT RAISE(ABORT, 'tlx_chain is append-only'); END;

CREATE TABLE tlx_checkpoints (
    id                  INTEGER PRIMARY KEY AUTOINCREMENT,
    tree_size           INTEGER NOT NULL,
    head_hash           TEXT NOT NULL,
    merkle_root         TEXT NOT NULL,
    created_at          INTEGER NOT NULL,
    prev_checkpoint_hash TEXT NOT NULL,
    witness_id          TEXT NOT NULL,
    witness_public_key  TEXT NOT NULL,
    signature           TEXT NOT NULL,
    checkpoint_hash     TEXT NOT NULL UNIQUE
);
)SQL"},
        {2, "document store for investigation, sync and audit records", R"SQL(
CREATE TABLE tlx_documents (
    kind       TEXT NOT NULL,
    id         TEXT NOT NULL,
    status     TEXT NOT NULL DEFAULT '',
    subject    TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL,
    body       TEXT NOT NULL,
    PRIMARY KEY (kind, id)
);
CREATE INDEX ix_tlx_docs_status ON tlx_documents(kind, status);
CREATE INDEX ix_tlx_docs_subject ON tlx_documents(kind, subject);
CREATE INDEX ix_tlx_docs_created ON tlx_documents(kind, created_at);

CREATE TABLE tlx_audit (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    at         INTEGER NOT NULL,
    actor      TEXT NOT NULL,
    category   TEXT NOT NULL,
    message    TEXT NOT NULL,
    subject_id TEXT NOT NULL DEFAULT '',
    chain_seq  INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX ix_tlx_audit_subject ON tlx_audit(subject_id);
)SQL"},
        {3, "offline device event log (server side)", R"SQL(
CREATE TABLE tlx_offline_events (
    event_id        TEXT PRIMARY KEY,
    device_id       TEXT NOT NULL,
    device_seq      INTEGER NOT NULL,
    prev_device_hash TEXT NOT NULL,
    hash            TEXT NOT NULL,
    payload         TEXT NOT NULL,
    signature       TEXT NOT NULL,
    received_at     INTEGER NOT NULL,
    status          TEXT NOT NULL,
    result_txn_id   TEXT NOT NULL DEFAULT '',
    detail          TEXT NOT NULL DEFAULT '',
    UNIQUE (device_id, device_seq, hash)
);
CREATE INDEX ix_tlx_offline_device ON tlx_offline_events(device_id, device_seq);
)SQL"},
    };
    return list;
}

// Creates the database file 0600 BEFORE SQLite opens it; SQLite gives the
// -wal and -shm files the same permissions as the main database file.
const std::string& privateDatabasePath(const std::string& path) {
    if (path != ":memory:" && path.rfind("file:", 0) != 0) securefs::ensurePrivateFile(path);
    return path;
}

} // namespace

Store::Store(const std::string& path, const tetl::EncryptionManager& piiCrypto)
    : m_path(privateDatabasePath(path)), m_db(path), m_pii(piiCrypto) {
    migrate();
}

void Store::migrate() {
    m_db.exec(
        "CREATE TABLE IF NOT EXISTS tlx_schema_migrations ("
        " version INTEGER PRIMARY KEY, description TEXT NOT NULL, applied_at TEXT NOT NULL)");
    const int current = schemaVersion();
    for (const Migration& m : migrations()) {
        if (m.version <= current) continue;
        Transaction tx(m_db);
        m_db.exec(m.sql);
        auto st = m_db.statement("INSERT INTO tlx_schema_migrations (version, description, applied_at) VALUES (?1,?2,?3)");
        st.bind(1, static_cast<std::int64_t>(m.version));
        st.bind(2, std::string(m.description));
        st.bind(3, SystemClock().nowIso());
        st.step();
        tx.commit();
    }
}

int Store::schemaVersion() {
    auto st = m_db.statement("SELECT COALESCE(MAX(version),0) FROM tlx_schema_migrations");
    st.stepRow();
    return static_cast<int>(st.columnInt(0));
}

std::string Store::sealPii(const std::string& plaintext) const {
    const tetl::Ciphertext c = m_pii.encrypt(plaintext);
    return tetl::toHex(c.nonce) + ":" + tetl::toHex(c.tag) + ":" + tetl::toHex(c.data);
}

std::string Store::openPii(const std::string& sealed) const {
    if (sealed.empty()) return "";
    try {
        const std::size_t a = sealed.find(':');
        const std::size_t b = sealed.find(':', a + 1);
        if (a == std::string::npos || b == std::string::npos) return "[unreadable]";
        tetl::Ciphertext c{tetl::fromHex(sealed.substr(0, a)), tetl::fromHex(sealed.substr(a + 1, b - a - 1)),
                           tetl::fromHex(sealed.substr(b + 1))};
        return m_pii.decrypt(c);
    } catch (const std::exception&) {
        return "[unreadable]";
    }
}

} // namespace tlx

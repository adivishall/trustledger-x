#pragma once
// ===========================================================================
// TrustLedger X — storage/Repositories.h
//
// REPOSITORY PATTERN: each class translates between one aggregate and its
// SQL rows. Services never write SQL; repositories never make business
// decisions. All repositories borrow the Store (non-owning reference) —
// the Platform composition root owns the Store and outlives them.
//
// Typed tables are used for money-bearing data (accounts, transactions,
// journal, approvals, chain) so SQLite CHECK constraints and indexes apply.
// Supporting records (incidents, devices, conflicts, ...) use the generic
// DocumentRepository<T> template in Documents.h.
// ===========================================================================

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tlx/core/Money.h"
#include "tlx/core/Paged.h"
#include "tlx/crypto/ChainModel.h"
#include "tlx/domain/Account.h"
#include "tlx/domain/Ledger.h"
#include "tlx/domain/Security.h"
#include "tlx/domain/Transactions.h"

namespace tlx {

class Store;
class TransactionFactory;

// ---------------------------------------------------------------------------
class AccountRepository {
public:
    explicit AccountRepository(Store& store) : m_store(store) {}

    void insert(const Account& account);
    // Optimistic concurrency: fails with ConflictException if the stored
    // version is not `expectedVersion`.
    void update(const Account& account, std::int64_t expectedVersion);
    std::optional<Account> find(const std::string& id) const;
    std::vector<Account> all() const;
    // `search` matches the account id or the (decrypted) holder name,
    // case-insensitively; holder names are sealed at rest, so that part of the
    // filter runs in memory after the SQL kind/status filter.
    PagedResult<Account> list(PageRequest page, const std::string& kindFilter = "", const std::string& statusFilter = "",
                              const std::string& search = "") const;
    void ensureExternal(Currency c, std::int64_t atMs);
    std::int64_t count() const;

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
struct TransactionFilter {
    std::string state;
    std::string kind;
    std::string accountId;      // matches source OR destination
    std::string search;         // id substring
    std::string category;
    std::string createdBy;
    std::optional<std::int64_t> fromMs;
    std::optional<std::int64_t> toMs;
};

class TransactionStore {
public:
    TransactionStore(Store& store, const TransactionFactory& factory) : m_store(store), m_factory(factory) {}

    void insert(const FinancialTransaction& txn, const std::string& requestHash);
    void update(const FinancialTransaction& txn);   // state/version/amount fields
    std::unique_ptr<FinancialTransaction> find(const std::string& id) const;
    // (id, requestHash) of an earlier submission with the same key.
    std::optional<std::pair<std::string, std::string>> findByIdempotencyKey(const std::string& createdBy,
                                                                           const std::string& key) const;
    PagedResult<std::unique_ptr<FinancialTransaction>> list(const TransactionFilter& f, PageRequest page) const;
    std::vector<std::unique_ptr<FinancialTransaction>> byState(const std::string& state, std::size_t limit) const;
    std::vector<std::unique_ptr<FinancialTransaction>> dueScheduled(std::int64_t nowMs) const;
    std::vector<std::unique_ptr<FinancialTransaction>> compensationsOf(const std::string& originalId) const;
    std::vector<std::unique_ptr<FinancialTransaction>> all() const;   // analytics/bench
    Money completedRefunds(const std::string& originalId, Currency c) const;
    bool hasLiveReversal(const std::string& originalId, const std::string& excludingId) const;
    // Sum of completed outgoing amounts from a customer account since `sinceMs`.
    Money debitedSince(const std::string& accountId, Currency c, std::int64_t sinceMs) const;
    std::map<std::string, std::int64_t> countByState() const;

private:
    Store& m_store;
    const TransactionFactory& m_factory;
};

// ---------------------------------------------------------------------------
struct JournalLine {
    std::int64_t lineId{0};
    std::string journalId;
    std::string transactionId;
    std::string accountId;
    Side side{Side::Debit};
    Money amount;
    std::int64_t createdAtMs{0};
};

class JournalRepository {
public:
    explicit JournalRepository(Store& store) : m_store(store) {}

    void append(const JournalEntry& entry);
    std::vector<JournalLine> forTransaction(const std::string& txnId) const;
    PagedResult<JournalLine> forAccount(const std::string& accountId, PageRequest page) const;
    // Balance of every account recomputed purely from journal lines.
    std::map<std::string, std::int64_t> balancesFromJournal() const;
    std::int64_t lineCount() const;

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
class UserRepository {
public:
    explicit UserRepository(Store& store) : m_store(store) {}

    void insert(const User& user, std::int64_t atMs);
    void update(const User& user);
    std::optional<User> findById(const std::string& id) const;
    std::optional<User> findByUsername(const std::string& username) const;
    std::vector<User> all() const;

    // Sessions: only the SHA-256 of the bearer token is stored.
    void createSession(const std::string& tokenHash, const std::string& userId, std::int64_t at, std::int64_t expires);
    std::optional<std::string> sessionUser(const std::string& tokenHash, std::int64_t nowMs) const;
    void deleteSession(const std::string& tokenHash);
    void purgeExpiredSessions(std::int64_t nowMs);

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
class ApprovalRepository {
public:
    explicit ApprovalRepository(Store& store) : m_store(store) {}
    void insert(const ApprovalRecord& a);
    std::vector<ApprovalRecord> forTransaction(const std::string& txnId) const;
    PagedResult<ApprovalRecord> recent(PageRequest page) const;

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
class SettingsRepository {
public:
    explicit SettingsRepository(Store& store) : m_store(store) {}
    ApprovalPolicy loadPolicy() const;
    void savePolicy(const ApprovalPolicy& policy);
    std::optional<std::string> get(const std::string& key) const;
    void put(const std::string& key, const std::string& value);

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
class ChainRepository {
public:
    explicit ChainRepository(Store& store) : m_store(store) {}

    // Appends within the CALLER's SQLite transaction (atomic with the
    // business change that produced the event).
    ChainEvent append(const std::string& type, const std::string& subjectId, const std::string& payload,
                      std::int64_t atMs);
    std::optional<ChainEvent> head() const;
    std::optional<ChainEvent> bySeq(std::int64_t seq) const;
    std::vector<ChainEvent> range(std::int64_t fromSeq, std::int64_t toSeq) const;   // inclusive
    std::vector<ChainEvent> forSubject(const std::string& subjectId) const;
    std::vector<std::string> hashesUpTo(std::int64_t seq) const;                     // Merkle leaves
    std::int64_t count() const;

private:
    Store& m_store;
};

class CheckpointRepository {
public:
    explicit CheckpointRepository(Store& store) : m_store(store) {}
    void insert(Checkpoint& cp);
    std::optional<Checkpoint> latest() const;
    std::vector<Checkpoint> recent(std::size_t limit) const;
    std::optional<Checkpoint> covering(std::int64_t seq) const;   // first checkpoint with treeSize >= seq
    bool contains(const std::string& checkpointHash) const;

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
struct AuditEntry {
    std::int64_t id{0};
    std::int64_t atMs{0};
    std::string actor;
    std::string category;
    std::string message;
    std::string subjectId;
    std::int64_t chainSeq{0};
};

class AuditLogRepository {
public:
    explicit AuditLogRepository(Store& store) : m_store(store) {}
    void add(const AuditEntry& e);
    PagedResult<AuditEntry> list(PageRequest page, const std::string& subjectFilter = "") const;

private:
    Store& m_store;
};

} // namespace tlx

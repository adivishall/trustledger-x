// TrustLedger X — storage/Repositories.cpp
#include "tlx/storage/Repositories.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/storage/Store.h"

#include <cctype>
#include <sstream>
#include <variant>

namespace tlx {

using Stmt = tetl::Database::Statement;

namespace {

Currency currencyOrThrow(const std::string& code) {
    const auto c = currencyFromCode(code);
    if (!c) throw StorageException("Stored currency code '" + code + "' is not supported.");
    return *c;
}

std::optional<std::int64_t> optionalInt(Stmt& st, int idx) {
    if (st.columnIsNull(idx)) return std::nullopt;
    return st.columnInt(idx);
}

void bindOptional(Stmt& st, int idx, const std::optional<std::int64_t>& v) {
    if (v) st.bind(idx, *v); else st.bindNull(idx);
}

// Dynamic WHERE builder with typed bind values (std::variant).
struct SqlFilter {
    std::string where;
    std::vector<std::variant<std::string, std::int64_t>> params;

    void add(const std::string& clause, std::variant<std::string, std::int64_t> value) {
        where += where.empty() ? " WHERE " : " AND ";
        where += clause;
        params.push_back(std::move(value));
    }
    int bindAll(Stmt& st) const {
        int i = 1;
        for (const auto& p : params) {
            std::visit([&](const auto& v) { st.bind(i, v); }, p);
            ++i;
        }
        return i;
    }
};

} // namespace

// ===========================================================================
// Accounts
// ===========================================================================
namespace {
const char* kAccountCols =
    "id, holder_sealed, currency, kind, status, balance_minor, per_txn_limit, daily_limit, created_at, version";

Account rowToAccount(Store& store, Stmt& st) {
    const Currency cur = currencyOrThrow(st.columnText(2));
    std::optional<Money> perTxn, daily;
    if (auto v = optionalInt(st, 6)) perTxn = Money::fromMinor(*v, cur);
    if (auto v = optionalInt(st, 7)) daily = Money::fromMinor(*v, cur);
    return Account::restore(st.columnText(0), store.openPii(st.columnText(1)), cur,
                            parseOrThrow<AccountKind>(st.columnText(3), "account kind"),
                            parseOrThrow<AccountStatus>(st.columnText(4), "account status"),
                            Money::fromMinor(st.columnInt(5), cur), perTxn, daily, st.columnInt(8),
                            st.columnInt(9));
}
} // namespace

void AccountRepository::insert(const Account& a) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_accounts (id, holder_sealed, currency, kind, status, balance_minor, per_txn_limit, "
        "daily_limit, created_at, updated_at, version) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?9,?10)");
    st.bind(1, a.id());
    st.bind(2, m_store.sealPii(a.holderName()));
    st.bind(3, std::string(currencyCode(a.currency())));
    st.bind(4, std::string(toString(a.kind())));
    st.bind(5, std::string(toString(a.status())));
    st.bind(6, a.balance().minorUnits());
    bindOptional(st, 7, a.perTransactionLimit() ? std::optional<std::int64_t>(a.perTransactionLimit()->minorUnits()) : std::nullopt);
    bindOptional(st, 8, a.dailyDebitLimit() ? std::optional<std::int64_t>(a.dailyDebitLimit()->minorUnits()) : std::nullopt);
    st.bind(9, a.createdAtMs());
    st.bind(10, a.version());
    try {
        st.step();
    } catch (const tetl::sqlite_error& e) {
        if (std::string(e.what()).find("UNIQUE") != std::string::npos) {
            throw ConflictException("Account '" + a.id() + "' already exists.");
        }
        throw StorageException(e.what());
    }
}

void AccountRepository::update(const Account& a, std::int64_t expectedVersion) {
    auto st = m_store.db().statement(
        "UPDATE tlx_accounts SET status=?2, balance_minor=?3, per_txn_limit=?4, daily_limit=?5, updated_at=?6, "
        "version=?7 WHERE id=?1 AND version=?8");
    st.bind(1, a.id());
    st.bind(2, std::string(toString(a.status())));
    st.bind(3, a.balance().minorUnits());
    bindOptional(st, 4, a.perTransactionLimit() ? std::optional<std::int64_t>(a.perTransactionLimit()->minorUnits()) : std::nullopt);
    bindOptional(st, 5, a.dailyDebitLimit() ? std::optional<std::int64_t>(a.dailyDebitLimit()->minorUnits()) : std::nullopt);
    st.bind(6, SystemClock().nowMillis());
    st.bind(7, expectedVersion + 1);
    st.bind(8, expectedVersion);
    st.step();
    if (m_store.db().changes() != 1) {
        throw ConflictException("Account '" + a.id() + "' was modified concurrently; retry the operation.");
    }
}

std::optional<Account> AccountRepository::find(const std::string& id) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kAccountCols + " FROM tlx_accounts WHERE id = ?1");
    st.bind(1, id);
    if (!st.stepRow()) return std::nullopt;
    return rowToAccount(m_store, st);
}

std::vector<Account> AccountRepository::all() const {
    auto st = m_store.db().statement(std::string("SELECT ") + kAccountCols + " FROM tlx_accounts ORDER BY created_at, id");
    std::vector<Account> out;
    while (st.stepRow()) out.push_back(rowToAccount(m_store, st));
    return out;
}

PagedResult<Account> AccountRepository::list(PageRequest page, const std::string& kindFilter,
                                             const std::string& statusFilter, const std::string& search) const {
    page = page.normalized();
    SqlFilter f;
    if (!kindFilter.empty()) f.add("kind = ?", kindFilter);
    if (!statusFilter.empty()) f.add("status = ?", statusFilter);
    if (!search.empty()) {
        auto lower = [](std::string s) {
            for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return s;
        };
        const std::string needle = lower(search);
        auto st = m_store.db().statement(std::string("SELECT ") + kAccountCols + " FROM tlx_accounts" + f.where +
                                         " ORDER BY kind, created_at, id");
        f.bindAll(st);
        std::vector<Account> matches;
        while (st.stepRow()) {
            Account a = rowToAccount(m_store, st);
            if (lower(a.id()).find(needle) != std::string::npos || lower(a.holderName()).find(needle) != std::string::npos) {
                matches.push_back(std::move(a));
            }
        }
        PagedResult<Account> out;
        out.total = static_cast<std::int64_t>(matches.size());
        out.page = page.page;
        out.pageSize = page.pageSize;
        for (std::size_t i = static_cast<std::size_t>(page.offset());
             i < matches.size() && out.items.size() < static_cast<std::size_t>(page.pageSize); ++i) {
            out.items.push_back(matches[i]);
        }
        return out;
    }
    auto countSt = m_store.db().statement("SELECT COUNT(*) FROM tlx_accounts" + f.where);
    f.bindAll(countSt);
    countSt.stepRow();
    PagedResult<Account> out;
    out.total = countSt.columnInt(0);
    out.page = page.page;
    out.pageSize = page.pageSize;
    auto st = m_store.db().statement(std::string("SELECT ") + kAccountCols + " FROM tlx_accounts" + f.where +
                                     " ORDER BY kind, created_at, id LIMIT ? OFFSET ?");
    int i = f.bindAll(st);
    st.bind(i, page.pageSize);
    st.bind(i + 1, page.offset());
    while (st.stepRow()) out.items.push_back(rowToAccount(m_store, st));
    return out;
}

void AccountRepository::ensureExternal(Currency c, std::int64_t atMs) {
    if (find(externalAccountId(c))) return;
    insert(Account(externalAccountId(c), std::string("External world (") + currencyCode(c) + ")", c,
                   AccountKind::External, atMs));
}

std::int64_t AccountRepository::count() const {
    auto st = m_store.db().statement("SELECT COUNT(*) FROM tlx_accounts WHERE kind <> 'external'");
    st.stepRow();
    return st.columnInt(0);
}

// ===========================================================================
// Transactions
// ===========================================================================
namespace {
const char* kTxnCols =
    "id, kind, state, amount_minor, currency, source_id, destination_id, original_id, memo_sealed, category, "
    "created_by, idempotency_key, scheduled_for, origin_device, required_approvals, version, refunded_minor, "
    "failure_reason, created_at, updated_at, executed_at";

std::unique_ptr<FinancialTransaction> rowToTxn(Store& store, const TransactionFactory& factory, Stmt& st) {
    const Currency cur = currencyOrThrow(st.columnText(4));
    TransactionSpec spec;
    spec.kind = st.columnText(1);
    spec.amount = Money::fromMinor(st.columnInt(3), cur);
    spec.sourceAccountId = st.columnText(5);
    spec.destinationAccountId = st.columnText(6);
    spec.originalTransactionId = st.columnText(7);
    spec.memo = store.openPii(st.columnText(8));
    spec.category = st.columnText(9);
    spec.createdBy = st.columnText(10);
    spec.idempotencyKey = st.columnText(11);
    spec.scheduledForMs = optionalInt(st, 12);
    spec.originDeviceId = st.columnText(13);
    FinancialTransaction::PersistedState ps;
    ps.state = parseOrThrow<TransactionState>(st.columnText(2), "transaction state");
    ps.requiredApprovals = static_cast<int>(st.columnInt(14));
    ps.version = static_cast<int>(st.columnInt(15));
    ps.refundedMinor = st.columnInt(16);
    ps.failureReason = st.columnText(17);
    ps.updatedAtMs = st.columnInt(19);
    ps.executedAtMs = optionalInt(st, 20);
    return factory.rehydrate(spec, st.columnText(0), st.columnInt(18), ps);
}

SqlFilter txnFilter(const TransactionFilter& f) {
    SqlFilter s;
    if (!f.state.empty()) s.add("state = ?", f.state);
    if (!f.kind.empty()) s.add("kind = ?", f.kind);
    if (!f.category.empty()) s.add("category = ?", f.category);
    if (!f.createdBy.empty()) s.add("created_by = ?", f.createdBy);
    if (!f.search.empty()) s.add("instr(id, ?) > 0", f.search);
    if (f.fromMs) s.add("created_at >= ?", *f.fromMs);
    if (f.toMs) s.add("created_at <= ?", *f.toMs);
    if (!f.accountId.empty()) {
        s.where += s.where.empty() ? " WHERE " : " AND ";
        s.where += "(source_id = ? OR destination_id = ?)";
        s.params.push_back(f.accountId);
        s.params.push_back(f.accountId);
    }
    return s;
}
} // namespace

void TransactionStore::insert(const FinancialTransaction& t, const std::string& requestHash) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_transactions (id, kind, state, amount_minor, currency, source_id, destination_id, "
        "original_id, memo_sealed, category, created_by, idempotency_key, request_hash, scheduled_for, "
        "origin_device, required_approvals, version, digest, refunded_minor, failure_reason, created_at, "
        "updated_at, executed_at) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,"
        "?21,?22,?23)");
    st.bind(1, t.id());
    st.bind(2, std::string(t.kindName()));
    st.bind(3, std::string(toString(t.state())));
    st.bind(4, t.amount().minorUnits());
    st.bind(5, std::string(currencyCode(t.amount().currency())));
    st.bind(6, t.sourceAccountId());
    st.bind(7, t.destinationAccountId());
    st.bind(8, t.originalTransactionId());
    st.bind(9, t.memo().empty() ? std::string() : m_store.sealPii(t.memo()));
    st.bind(10, t.category());
    st.bind(11, t.createdBy());
    st.bind(12, t.idempotencyKey());
    st.bind(13, requestHash);
    bindOptional(st, 14, t.scheduledForMs());
    st.bind(15, t.originDeviceId());
    st.bind(16, static_cast<std::int64_t>(t.requiredApprovals()));
    st.bind(17, static_cast<std::int64_t>(t.version()));
    st.bind(18, t.digest());
    st.bind(19, t.refundedAmount().minorUnits());
    st.bind(20, t.failureReason());
    st.bind(21, t.createdAtMs());
    st.bind(22, t.updatedAtMs());
    bindOptional(st, 23, t.executedAtMs());
    try {
        st.step();
    } catch (const tetl::sqlite_error& e) {
        if (std::string(e.what()).find("UNIQUE") != std::string::npos) {
            throw ConflictException("Duplicate transaction submission (idempotency key already used).");
        }
        throw StorageException(e.what());
    }
}

void TransactionStore::update(const FinancialTransaction& t) {
    auto st = m_store.db().statement(
        "UPDATE tlx_transactions SET state=?2, amount_minor=?3, memo_sealed=?4, required_approvals=?5, version=?6, "
        "digest=?7, refunded_minor=?8, failure_reason=?9, updated_at=?10, executed_at=?11 WHERE id=?1");
    st.bind(1, t.id());
    st.bind(2, std::string(toString(t.state())));
    st.bind(3, t.amount().minorUnits());
    st.bind(4, t.memo().empty() ? std::string() : m_store.sealPii(t.memo()));
    st.bind(5, static_cast<std::int64_t>(t.requiredApprovals()));
    st.bind(6, static_cast<std::int64_t>(t.version()));
    st.bind(7, t.digest());
    st.bind(8, t.refundedAmount().minorUnits());
    st.bind(9, t.failureReason());
    st.bind(10, t.updatedAtMs());
    bindOptional(st, 11, t.executedAtMs());
    st.step();
    if (m_store.db().changes() != 1) throw NotFoundException("Transaction '" + t.id() + "' not found for update.");
}

std::unique_ptr<FinancialTransaction> TransactionStore::find(const std::string& id) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kTxnCols + " FROM tlx_transactions WHERE id = ?1");
    st.bind(1, id);
    if (!st.stepRow()) return nullptr;
    return rowToTxn(m_store, m_factory, st);
}

std::optional<std::pair<std::string, std::string>> TransactionStore::findByIdempotencyKey(
    const std::string& createdBy, const std::string& key) const {
    if (key.empty()) return std::nullopt;
    auto st = m_store.db().statement(
        "SELECT id, request_hash FROM tlx_transactions WHERE created_by = ?1 AND idempotency_key = ?2");
    st.bind(1, createdBy);
    st.bind(2, key);
    if (!st.stepRow()) return std::nullopt;
    return std::make_pair(st.columnText(0), st.columnText(1));
}

PagedResult<std::unique_ptr<FinancialTransaction>> TransactionStore::list(const TransactionFilter& f,
                                                                          PageRequest page) const {
    page = page.normalized();
    const SqlFilter sf = txnFilter(f);
    auto countSt = m_store.db().statement("SELECT COUNT(*) FROM tlx_transactions" + sf.where);
    sf.bindAll(countSt);
    countSt.stepRow();
    PagedResult<std::unique_ptr<FinancialTransaction>> out;
    out.total = countSt.columnInt(0);
    out.page = page.page;
    out.pageSize = page.pageSize;
    auto st = m_store.db().statement(std::string("SELECT ") + kTxnCols + " FROM tlx_transactions" + sf.where +
                                     " ORDER BY created_at DESC, id DESC LIMIT ? OFFSET ?");
    const int i = sf.bindAll(st);
    st.bind(i, page.pageSize);
    st.bind(i + 1, page.offset());
    while (st.stepRow()) out.items.push_back(rowToTxn(m_store, m_factory, st));
    return out;
}

std::vector<std::unique_ptr<FinancialTransaction>> TransactionStore::byState(const std::string& state,
                                                                             std::size_t limit) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kTxnCols +
                                     " FROM tlx_transactions WHERE state = ?1 ORDER BY created_at LIMIT ?2");
    st.bind(1, state);
    st.bind(2, static_cast<std::int64_t>(limit));
    std::vector<std::unique_ptr<FinancialTransaction>> out;
    while (st.stepRow()) out.push_back(rowToTxn(m_store, m_factory, st));
    return out;
}

std::vector<std::unique_ptr<FinancialTransaction>> TransactionStore::dueScheduled(std::int64_t nowMs) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kTxnCols +
                                     " FROM tlx_transactions WHERE state = 'scheduled' AND scheduled_for <= ?1 "
                                     "ORDER BY scheduled_for, id");
    st.bind(1, nowMs);
    std::vector<std::unique_ptr<FinancialTransaction>> out;
    while (st.stepRow()) out.push_back(rowToTxn(m_store, m_factory, st));
    return out;
}

std::vector<std::unique_ptr<FinancialTransaction>> TransactionStore::compensationsOf(const std::string& originalId) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kTxnCols +
                                     " FROM tlx_transactions WHERE original_id = ?1 ORDER BY created_at");
    st.bind(1, originalId);
    std::vector<std::unique_ptr<FinancialTransaction>> out;
    while (st.stepRow()) out.push_back(rowToTxn(m_store, m_factory, st));
    return out;
}

std::vector<std::unique_ptr<FinancialTransaction>> TransactionStore::all() const {
    auto st = m_store.db().statement(std::string("SELECT ") + kTxnCols + " FROM tlx_transactions ORDER BY created_at, id");
    std::vector<std::unique_ptr<FinancialTransaction>> out;
    while (st.stepRow()) out.push_back(rowToTxn(m_store, m_factory, st));
    return out;
}

Money TransactionStore::completedRefunds(const std::string& originalId, Currency c) const {
    auto st = m_store.db().statement(
        "SELECT COALESCE(SUM(amount_minor),0) FROM tlx_transactions WHERE original_id = ?1 AND kind = 'refund' "
        "AND state = 'completed'");
    st.bind(1, originalId);
    st.stepRow();
    return Money::fromMinor(st.columnInt(0), c);
}

bool TransactionStore::hasLiveReversal(const std::string& originalId, const std::string& excludingId) const {
    auto st = m_store.db().statement(
        "SELECT 1 FROM tlx_transactions WHERE original_id = ?1 AND kind = 'reversal' AND id <> ?2 AND state NOT IN "
        "('failed','rejected','expired','cancelled') LIMIT 1");
    st.bind(1, originalId);
    st.bind(2, excludingId);
    return st.stepRow();
}

Money TransactionStore::debitedSince(const std::string& accountId, Currency c, std::int64_t sinceMs) const {
    auto st = m_store.db().statement(
        "SELECT COALESCE(SUM(amount_minor),0) FROM tlx_transactions WHERE source_id = ?1 AND kind IN "
        "('debit','transfer') AND state IN ('completed','disputed','reversed') AND executed_at >= ?2");
    st.bind(1, accountId);
    st.bind(2, sinceMs);
    st.stepRow();
    return Money::fromMinor(st.columnInt(0), c);
}

std::map<std::string, std::int64_t> TransactionStore::countByState() const {
    auto st = m_store.db().statement("SELECT state, COUNT(*) FROM tlx_transactions GROUP BY state");
    std::map<std::string, std::int64_t> out;
    while (st.stepRow()) out[st.columnText(0)] = st.columnInt(1);
    return out;
}

// ===========================================================================
// Journal
// ===========================================================================
void JournalRepository::append(const JournalEntry& entry) {
    entry.requireBalanced();
    auto st = m_store.db().statement(
        "INSERT INTO tlx_journal (journal_id, transaction_id, account_id, side, amount_minor, currency, created_at) "
        "VALUES (?1,?2,?3,?4,?5,?6,?7)");
    for (const Posting& p : entry.lines()) {
        st.reset();
        st.bind(1, entry.journalId());
        st.bind(2, entry.transactionId());
        st.bind(3, p.accountId);
        st.bind(4, std::string(toString(p.side)));
        st.bind(5, p.amount.minorUnits());
        st.bind(6, std::string(currencyCode(p.amount.currency())));
        st.bind(7, entry.createdAtMs());
        st.step();
    }
}

namespace {
JournalLine rowToLine(Stmt& st) {
    JournalLine l;
    l.lineId = st.columnInt(0);
    l.journalId = st.columnText(1);
    l.transactionId = st.columnText(2);
    l.accountId = st.columnText(3);
    l.side = parseOrThrow<Side>(st.columnText(4), "side");
    l.amount = Money::fromMinor(st.columnInt(5), currencyOrThrow(st.columnText(6)));
    l.createdAtMs = st.columnInt(7);
    return l;
}
const char* kLineCols = "line_id, journal_id, transaction_id, account_id, side, amount_minor, currency, created_at";
} // namespace

std::vector<JournalLine> JournalRepository::forTransaction(const std::string& txnId) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kLineCols +
                                     " FROM tlx_journal WHERE transaction_id = ?1 ORDER BY line_id");
    st.bind(1, txnId);
    std::vector<JournalLine> out;
    while (st.stepRow()) out.push_back(rowToLine(st));
    return out;
}

PagedResult<JournalLine> JournalRepository::forAccount(const std::string& accountId, PageRequest page) const {
    page = page.normalized();
    auto c = m_store.db().statement("SELECT COUNT(*) FROM tlx_journal WHERE account_id = ?1");
    c.bind(1, accountId);
    c.stepRow();
    PagedResult<JournalLine> out;
    out.total = c.columnInt(0);
    out.page = page.page;
    out.pageSize = page.pageSize;
    auto st = m_store.db().statement(std::string("SELECT ") + kLineCols +
                                     " FROM tlx_journal WHERE account_id = ?1 ORDER BY line_id DESC LIMIT ?2 OFFSET ?3");
    st.bind(1, accountId);
    st.bind(2, page.pageSize);
    st.bind(3, page.offset());
    while (st.stepRow()) out.items.push_back(rowToLine(st));
    return out;
}

std::map<std::string, std::int64_t> JournalRepository::balancesFromJournal() const {
    auto st = m_store.db().statement(
        "SELECT account_id, SUM(CASE side WHEN 'credit' THEN amount_minor ELSE -amount_minor END) "
        "FROM tlx_journal GROUP BY account_id");
    std::map<std::string, std::int64_t> out;
    while (st.stepRow()) out[st.columnText(0)] = st.columnInt(1);
    return out;
}

std::int64_t JournalRepository::lineCount() const {
    auto st = m_store.db().statement("SELECT COUNT(*) FROM tlx_journal");
    st.stepRow();
    return st.columnInt(0);
}

// ===========================================================================
// Users & sessions
// ===========================================================================
namespace {
std::string rolesToCsv(const std::set<Role>& roles) {
    std::string out;
    for (Role r : roles) {
        if (!out.empty()) out += ",";
        out += toString(r);
    }
    return out;
}
std::set<Role> rolesFromCsv(const std::string& csv) {
    std::set<Role> out;
    std::stringstream ss(csv);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) out.insert(parseOrThrow<Role>(item, "role"));
    }
    return out;
}
const char* kUserCols = "id, username, display_name, roles, password_hash, signing_pub, signing_sealed, key_salt, active";
User rowToUser(Stmt& st) {
    User u(st.columnText(0), st.columnText(1), st.columnText(2), rolesFromCsv(st.columnText(3)));
    u.setCredentials(st.columnText(4), st.columnText(5), st.columnText(6), st.columnText(7));
    u.setActive(st.columnInt(8) != 0);
    return u;
}
} // namespace

void UserRepository::insert(const User& u, std::int64_t atMs) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_users (id, username, display_name, roles, password_hash, signing_pub, signing_sealed, "
        "key_salt, active, created_at) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)");
    st.bind(1, u.id());
    st.bind(2, u.username());
    st.bind(3, u.displayName());
    st.bind(4, rolesToCsv(u.roles()));
    st.bind(5, u.passwordHash());
    st.bind(6, u.signingPublicKey());
    st.bind(7, u.sealedSigningKey());
    st.bind(8, u.keySalt());
    st.bind(9, static_cast<std::int64_t>(u.active() ? 1 : 0));
    st.bind(10, atMs);
    try {
        st.step();
    } catch (const tetl::sqlite_error& e) {
        if (std::string(e.what()).find("UNIQUE") != std::string::npos) {
            throw ConflictException("Username '" + u.username() + "' is already taken.");
        }
        throw StorageException(e.what());
    }
}

void UserRepository::update(const User& u) {
    auto st = m_store.db().statement(
        "UPDATE tlx_users SET display_name=?2, roles=?3, password_hash=?4, signing_pub=?5, signing_sealed=?6, "
        "key_salt=?7, active=?8 WHERE id=?1");
    st.bind(1, u.id());
    st.bind(2, u.displayName());
    st.bind(3, rolesToCsv(u.roles()));
    st.bind(4, u.passwordHash());
    st.bind(5, u.signingPublicKey());
    st.bind(6, u.sealedSigningKey());
    st.bind(7, u.keySalt());
    st.bind(8, static_cast<std::int64_t>(u.active() ? 1 : 0));
    st.step();
}

std::optional<User> UserRepository::findById(const std::string& id) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kUserCols + " FROM tlx_users WHERE id = ?1");
    st.bind(1, id);
    if (!st.stepRow()) return std::nullopt;
    return rowToUser(st);
}

std::optional<User> UserRepository::findByUsername(const std::string& username) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kUserCols + " FROM tlx_users WHERE username = ?1");
    st.bind(1, username);
    if (!st.stepRow()) return std::nullopt;
    return rowToUser(st);
}

std::vector<User> UserRepository::all() const {
    auto st = m_store.db().statement(std::string("SELECT ") + kUserCols + " FROM tlx_users ORDER BY created_at, username");
    std::vector<User> out;
    while (st.stepRow()) out.push_back(rowToUser(st));
    return out;
}

void UserRepository::createSession(const std::string& tokenHash, const std::string& userId, std::int64_t at,
                                   std::int64_t expires) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_sessions (token_hash, user_id, created_at, expires_at) VALUES (?1,?2,?3,?4)");
    st.bind(1, tokenHash);
    st.bind(2, userId);
    st.bind(3, at);
    st.bind(4, expires);
    st.step();
}

std::optional<std::string> UserRepository::sessionUser(const std::string& tokenHash, std::int64_t nowMs) const {
    auto st = m_store.db().statement("SELECT user_id FROM tlx_sessions WHERE token_hash = ?1 AND expires_at > ?2");
    st.bind(1, tokenHash);
    st.bind(2, nowMs);
    if (!st.stepRow()) return std::nullopt;
    return st.columnText(0);
}

void UserRepository::deleteSession(const std::string& tokenHash) {
    auto st = m_store.db().statement("DELETE FROM tlx_sessions WHERE token_hash = ?1");
    st.bind(1, tokenHash);
    st.step();
}

void UserRepository::purgeExpiredSessions(std::int64_t nowMs) {
    auto st = m_store.db().statement("DELETE FROM tlx_sessions WHERE expires_at <= ?1");
    st.bind(1, nowMs);
    st.step();
}

// ===========================================================================
// Approvals
// ===========================================================================
namespace {
const char* kApprovalCols =
    "id, transaction_id, txn_version, txn_digest, approver_id, decision, reason, signed_at, expires_at, public_key, "
    "signature";
ApprovalRecord rowToApproval(Stmt& st) {
    ApprovalRecord a;
    a.id = st.columnText(0);
    a.transactionId = st.columnText(1);
    a.transactionVersion = static_cast<int>(st.columnInt(2));
    a.transactionDigest = st.columnText(3);
    a.approverId = st.columnText(4);
    a.decision = st.columnText(5) == "approve" ? ApprovalDecision::Approve : ApprovalDecision::Reject;
    a.reason = st.columnText(6);
    a.signedAtMs = st.columnInt(7);
    a.expiresAtMs = st.columnInt(8);
    a.publicKeyHex = st.columnText(9);
    a.signatureHex = st.columnText(10);
    return a;
}
} // namespace

void ApprovalRepository::insert(const ApprovalRecord& a) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_approvals (id, transaction_id, txn_version, txn_digest, approver_id, decision, reason, "
        "signed_at, expires_at, public_key, signature) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)");
    st.bind(1, a.id);
    st.bind(2, a.transactionId);
    st.bind(3, static_cast<std::int64_t>(a.transactionVersion));
    st.bind(4, a.transactionDigest);
    st.bind(5, a.approverId);
    st.bind(6, std::string(toString(a.decision)));
    st.bind(7, a.reason);
    st.bind(8, a.signedAtMs);
    st.bind(9, a.expiresAtMs);
    st.bind(10, a.publicKeyHex);
    st.bind(11, a.signatureHex);
    try {
        st.step();
    } catch (const tetl::sqlite_error& e) {
        if (std::string(e.what()).find("UNIQUE") != std::string::npos) {
            throw ConflictException("You have already decided on this version of the transaction.");
        }
        throw StorageException(e.what());
    }
}

std::vector<ApprovalRecord> ApprovalRepository::forTransaction(const std::string& txnId) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kApprovalCols +
                                     " FROM tlx_approvals WHERE transaction_id = ?1 ORDER BY signed_at");
    st.bind(1, txnId);
    std::vector<ApprovalRecord> out;
    while (st.stepRow()) out.push_back(rowToApproval(st));
    return out;
}

PagedResult<ApprovalRecord> ApprovalRepository::recent(PageRequest page) const {
    page = page.normalized();
    auto c = m_store.db().statement("SELECT COUNT(*) FROM tlx_approvals");
    c.stepRow();
    PagedResult<ApprovalRecord> out;
    out.total = c.columnInt(0);
    out.page = page.page;
    out.pageSize = page.pageSize;
    auto st = m_store.db().statement(std::string("SELECT ") + kApprovalCols +
                                     " FROM tlx_approvals ORDER BY signed_at DESC LIMIT ?1 OFFSET ?2");
    st.bind(1, page.pageSize);
    st.bind(2, page.offset());
    while (st.stepRow()) out.items.push_back(rowToApproval(st));
    return out;
}

// ===========================================================================
// Settings & policy
// ===========================================================================
ApprovalPolicy SettingsRepository::loadPolicy() const {
    ApprovalPolicy policy;
    auto st = m_store.db().statement(
        "SELECT currency, min_amount_minor, required_approvals FROM tlx_policy_rules ORDER BY currency, min_amount_minor");
    std::vector<ApprovalRule> rules;
    while (st.stepRow()) {
        rules.push_back({currencyOrThrow(st.columnText(0)), st.columnInt(1), static_cast<int>(st.columnInt(2))});
    }
    if (!rules.empty()) policy.setRules(std::move(rules));
    const auto validity = get("approval_validity_ms");
    const auto expiry = get("pending_expiry_ms");
    if (validity && expiry) policy.setDurations(std::stoll(*validity), std::stoll(*expiry));
    return policy;
}

void SettingsRepository::savePolicy(const ApprovalPolicy& policy) {
    m_store.db().exec("DELETE FROM tlx_policy_rules");
    auto st = m_store.db().statement(
        "INSERT INTO tlx_policy_rules (currency, min_amount_minor, required_approvals) VALUES (?1,?2,?3)");
    for (const ApprovalRule& r : policy.rules()) {
        st.reset();
        st.bind(1, std::string(currencyCode(r.currency)));
        st.bind(2, r.minAmountMinor);
        st.bind(3, static_cast<std::int64_t>(r.requiredApprovals));
        st.step();
    }
    put("approval_validity_ms", std::to_string(policy.approvalValidityMs()));
    put("pending_expiry_ms", std::to_string(policy.pendingExpiryMs()));
}

std::optional<std::string> SettingsRepository::get(const std::string& key) const {
    auto st = m_store.db().statement("SELECT value FROM tlx_settings WHERE key = ?1");
    st.bind(1, key);
    if (!st.stepRow()) return std::nullopt;
    return st.columnText(0);
}

void SettingsRepository::put(const std::string& key, const std::string& value) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_settings (key, value) VALUES (?1, ?2) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    st.bind(1, key);
    st.bind(2, value);
    st.step();
}

// ===========================================================================
// Event chain & checkpoints
// ===========================================================================
namespace {
const char* kEventCols = "seq, event_id, event_type, subject_id, payload, payload_hash, prev_hash, hash, created_at";
ChainEvent rowToEvent(Stmt& st) {
    ChainEvent e;
    e.seq = st.columnInt(0);
    e.eventId = st.columnText(1);
    e.type = st.columnText(2);
    e.subjectId = st.columnText(3);
    e.payload = st.columnText(4);
    e.payloadHash = st.columnText(5);
    e.prevHash = st.columnText(6);
    e.hash = st.columnText(7);
    e.createdAtMs = st.columnInt(8);
    return e;
}
} // namespace

ChainEvent ChainRepository::append(const std::string& type, const std::string& subjectId, const std::string& payload,
                                   std::int64_t atMs) {
    const auto prev = head();
    ChainEvent e;
    e.seq = prev ? prev->seq + 1 : 1;
    e.eventId = randomId("EVT", 10);
    e.type = type;
    e.subjectId = subjectId;
    e.payload = payload;
    e.payloadHash = ChainEvent::computePayloadHash(payload);
    e.prevHash = prev ? prev->hash : ChainEvent::genesisHash();
    e.createdAtMs = atMs;
    e.hash = ChainEvent::computeHash(e);
    auto st = m_store.db().statement(
        "INSERT INTO tlx_chain (seq, event_id, event_type, subject_id, payload, payload_hash, prev_hash, hash, "
        "created_at) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9)");
    st.bind(1, e.seq);
    st.bind(2, e.eventId);
    st.bind(3, e.type);
    st.bind(4, e.subjectId);
    st.bind(5, e.payload);
    st.bind(6, e.payloadHash);
    st.bind(7, e.prevHash);
    st.bind(8, e.hash);
    st.bind(9, e.createdAtMs);
    st.step();
    return e;
}

std::optional<ChainEvent> ChainRepository::head() const {
    auto st = m_store.db().statement(std::string("SELECT ") + kEventCols + " FROM tlx_chain ORDER BY seq DESC LIMIT 1");
    if (!st.stepRow()) return std::nullopt;
    return rowToEvent(st);
}

std::optional<ChainEvent> ChainRepository::bySeq(std::int64_t seq) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kEventCols + " FROM tlx_chain WHERE seq = ?1");
    st.bind(1, seq);
    if (!st.stepRow()) return std::nullopt;
    return rowToEvent(st);
}

std::vector<ChainEvent> ChainRepository::range(std::int64_t fromSeq, std::int64_t toSeq) const {
    // ORDER BY rowid-free physical order would hide reordering attacks; we
    // read in seq order and let the verifier check seq continuity.
    auto st = m_store.db().statement(std::string("SELECT ") + kEventCols +
                                     " FROM tlx_chain WHERE seq >= ?1 AND seq <= ?2 ORDER BY seq");
    st.bind(1, fromSeq);
    st.bind(2, toSeq);
    std::vector<ChainEvent> out;
    while (st.stepRow()) out.push_back(rowToEvent(st));
    return out;
}

std::vector<ChainEvent> ChainRepository::forSubject(const std::string& subjectId) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kEventCols +
                                     " FROM tlx_chain WHERE subject_id = ?1 ORDER BY seq");
    st.bind(1, subjectId);
    std::vector<ChainEvent> out;
    while (st.stepRow()) out.push_back(rowToEvent(st));
    return out;
}

std::vector<std::string> ChainRepository::hashesUpTo(std::int64_t seq) const {
    auto st = m_store.db().statement("SELECT hash FROM tlx_chain WHERE seq <= ?1 ORDER BY seq");
    st.bind(1, seq);
    std::vector<std::string> out;
    while (st.stepRow()) out.push_back(st.columnText(0));
    return out;
}

std::int64_t ChainRepository::count() const {
    auto st = m_store.db().statement("SELECT COUNT(*) FROM tlx_chain");
    st.stepRow();
    return st.columnInt(0);
}

namespace {
const char* kCheckpointCols =
    "id, tree_size, head_hash, merkle_root, created_at, prev_checkpoint_hash, witness_id, witness_public_key, "
    "signature, checkpoint_hash";
Checkpoint rowToCheckpoint(Stmt& st) {
    Checkpoint c;
    c.id = st.columnInt(0);
    c.treeSize = st.columnInt(1);
    c.headHash = st.columnText(2);
    c.merkleRoot = st.columnText(3);
    c.createdAtMs = st.columnInt(4);
    c.previousCheckpointHash = st.columnText(5);
    c.witnessId = st.columnText(6);
    c.witnessPublicKey = st.columnText(7);
    c.signature = st.columnText(8);
    c.checkpointHash = st.columnText(9);
    return c;
}
} // namespace

void CheckpointRepository::insert(Checkpoint& cp) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_checkpoints (tree_size, head_hash, merkle_root, created_at, prev_checkpoint_hash, "
        "witness_id, witness_public_key, signature, checkpoint_hash) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9)");
    st.bind(1, cp.treeSize);
    st.bind(2, cp.headHash);
    st.bind(3, cp.merkleRoot);
    st.bind(4, cp.createdAtMs);
    st.bind(5, cp.previousCheckpointHash);
    st.bind(6, cp.witnessId);
    st.bind(7, cp.witnessPublicKey);
    st.bind(8, cp.signature);
    st.bind(9, cp.checkpointHash);
    st.step();
    cp.id = m_store.db().lastInsertRowid();
}

std::optional<Checkpoint> CheckpointRepository::latest() const {
    auto st = m_store.db().statement(std::string("SELECT ") + kCheckpointCols +
                                     " FROM tlx_checkpoints ORDER BY id DESC LIMIT 1");
    if (!st.stepRow()) return std::nullopt;
    return rowToCheckpoint(st);
}

std::vector<Checkpoint> CheckpointRepository::recent(std::size_t limit) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kCheckpointCols +
                                     " FROM tlx_checkpoints ORDER BY id DESC LIMIT ?1");
    st.bind(1, static_cast<std::int64_t>(limit));
    std::vector<Checkpoint> out;
    while (st.stepRow()) out.push_back(rowToCheckpoint(st));
    return out;
}

std::optional<Checkpoint> CheckpointRepository::covering(std::int64_t seq) const {
    auto st = m_store.db().statement(std::string("SELECT ") + kCheckpointCols +
                                     " FROM tlx_checkpoints WHERE tree_size >= ?1 ORDER BY tree_size ASC, id ASC LIMIT 1");
    st.bind(1, seq);
    if (!st.stepRow()) return std::nullopt;
    return rowToCheckpoint(st);
}

bool CheckpointRepository::contains(const std::string& checkpointHash) const {
    auto st = m_store.db().statement("SELECT 1 FROM tlx_checkpoints WHERE checkpoint_hash = ?1");
    st.bind(1, checkpointHash);
    return st.stepRow();
}

// ===========================================================================
// Audit log
// ===========================================================================
void AuditLogRepository::add(const AuditEntry& e) {
    auto st = m_store.db().statement(
        "INSERT INTO tlx_audit (at, actor, category, message, subject_id, chain_seq) VALUES (?1,?2,?3,?4,?5,?6)");
    st.bind(1, e.atMs);
    st.bind(2, e.actor);
    st.bind(3, e.category);
    st.bind(4, e.message);
    st.bind(5, e.subjectId);
    st.bind(6, e.chainSeq);
    st.step();
}

PagedResult<AuditEntry> AuditLogRepository::list(PageRequest page, const std::string& subjectFilter) const {
    page = page.normalized();
    SqlFilter f;
    if (!subjectFilter.empty()) f.add("subject_id = ?", subjectFilter);
    auto c = m_store.db().statement("SELECT COUNT(*) FROM tlx_audit" + f.where);
    f.bindAll(c);
    c.stepRow();
    PagedResult<AuditEntry> out;
    out.total = c.columnInt(0);
    out.page = page.page;
    out.pageSize = page.pageSize;
    auto st = m_store.db().statement("SELECT id, at, actor, category, message, subject_id, chain_seq FROM tlx_audit" +
                                     f.where + " ORDER BY id DESC LIMIT ? OFFSET ?");
    const int i = f.bindAll(st);
    st.bind(i, page.pageSize);
    st.bind(i + 1, page.offset());
    while (st.stepRow()) {
        AuditEntry e;
        e.id = st.columnInt(0);
        e.atMs = st.columnInt(1);
        e.actor = st.columnText(2);
        e.category = st.columnText(3);
        e.message = st.columnText(4);
        e.subjectId = st.columnText(5);
        e.chainSeq = st.columnInt(6);
        out.items.push_back(std::move(e));
    }
    return out;
}

} // namespace tlx

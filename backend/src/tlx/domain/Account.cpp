// TrustLedger X — domain/Account.cpp + Ledger.cpp
#include "tlx/domain/Account.h"
#include "tlx/domain/Ledger.h"

#include "tlx/core/Errors.h"

namespace tlx {

std::string externalAccountId(Currency c) { return std::string("EXT-") + currencyCode(c); }

Account::Account(std::string id, std::string holderName, Currency currency, AccountKind kind,
                 std::int64_t createdAtMs)
    : m_id(std::move(id)),
      m_holderName(std::move(holderName)),
      m_currency(currency),
      m_kind(kind),
      m_balance(Money::zero(currency)),
      m_createdAtMs(createdAtMs) {
    if (m_id.empty() || m_id.size() > 64) throw ValidationException("Account id must be 1..64 characters.");
    if (m_holderName.empty() || m_holderName.size() > 200) {
        throw ValidationException("Account holder name must be 1..200 characters.");
    }
}

Account Account::restore(std::string id, std::string holderName, Currency currency, AccountKind kind,
                         AccountStatus status, Money balance, std::optional<Money> perTxnLimit,
                         std::optional<Money> dailyDebitLimit, std::int64_t createdAtMs, std::int64_t version) {
    Account a(std::move(id), std::move(holderName), currency, kind, createdAtMs);
    if (balance.currency() != currency) throw StorageException("Stored balance currency mismatch for " + a.m_id);
    a.m_status = status;
    a.m_balance = balance;
    a.m_perTxnLimit = std::move(perTxnLimit);
    a.m_dailyDebitLimit = std::move(dailyDebitLimit);
    a.m_version = version;
    return a;
}

void Account::freeze() {
    if (m_status != AccountStatus::Active) throw StateTransitionException("Only active accounts can be frozen.");
    if (m_kind == AccountKind::External) throw ValidationException("System accounts cannot be frozen.");
    m_status = AccountStatus::Frozen;
}

void Account::unfreeze() {
    if (m_status != AccountStatus::Frozen) throw StateTransitionException("Account is not frozen.");
    m_status = AccountStatus::Active;
}

void Account::close() {
    if (m_status == AccountStatus::Closed) throw StateTransitionException("Account is already closed.");
    if (!m_balance.isZero()) throw ValidationException("Only accounts with a zero balance can be closed.");
    if (m_kind == AccountKind::External) throw ValidationException("System accounts cannot be closed.");
    m_status = AccountStatus::Closed;
}

void Account::setLimits(std::optional<Money> perTransaction, std::optional<Money> dailyDebit) {
    for (const auto* lim : {&perTransaction, &dailyDebit}) {
        if (*lim && (lim->value().currency() != m_currency || !lim->value().isPositive())) {
            throw ValidationException("Limits must be positive amounts in the account currency.");
        }
    }
    m_perTxnLimit = std::move(perTransaction);
    m_dailyDebitLimit = std::move(dailyDebit);
}

void Account::applyPosting(const Posting& posting) {
    m_balance += posting.signedEffect();   // Money::operator+= (checked, same currency)
    ++m_version;
}

// ---------------------------------------------------------------------------
// JournalEntry
// ---------------------------------------------------------------------------
JournalEntry::JournalEntry(std::string journalId, std::string transactionId, std::vector<Posting> lines,
                           std::int64_t createdAtMs)
    : m_journalId(std::move(journalId)),
      m_transactionId(std::move(transactionId)),
      m_lines(std::move(lines)),
      m_createdAtMs(createdAtMs) {}

std::map<Currency, std::pair<Money, Money>> JournalEntry::totalsByCurrency() const {
    std::map<Currency, std::pair<Money, Money>> totals;
    for (const Posting& p : m_lines) {
        auto it = totals.find(p.amount.currency());
        if (it == totals.end()) {
            it = totals.emplace(p.amount.currency(),
                                std::make_pair(Money::zero(p.amount.currency()), Money::zero(p.amount.currency())))
                     .first;
        }
        (p.side == Side::Debit ? it->second.first : it->second.second) += p.amount;
    }
    return totals;
}

bool JournalEntry::isBalanced() const {
    if (m_lines.size() < 2) return false;
    for (const auto& kv : totalsByCurrency()) {
        if (kv.second.first != kv.second.second) return false;
    }
    return true;
}

void JournalEntry::requireBalanced() const {
    if (m_lines.size() < 2) throw ValidationException("A journal entry needs at least two legs.");
    for (const Posting& p : m_lines) {
        if (!p.amount.isPositive()) throw ValidationException("Every journal leg must have a positive amount.");
    }
    if (!isBalanced()) throw ValidationException("Journal entry is not balanced (debits != credits).");
}

// ---------------------------------------------------------------------------
// PostingEngine — validate on copies, then commit (strong guarantee)
// ---------------------------------------------------------------------------
void PostingEngine::apply(const JournalEntry& entry, std::map<std::string, Account*>& accounts) {
    entry.requireBalanced();

    // Phase 1: simulate on copies of the balances.
    std::map<std::string, Money> projected;
    for (const Posting& p : entry.lines()) {
        auto it = accounts.find(p.accountId);
        if (it == accounts.end() || it->second == nullptr) {
            throw ValidationException("Journal references unknown account " + p.accountId + ".");
        }
        const Account& acc = *it->second;
        if (acc.currency() != p.amount.currency()) {
            throw CurrencyMismatchException("Leg currency does not match account " + acc.id() + ".");
        }
        if (acc.status() == AccountStatus::Closed) throw TransactionException("Account " + acc.id() + " is closed.");
        if (acc.status() == AccountStatus::Frozen && p.side == Side::Debit) {
            throw TransactionException("Account " + acc.id() + " is frozen; debits are blocked.");
        }
        auto [pit, inserted] = projected.emplace(acc.id(), acc.balance());
        (void)inserted;
        pit->second += p.signedEffect();
    }
    for (const auto& [id, balance] : projected) {
        const Account& acc = *accounts.at(id);
        if (balance.isNegative() && !acc.allowsNegativeBalance()) {
            throw InsufficientFundsException("Insufficient funds in " + id + ": available " +
                                             acc.balance().format() + ".");
        }
    }

    // Phase 2: commit — cannot fail (same-currency additions already proven).
    for (const Posting& p : entry.lines()) accounts.at(p.accountId)->applyPosting(p);
}

} // namespace tlx

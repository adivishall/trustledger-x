#pragma once
// ===========================================================================
// TrustLedger X — domain/Account.h
//
// Account: an encapsulated balance holder.
//
// ENCAPSULATION is the point of this class:
//   * m_balance is private and there is NO public setter.
//   * The only code allowed to move a balance is the double-entry
//     PostingEngine (declared `friend`), and it only does so while applying a
//     balanced JournalEntry. Every balance change therefore has a matching
//     counter-entry somewhere else.
//   * Status changes (freeze / close) go through validated member functions.
//
// Balance convention used throughout the ledger:
//   Credit leg  -> balance increases,  Debit leg -> balance decreases.
// Customer accounts may never go below zero (no overdraft). The per-currency
// External account represents the outside world (cash in / cash out) and is
// allowed to go negative: its balance is minus the money that entered the
// system, so the SUM of all balances in a currency is always zero — the
// reconciliation invariant checked by ReconciliationService.
// ===========================================================================

#include <cstdint>
#include <optional>
#include <string>

#include "tlx/core/Money.h"
#include "tlx/domain/Enums.h"

namespace tlx {

class PostingEngine;
struct Posting;

class Account {
public:
    Account(std::string id, std::string holderName, Currency currency, AccountKind kind,
            std::int64_t createdAtMs);

    // Rehydration from storage (repository only) — restores persisted state.
    static Account restore(std::string id, std::string holderName, Currency currency, AccountKind kind,
                           AccountStatus status, Money balance, std::optional<Money> perTxnLimit,
                           std::optional<Money> dailyDebitLimit, std::int64_t createdAtMs, std::int64_t version);

    const std::string& id() const noexcept { return m_id; }
    const std::string& holderName() const noexcept { return m_holderName; }
    Currency currency() const noexcept { return m_currency; }
    AccountKind kind() const noexcept { return m_kind; }
    AccountStatus status() const noexcept { return m_status; }
    const Money& balance() const noexcept { return m_balance; }
    std::int64_t createdAtMs() const noexcept { return m_createdAtMs; }
    std::int64_t version() const noexcept { return m_version; }   // optimistic concurrency
    const std::optional<Money>& perTransactionLimit() const noexcept { return m_perTxnLimit; }
    const std::optional<Money>& dailyDebitLimit() const noexcept { return m_dailyDebitLimit; }

    bool allowsNegativeBalance() const noexcept { return m_kind == AccountKind::External; }
    // Envelope hold accounts (HLD-<device>-<currency>) are internal accounts
    // owned by the offline-sync service: only envelope funding, envelope
    // spends and envelope release may move money in or out of them.
    static bool isEnvelopeHoldId(const std::string& id) noexcept { return id.rfind("HLD-", 0) == 0; }
    bool isEnvelopeHold() const noexcept { return m_kind == AccountKind::Internal && isEnvelopeHoldId(m_id); }
    // External (EXT-*) and envelope-hold accounts: no direct postings, no
    // status or limit changes by users.
    bool isSystemManaged() const noexcept { return m_kind == AccountKind::External || isEnvelopeHold(); }
    bool isActive() const noexcept { return m_status == AccountStatus::Active; }

    // Validated state changes.
    void freeze();
    void unfreeze();
    void close();   // only with a zero balance
    void setLimits(std::optional<Money> perTransaction, std::optional<Money> dailyDebit);

private:
    friend class PostingEngine;     // the ONLY writer of m_balance
    void applyPosting(const Posting& posting);

    std::string m_id;
    std::string m_holderName;
    Currency m_currency;
    AccountKind m_kind;
    AccountStatus m_status{AccountStatus::Active};
    Money m_balance;
    std::optional<Money> m_perTxnLimit;
    std::optional<Money> m_dailyDebitLimit;
    std::int64_t m_createdAtMs{0};
    std::int64_t m_version{0};
};

// System account naming: one External account per currency.
std::string externalAccountId(Currency c);

} // namespace tlx

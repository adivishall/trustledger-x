#pragma once
// ===========================================================================
// TrustLedger X — domain/Ledger.h
//
// Double-entry bookkeeping primitives.
//
//   Posting       — one leg: (account, Debit|Credit, positive Money)
//   JournalEntry  — the set of legs produced by ONE financial event. It is
//                   valid only if, per currency, Σdebits == Σcredits.
//   PostingEngine — applies a JournalEntry to in-memory Account objects
//                   ALL-OR-NOTHING: it first checks every rule on scratch
//                   copies, and only if all pass does it mutate the real
//                   accounts (strong exception guarantee). Persistence of the
//                   same change happens inside one SQLite transaction in the
//                   repository layer, so a failed transfer can never leave
//                   one account debited without the matching credit.
// ===========================================================================

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "tlx/core/Money.h"
#include "tlx/domain/Enums.h"

namespace tlx {

class Account;

struct Posting {
    std::string accountId;
    Side side{Side::Debit};
    Money amount;

    // The signed effect on the account balance (credit-normal convention).
    Money signedEffect() const { return side == Side::Credit ? amount : -amount; }
};

class JournalEntry {
public:
    JournalEntry(std::string journalId, std::string transactionId, std::vector<Posting> lines,
                 std::int64_t createdAtMs);

    const std::string& journalId() const noexcept { return m_journalId; }
    const std::string& transactionId() const noexcept { return m_transactionId; }
    const std::vector<Posting>& lines() const noexcept { return m_lines; }
    std::int64_t createdAtMs() const noexcept { return m_createdAtMs; }

    // Per-currency totals; balanced iff debits == credits in every currency.
    std::map<Currency, std::pair<Money, Money>> totalsByCurrency() const;
    bool isBalanced() const;
    void requireBalanced() const;   // throws ValidationException

private:
    std::string m_journalId;
    std::string m_transactionId;
    std::vector<Posting> m_lines;
    std::int64_t m_createdAtMs;
};

class PostingEngine {
public:
    // accounts: every account referenced by the entry, keyed by id.
    // Throws InsufficientFundsException / ValidationException and leaves
    // all accounts untouched on failure.
    static void apply(const JournalEntry& entry, std::map<std::string, Account*>& accounts);
};

} // namespace tlx

#pragma once
// ===========================================================================
// TrustLedger X — services/TransactionEngine.h
//
// The financial transaction engine: lifecycle, multi-party authorization,
// double-entry execution, compensations, disputes and scheduling.
//
// Polymorphism in action: every method below works on
// `FinancialTransaction&` and calls validate()/postings()/applyToOriginal()
// virtually. There is no switch on the transaction kind anywhere in this
// class (contrast with audit finding A-1 on the original code).
//
// Lifecycle (TransactionStateMachine enforces every arrow):
//
//   Draft -> PendingValidation -> PendingApproval --approvals--> Approved
//                     |                 |  \--reject--> Rejected
//                     |                 \--timeout--> Expired
//                     \--(no approval needed)--> Approved
//   Approved -> Scheduled (future date) -> Processing
//   Approved -> Processing -> Completed | Failed
//   Completed -> Disputed -> Completed | Reversed ;  Completed -> Reversed
//
// Concurrency: callers hold the Platform mutex (single SQLite writer).
// Within that, every state change + ledger change + chain event is one
// SQLite transaction (UnitOfWork). Retries with the same idempotency key
// return the original transaction instead of creating a duplicate.
// ===========================================================================

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tlx/core/Paged.h"
#include "tlx/domain/Security.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/Records.h"
#include "tlx/services/UnitOfWork.h"
#include "tlx/storage/Repositories.h"

namespace tlx {

class Clock;

struct TransactionDetail {
    std::unique_ptr<FinancialTransaction> txn;
    std::vector<ApprovalRecord> approvals;
    int validApprovals{0};
    std::vector<JournalLine> journal;
    std::vector<ChainEvent> events;
    std::vector<std::unique_ptr<FinancialTransaction>> compensations;
    std::vector<Dispute> disputes;
    std::vector<TransactionState> nextStates;
};

class TransactionEngine {
public:
    // Rejects user-supplied requests that name an envelope hold account
    // (HLD-*): those accounts move only through envelope funding, envelope
    // spends and envelope release, all initiated by SyncService itself.
    static void rejectSystemManagedAccounts(const std::string& sourceAccountId, const std::string& destinationAccountId);
    // Ended without moving money: failed, rejected, expired or cancelled.
    static bool isUnsuccessfulTerminal(TransactionState s) noexcept;
    // Signs a message with the acting user's key; returns signature, sets public key.
    using Signer = std::function<std::string(const std::string& message, std::string& publicKeyOut)>;
    // Reliability testing: invoked at named points inside execution. A hook
    // that throws simulates a crash between database operations.
    using FaultHook = std::function<void(const std::string& point)>;

    TransactionEngine(Store& store, const Clock& clock, const TransactionFactory& factory, DomainEventBus& bus);

    struct SubmitResult {
        std::unique_ptr<FinancialTransaction> txn;
        bool replayed{false};   // true when an idempotent retry returned the original
    };

    // preAuthorized: skip the approval policy (used for offline spends that
    // are covered by a spending envelope that was itself authorized).
    SubmitResult submit(TransactionSpec spec, const std::string& actorId, bool preAuthorized = false);
    std::unique_ptr<FinancialTransaction> execute(const std::string& txnId, const std::string& actorId);
    std::unique_ptr<FinancialTransaction> decide(const std::string& txnId, const User& approver,
                                                 ApprovalDecision decision, const std::string& reason,
                                                 const Signer& signer);
    std::unique_ptr<FinancialTransaction> amend(const std::string& txnId, const std::string& actorId,
                                                std::optional<Money> newAmount, std::optional<std::string> newMemo);
    std::unique_ptr<FinancialTransaction> cancel(const std::string& txnId, const User& actor, const std::string& reason);

    Dispute openDispute(const std::string& txnId, const std::string& actorId, const std::string& reason);
    Dispute resolveDispute(const std::string& disputeId, const std::string& actorId, bool upheld,
                           const std::string& resolution);
    PagedResult<Dispute> disputes(PageRequest page, const std::string& status) const;

    struct TickReport {
        int executed{0};
        int failed{0};
        int expired{0};
    };
    TickReport runDue();   // scheduler tick: due scheduled txns + approval expiry

    TransactionDetail detail(const std::string& txnId) const;
    PagedResult<std::unique_ptr<FinancialTransaction>> list(const TransactionFilter& filter, PageRequest page) const;
    std::vector<std::unique_ptr<FinancialTransaction>> pendingApprovals(std::size_t limit) const;

    // Counts approvals that are valid FOR THE CURRENT VERSION: matching
    // digest + version, unexpired, signature-verified, distinct approvers.
    int validApprovalCount(const FinancialTransaction& txn, const std::vector<ApprovalRecord>& approvals,
                           std::int64_t nowMs) const;

    ApprovalPolicy policy() const;
    void updatePolicy(const ApprovalPolicy& policy, const std::string& actorId);

    void setFaultHook(FaultHook hook) { m_fault = std::move(hook); }
    const TransactionFactory& factory() const noexcept { return m_factory; }

private:
    std::unique_ptr<FinancialTransaction> load(const std::string& txnId) const;
    std::unique_ptr<FinancialTransaction> executeLoaded(std::unique_ptr<FinancialTransaction> txn,
                                                        const std::string& actorId);
    std::unique_ptr<FinancialTransaction> recordFailure(const std::string& txnId, const std::string& actorId,
                                                        const std::string& reason);
    void checkLimits(const FinancialTransaction& txn, const std::vector<Posting>& legs,
                     const LedgerView& view, std::int64_t nowMs) const;
    void fault(const char* point) const { if (m_fault) m_fault(point); }
    static std::string requestHash(const TransactionSpec& spec);
    tetl::json::Value txnPayload(const FinancialTransaction& txn) const;

    Store& m_store;
    const Clock& m_clock;
    const TransactionFactory& m_factory;
    DomainEventBus& m_bus;
    mutable AccountRepository m_accounts;
    mutable TransactionStore m_txns;
    mutable JournalRepository m_journal;
    mutable ApprovalRepository m_approvals;
    mutable SettingsRepository m_settings;
    mutable ChainRepository m_chain;
    mutable DocumentRepository<Dispute> m_disputes;
    FaultHook m_fault;
};

// ---------------------------------------------------------------------------
// AccountService — opening and administering accounts.
// ---------------------------------------------------------------------------
struct AccountDetail {
    Account account;
    std::int64_t journalBalanceMinor{0};
    bool reconciled{true};
    PagedResult<JournalLine> recentLines;
};

class AccountService {
public:
    AccountService(Store& store, const Clock& clock, DomainEventBus& bus);

    Account open(const std::string& holderName, Currency currency, AccountKind kind, const std::string& actorId,
                 const std::string& requestedId = "");
    Account setStatus(const std::string& accountId, const std::string& action, const std::string& actorId);
    Account setLimits(const std::string& accountId, std::optional<Money> perTxn, std::optional<Money> daily,
                      const std::string& actorId);
    PagedResult<Account> list(PageRequest page, const std::string& kind, const std::string& status = "",
                              const std::string& search = "") const;
    AccountDetail detail(const std::string& accountId, PageRequest linesPage) const;

private:
    Store& m_store;
    const Clock& m_clock;
    DomainEventBus& m_bus;
    mutable AccountRepository m_accounts;
    mutable JournalRepository m_journal;
    mutable ChainRepository m_chain;
};

} // namespace tlx

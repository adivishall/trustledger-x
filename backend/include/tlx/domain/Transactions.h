#pragma once
// ===========================================================================
// TrustLedger X — domain/Transactions.h
//
// The financial transaction hierarchy (INHERITANCE + RUNTIME POLYMORPHISM).
//
//                 FinancialTransaction   (abstract base)
//     ┌─────────────┬──────────┼────────────┬──────────────┐
//  Credit         Debit     Transfer      Refund        Reversal
//  (cash in)   (cash out)  (A -> B)   (partial undo)  (full undo)
//
// What varies per type is expressed as VIRTUAL FUNCTIONS, so the engine
// processes any transaction through a FinancialTransaction& without a single
// switch on the type:
//
//   validate(view)           type-specific business rules (calls base first)
//   postings(view)           the double-entry legs the type produces
//   applyToOriginal(orig)    side-effect on the referenced transaction
//                            (Refund records a partial refund, Reversal
//                            marks the original Reversed). Default: none.
//   writeTypeFields(json)    type-specific serialization (canonical form)
//   describe()               human sentence for audit/UI
//   clone()                  polymorphic copy (Prototype) used for versioning
//
// Non-virtual "template methods" in the base (canonicalJson(), digest(),
// transitionTo()) fix the parts that must NOT vary — e.g. how the digest that
// approvers sign is computed.
//
// What is deliberately NOT a subclass (composition instead of inheritance):
//   * Scheduling     — any type can carry scheduledFor; the Scheduler
//                      service executes it when due.
//   * Multi-party approval — any type can require N approvals; the
//                      ApprovalPolicy decides, ApprovalRecords are separate
//                      objects bound to the transaction digest.
// Making "ScheduledTransfer", "ApprovedScheduledRefund", ... subclasses would
// explode the hierarchy combinatorially.
// ===========================================================================

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tlx/core/Money.h"
#include "tlx/domain/Enums.h"
#include "tlx/domain/Ledger.h"
#include "util/Json.h"

namespace tlx {

class Account;
class FinancialTransaction;

// Read-only view of ledger state that validation/posting logic may consult.
// An INTERFACE: the engine supplies a database-backed implementation, unit
// tests supply an in-memory one (dependency inversion).
class LedgerView {
public:
    virtual ~LedgerView() = default;
    virtual const Account* findAccount(const std::string& id) const = 0;
    virtual const FinancialTransaction* findTransaction(const std::string& id) const = 0;
    // Sum of COMPLETED refunds against `originalId`.
    virtual Money refundedAmount(const std::string& originalId, Currency c) const = 0;
    // True when a reversal of `originalId` (other than `excludingId`) exists
    // that has not failed / been rejected / expired / been cancelled.
    virtual bool hasLiveReversal(const std::string& originalId, const std::string& excludingId) const = 0;
};

// Input record used by the factory (all creation paths converge here).
struct TransactionSpec {
    std::string kind;                     // "credit" | "debit" | "transfer" | "refund" | "reversal"
    std::optional<Money> amount;          // reversal may omit (defaults to original amount)
    std::string sourceAccountId;
    std::string destinationAccountId;
    std::string originalTransactionId;    // refund / reversal
    std::string memo;
    std::string category;
    std::string createdBy;
    std::string idempotencyKey;
    std::optional<std::int64_t> scheduledForMs;
    std::string originDeviceId;           // set for offline-recorded transactions
};

class TransactionStateMachine {
public:
    static bool canTransition(TransactionState from, TransactionState to) noexcept;
    static void require(TransactionState from, TransactionState to);   // throws StateTransitionException
    static std::vector<TransactionState> nextStates(TransactionState from);
};

class FinancialTransaction {
public:
    virtual ~FinancialTransaction() = default;

    // ---- polymorphic behaviour -------------------------------------------
    virtual TransactionKind kind() const noexcept = 0;
    virtual void validate(const LedgerView& view) const;   // base checks; overrides add rules
    virtual std::vector<Posting> postings(const LedgerView& view) const = 0;
    virtual void applyToOriginal(FinancialTransaction& original, std::int64_t atMs) const;
    virtual std::string describe() const = 0;
    virtual std::unique_ptr<FinancialTransaction> clone() const = 0;
    // Account limits (per-transaction / daily) apply to ordinary outflows but
    // not to corrective compensations — overridden by CompensatingTransaction.
    virtual bool subjectToLimits() const noexcept { return true; }

    // ---- identity & data (read-only outside the class) -------------------
    const std::string& id() const noexcept { return m_id; }
    const char* kindName() const noexcept { return toString(kind()); }
    const Money& amount() const noexcept { return m_amount; }
    const std::string& sourceAccountId() const noexcept { return m_source; }
    const std::string& destinationAccountId() const noexcept { return m_destination; }
    const std::string& originalTransactionId() const noexcept { return m_original; }
    const std::string& memo() const noexcept { return m_memo; }
    const std::string& category() const noexcept { return m_category; }
    const std::string& createdBy() const noexcept { return m_createdBy; }
    const std::string& idempotencyKey() const noexcept { return m_idempotencyKey; }
    const std::string& originDeviceId() const noexcept { return m_originDeviceId; }
    const std::optional<std::int64_t>& scheduledForMs() const noexcept { return m_scheduledForMs; }
    std::int64_t createdAtMs() const noexcept { return m_createdAtMs; }
    std::int64_t updatedAtMs() const noexcept { return m_updatedAtMs; }
    std::optional<std::int64_t> executedAtMs() const noexcept { return m_executedAtMs; }
    TransactionState state() const noexcept { return m_state; }
    int version() const noexcept { return m_version; }
    int requiredApprovals() const noexcept { return m_requiredApprovals; }
    const Money& refundedAmount() const noexcept { return m_refunded; }
    const std::string& failureReason() const noexcept { return m_failureReason; }

    // ---- template methods (fixed algorithm, not overridable) -------------
    // Canonical JSON of every field an approver is authorising. Approvals
    // sign SHA-256 of exactly this string, so ANY edit changes the digest and
    // invalidates earlier approvals (requirement: a changed transaction must
    // not inherit approvals of a previous version).
    std::string canonicalJson() const;
    std::string digest() const;

    // ---- controlled mutation ---------------------------------------------
    void transitionTo(TransactionState next, std::int64_t atMs, const std::string& reason = "");
    void setRequiredApprovals(int n);
    // Edit while pending approval; bumps the version (=> new digest).
    void amend(std::optional<Money> newAmount, std::optional<std::string> newMemo, std::int64_t atMs);
    void recordRefund(const Money& amount, std::int64_t atMs);

    // Rehydration from storage (repository / factory only).
    struct PersistedState {
        TransactionState state{TransactionState::Draft};
        int version{1};
        int requiredApprovals{0};
        std::int64_t refundedMinor{0};
        std::string failureReason;
        std::int64_t updatedAtMs{0};
        std::optional<std::int64_t> executedAtMs;
    };
    void restoreState(const PersistedState& s);

protected:
    FinancialTransaction(std::string id, const TransactionSpec& spec, Money amount, std::int64_t createdAtMs);
    FinancialTransaction(const FinancialTransaction&) = default;   // for clone()
    FinancialTransaction& operator=(const FinancialTransaction&) = delete;

    // Hook for subclasses to add fields to the canonical form.
    virtual void writeTypeFields(tetl::json::Value& out) const;

    // Shared validation helper for subclasses.
    const Account& requireUsableAccount(const LedgerView& view, const std::string& accountId,
                                        const char* role) const;

private:
    std::string m_id;
    Money m_amount;
    std::string m_source;
    std::string m_destination;
    std::string m_original;
    std::string m_memo;
    std::string m_category;
    std::string m_createdBy;
    std::string m_idempotencyKey;
    std::string m_originDeviceId;
    std::optional<std::int64_t> m_scheduledForMs;
    std::int64_t m_createdAtMs;
    std::int64_t m_updatedAtMs;
    std::optional<std::int64_t> m_executedAtMs;
    TransactionState m_state{TransactionState::Draft};
    int m_version{1};
    int m_requiredApprovals{0};
    Money m_refunded;
    std::string m_failureReason;
};

// ---------------------------------------------------------------------------
class CreditTransaction final : public FinancialTransaction {
public:
    CreditTransaction(std::string id, const TransactionSpec& spec, Money amount, std::int64_t at)
        : FinancialTransaction(std::move(id), spec, amount, at) {}
    TransactionKind kind() const noexcept override { return TransactionKind::Credit; }
    void validate(const LedgerView& view) const override;
    std::vector<Posting> postings(const LedgerView& view) const override;
    std::string describe() const override;
    std::unique_ptr<FinancialTransaction> clone() const override {
        return std::unique_ptr<FinancialTransaction>(new CreditTransaction(*this));
    }
};

class DebitTransaction final : public FinancialTransaction {
public:
    DebitTransaction(std::string id, const TransactionSpec& spec, Money amount, std::int64_t at)
        : FinancialTransaction(std::move(id), spec, amount, at) {}
    TransactionKind kind() const noexcept override { return TransactionKind::Debit; }
    void validate(const LedgerView& view) const override;
    std::vector<Posting> postings(const LedgerView& view) const override;
    std::string describe() const override;
    std::unique_ptr<FinancialTransaction> clone() const override {
        return std::unique_ptr<FinancialTransaction>(new DebitTransaction(*this));
    }
};

class TransferTransaction final : public FinancialTransaction {
public:
    TransferTransaction(std::string id, const TransactionSpec& spec, Money amount, std::int64_t at)
        : FinancialTransaction(std::move(id), spec, amount, at) {}
    TransactionKind kind() const noexcept override { return TransactionKind::Transfer; }
    void validate(const LedgerView& view) const override;
    std::vector<Posting> postings(const LedgerView& view) const override;
    std::string describe() const override;
    std::unique_ptr<FinancialTransaction> clone() const override {
        return std::unique_ptr<FinancialTransaction>(new TransferTransaction(*this));
    }
};

// Refund and Reversal share "compensates an original transaction" logic:
// an intermediate abstract class captures it (multi-level inheritance).
class CompensatingTransaction : public FinancialTransaction {
public:
    std::vector<Posting> postings(const LedgerView& view) const override;   // mirror of original
    bool subjectToLimits() const noexcept override { return false; }

protected:
    using FinancialTransaction::FinancialTransaction;
    CompensatingTransaction(const CompensatingTransaction&) = default;
    const FinancialTransaction& requireOriginal(const LedgerView& view) const;
    void writeTypeFields(tetl::json::Value& out) const override;
};

class RefundTransaction final : public CompensatingTransaction {
public:
    RefundTransaction(std::string id, const TransactionSpec& spec, Money amount, std::int64_t at)
        : CompensatingTransaction(std::move(id), spec, amount, at) {}
    TransactionKind kind() const noexcept override { return TransactionKind::Refund; }
    void validate(const LedgerView& view) const override;
    void applyToOriginal(FinancialTransaction& original, std::int64_t atMs) const override;
    std::string describe() const override;
    std::unique_ptr<FinancialTransaction> clone() const override {
        return std::unique_ptr<FinancialTransaction>(new RefundTransaction(*this));
    }
};

class ReversalTransaction final : public CompensatingTransaction {
public:
    ReversalTransaction(std::string id, const TransactionSpec& spec, Money amount, std::int64_t at)
        : CompensatingTransaction(std::move(id), spec, amount, at) {}
    TransactionKind kind() const noexcept override { return TransactionKind::Reversal; }
    void validate(const LedgerView& view) const override;
    void applyToOriginal(FinancialTransaction& original, std::int64_t atMs) const override;
    std::string describe() const override;
    std::unique_ptr<FinancialTransaction> clone() const override {
        return std::unique_ptr<FinancialTransaction>(new ReversalTransaction(*this));
    }
};

} // namespace tlx

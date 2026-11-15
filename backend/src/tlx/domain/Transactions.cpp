// TrustLedger X — domain/Transactions.cpp
#include "tlx/domain/Transactions.h"

#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/domain/Account.h"

#include <cctype>
#include <map>
#include <set>

namespace tlx {

using tetl::json::Value;

// ===========================================================================
// State machine
// ===========================================================================
namespace {
const std::map<TransactionState, std::set<TransactionState>>& transitionTable() {
    using S = TransactionState;
    static const std::map<S, std::set<S>> table = {
        {S::Draft, {S::PendingValidation, S::Cancelled}},
        {S::PendingValidation, {S::PendingApproval, S::Approved, S::Rejected}},
        {S::PendingApproval, {S::Approved, S::Rejected, S::Expired, S::Cancelled}},
        {S::Approved, {S::Scheduled, S::Processing, S::Cancelled, S::Expired}},
        // Expired: approvals lapsed before the due time (checked by the scheduler).
        {S::Scheduled, {S::Processing, S::Cancelled, S::Expired}},
        {S::Processing, {S::Completed, S::Failed}},
        {S::Completed, {S::Disputed, S::Reversed}},
        {S::Disputed, {S::Completed, S::Reversed}},
        // terminal: Failed, Rejected, Expired, Cancelled, Reversed
    };
    return table;
}

bool hasControlChars(const std::string& s) {
    for (unsigned char c : s) if (c < 0x20 || c == 0x7F) return true;
    return false;
}
} // namespace

bool TransactionStateMachine::canTransition(TransactionState from, TransactionState to) noexcept {
    const auto& t = transitionTable();
    const auto it = t.find(from);
    return it != t.end() && it->second.count(to) > 0;
}

void TransactionStateMachine::require(TransactionState from, TransactionState to) {
    if (!canTransition(from, to)) {
        throw StateTransitionException(std::string("Transaction cannot move from '") + toString(from) +
                                       "' to '" + toString(to) + "'.");
    }
}

std::vector<TransactionState> TransactionStateMachine::nextStates(TransactionState from) {
    const auto& t = transitionTable();
    const auto it = t.find(from);
    if (it == t.end()) return {};
    return std::vector<TransactionState>(it->second.begin(), it->second.end());
}

// ===========================================================================
// Base class
// ===========================================================================
FinancialTransaction::FinancialTransaction(std::string id, const TransactionSpec& spec, Money amount,
                                           std::int64_t createdAtMs)
    : m_id(std::move(id)),
      m_amount(amount),
      m_source(spec.sourceAccountId),
      m_destination(spec.destinationAccountId),
      m_original(spec.originalTransactionId),
      m_memo(spec.memo),
      m_category(spec.category.empty() ? "general" : spec.category),
      m_createdBy(spec.createdBy),
      m_idempotencyKey(spec.idempotencyKey),
      m_originDeviceId(spec.originDeviceId),
      m_scheduledForMs(spec.scheduledForMs),
      m_createdAtMs(createdAtMs),
      m_updatedAtMs(createdAtMs),
      m_refunded(Money::zero(amount.currency())) {}

void FinancialTransaction::validate(const LedgerView&) const {
    if (!m_amount.isPositive()) throw ValidationException("Amount must be greater than zero.");
    if (m_memo.size() > 280) throw ValidationException("Memo must be at most 280 characters.");
    if (hasControlChars(m_memo)) throw ValidationException("Memo contains control characters.");
    if (m_category.size() > 40) throw ValidationException("Category must be at most 40 characters.");
    for (char c : m_category) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) {
            throw ValidationException("Category may contain only letters, digits, '_' and '-'.");
        }
    }
    if (m_createdBy.empty()) throw ValidationException("Transaction creator is required.");
    if (m_idempotencyKey.size() > 100) throw ValidationException("Idempotency key must be at most 100 characters.");
}

void FinancialTransaction::applyToOriginal(FinancialTransaction&, std::int64_t) const {
    // Default: ordinary transactions do not modify any other transaction.
}

void FinancialTransaction::writeTypeFields(Value&) const {}

std::string FinancialTransaction::canonicalJson() const {
    // Fixed key order => deterministic bytes => stable digest.
    Value o = Value::object();
    o.set("schema", Value("tlx-txn/1"));
    o.set("id", Value(m_id));
    o.set("kind", Value(kindName()));
    o.set("version", Value(m_version));
    o.set("amountMinor", Value(m_amount.minorUnits()));
    o.set("currency", Value(currencyCode(m_amount.currency())));
    o.set("source", Value(m_source));
    o.set("destination", Value(m_destination));
    o.set("memoSha256", Value(crypto::sha256Hex(m_memo)));   // memo itself is PII: commit to its hash
    o.set("category", Value(m_category));
    o.set("createdBy", Value(m_createdBy));
    o.set("createdAtMs", Value(m_createdAtMs));
    o.set("scheduledForMs", m_scheduledForMs ? Value(*m_scheduledForMs) : Value());
    o.set("originDevice", Value(m_originDeviceId));
    writeTypeFields(o);   // virtual hook
    return o.serialize();
}

std::string FinancialTransaction::digest() const { return crypto::sha256Hex(canonicalJson()); }

void FinancialTransaction::transitionTo(TransactionState next, std::int64_t atMs, const std::string& reason) {
    TransactionStateMachine::require(m_state, next);
    m_state = next;
    m_updatedAtMs = atMs;
    if (next == TransactionState::Completed && !m_executedAtMs) m_executedAtMs = atMs;
    if (next == TransactionState::Failed || next == TransactionState::Rejected ||
        next == TransactionState::Expired || next == TransactionState::Cancelled) {
        m_failureReason = reason;
    }
}

void FinancialTransaction::setRequiredApprovals(int n) {
    if (n < 0 || n > 10) throw ValidationException("Required approvals must be between 0 and 10.");
    m_requiredApprovals = n;
}

void FinancialTransaction::amend(std::optional<Money> newAmount, std::optional<std::string> newMemo,
                                 std::int64_t atMs) {
    if (m_state != TransactionState::PendingApproval && m_state != TransactionState::Draft) {
        throw StateTransitionException("Only draft or pending-approval transactions can be amended.");
    }
    if (newAmount) {
        if (newAmount->currency() != m_amount.currency()) {
            throw CurrencyMismatchException("Amendment cannot change the currency.");
        }
        m_amount = *newAmount;
        m_refunded = Money::zero(m_amount.currency());
    }
    if (newMemo) m_memo = *newMemo;
    ++m_version;              // new version => new digest => old approvals become stale
    m_updatedAtMs = atMs;
}

void FinancialTransaction::recordRefund(const Money& amount, std::int64_t atMs) {
    const Money next = m_refunded + amount;
    if (next > m_amount) throw ValidationException("Refunds would exceed the original amount.");
    m_refunded = next;
    m_updatedAtMs = atMs;
}

void FinancialTransaction::restoreState(const PersistedState& s) {
    m_state = s.state;
    m_version = s.version;
    m_requiredApprovals = s.requiredApprovals;
    m_refunded = Money::fromMinor(s.refundedMinor, m_amount.currency());
    m_failureReason = s.failureReason;
    m_updatedAtMs = s.updatedAtMs;
    m_executedAtMs = s.executedAtMs;
}

const Account& FinancialTransaction::requireUsableAccount(const LedgerView& view, const std::string& accountId,
                                                          const char* role) const {
    if (accountId.empty()) throw ValidationException(std::string("A ") + role + " account is required.");
    const Account* acc = view.findAccount(accountId);
    if (!acc) throw NotFoundException(std::string("Unknown ") + role + " account '" + accountId + "'.");
    if (acc->kind() == AccountKind::External) {
        throw ValidationException(std::string("System account '") + accountId + "' cannot be used directly.");
    }
    if (acc->status() == AccountStatus::Closed) throw TransactionException("Account '" + accountId + "' is closed.");
    if (acc->currency() != m_amount.currency()) {
        throw CurrencyMismatchException(std::string("The ") + role + " account holds " +
                                        currencyCode(acc->currency()) + " but the amount is in " +
                                        currencyCode(m_amount.currency()) + ".");
    }
    return *acc;
}

// ===========================================================================
// Credit: money enters from outside -> destination
// ===========================================================================
void CreditTransaction::validate(const LedgerView& view) const {
    FinancialTransaction::validate(view);
    if (!sourceAccountId().empty()) throw ValidationException("A credit has no source account.");
    requireUsableAccount(view, destinationAccountId(), "destination");
}

std::vector<Posting> CreditTransaction::postings(const LedgerView&) const {
    return {{externalAccountId(amount().currency()), Side::Debit, amount()},
            {destinationAccountId(), Side::Credit, amount()}};
}

std::string CreditTransaction::describe() const {
    return "Credit of " + amount().format() + " into " + destinationAccountId();
}

// ===========================================================================
// Debit: money leaves source -> outside
// ===========================================================================
void DebitTransaction::validate(const LedgerView& view) const {
    FinancialTransaction::validate(view);
    if (!destinationAccountId().empty()) throw ValidationException("A debit has no destination account.");
    requireUsableAccount(view, sourceAccountId(), "source");
}

std::vector<Posting> DebitTransaction::postings(const LedgerView&) const {
    return {{sourceAccountId(), Side::Debit, amount()},
            {externalAccountId(amount().currency()), Side::Credit, amount()}};
}

std::string DebitTransaction::describe() const {
    return "Debit of " + amount().format() + " from " + sourceAccountId();
}

// ===========================================================================
// Transfer: source -> destination (atomic, both legs or neither)
// ===========================================================================
void TransferTransaction::validate(const LedgerView& view) const {
    FinancialTransaction::validate(view);
    requireUsableAccount(view, sourceAccountId(), "source");
    requireUsableAccount(view, destinationAccountId(), "destination");
    if (sourceAccountId() == destinationAccountId()) {
        throw ValidationException("Source and destination must be different accounts.");
    }
}

std::vector<Posting> TransferTransaction::postings(const LedgerView&) const {
    return {{sourceAccountId(), Side::Debit, amount()}, {destinationAccountId(), Side::Credit, amount()}};
}

std::string TransferTransaction::describe() const {
    return "Transfer of " + amount().format() + " from " + sourceAccountId() + " to " + destinationAccountId();
}

// ===========================================================================
// Compensating transactions: a NEW transaction whose legs mirror the
// original's. The original record is never rewritten (requirement 11).
// ===========================================================================
const FinancialTransaction& CompensatingTransaction::requireOriginal(const LedgerView& view) const {
    if (originalTransactionId().empty()) throw ValidationException("The original transaction id is required.");
    const FinancialTransaction* orig = view.findTransaction(originalTransactionId());
    if (!orig) throw NotFoundException("Original transaction '" + originalTransactionId() + "' not found.");
    if (orig->state() != TransactionState::Completed && orig->state() != TransactionState::Disputed) {
        throw TransactionException("Only completed (or disputed) transactions can be compensated; '" +
                                   orig->id() + "' is " + toString(orig->state()) + ".");
    }
    if (orig->kind() == TransactionKind::Reversal) throw TransactionException("A reversal cannot be compensated.");
    if (orig->amount().currency() != amount().currency()) {
        throw CurrencyMismatchException("Compensation must use the original currency.");
    }
    return *orig;
}

std::vector<Posting> CompensatingTransaction::postings(const LedgerView& view) const {
    const FinancialTransaction& orig = requireOriginal(view);
    std::vector<Posting> mirrored;
    for (const Posting& p : orig.postings(view)) {      // polymorphic call on the ORIGINAL's type
        mirrored.push_back({p.accountId, p.side == Side::Debit ? Side::Credit : Side::Debit, amount()});
    }
    return mirrored;
}

void CompensatingTransaction::writeTypeFields(Value& out) const {
    out.set("originalTransactionId", Value(originalTransactionId()));
}

void RefundTransaction::validate(const LedgerView& view) const {
    FinancialTransaction::validate(view);
    const FinancialTransaction& orig = requireOriginal(view);
    if (orig.kind() == TransactionKind::Refund) throw TransactionException("A refund cannot itself be refunded.");
    if (view.hasLiveReversal(orig.id(), id())) {
        throw TransactionException("The original transaction has been (or is being) reversed.");
    }
    const Money remaining = orig.amount() - view.refundedAmount(orig.id(), orig.amount().currency());
    if (amount() > remaining) {
        throw ValidationException("Refund exceeds the refundable remainder (" + remaining.format() + ").");
    }
}

void RefundTransaction::applyToOriginal(FinancialTransaction& original, std::int64_t atMs) const {
    original.recordRefund(amount(), atMs);
}

std::string RefundTransaction::describe() const {
    return "Refund of " + amount().format() + " against " + originalTransactionId();
}

void ReversalTransaction::validate(const LedgerView& view) const {
    FinancialTransaction::validate(view);
    const FinancialTransaction& orig = requireOriginal(view);
    if (view.hasLiveReversal(orig.id(), id())) throw ConflictException("The original is already reversed.");
    const Money refunded = view.refundedAmount(orig.id(), orig.amount().currency());
    if (refunded == orig.amount()) {
        throw TransactionException("The transaction has already been fully refunded; there is nothing left to reverse.");
    }
    if (!refunded.isZero()) {
        throw TransactionException("A partially refunded transaction cannot be fully reversed; refund the rest.");
    }
    if (amount() != orig.amount()) throw ValidationException("A reversal must equal the original amount.");
}

void ReversalTransaction::applyToOriginal(FinancialTransaction& original, std::int64_t atMs) const {
    original.transitionTo(TransactionState::Reversed, atMs, "reversed by " + id());
}

std::string ReversalTransaction::describe() const {
    return "Reversal of " + originalTransactionId() + " (" + amount().format() + ")";
}

} // namespace tlx

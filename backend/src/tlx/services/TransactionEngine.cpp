// TrustLedger X — services/TransactionEngine.cpp
#include "tlx/services/TransactionEngine.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/storage/Store.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace tlx {

using tetl::json::Value;

namespace {

// ---------------------------------------------------------------------------
// LedgerView backed by the repositories, with per-operation caching so a
// validation run never reads the same row twice. Objects are owned by the
// view (unique_ptr / optional) and handed out as non-owning pointers that
// are valid for the view's lifetime only.
// ---------------------------------------------------------------------------
class DbLedgerView final : public LedgerView {
public:
    DbLedgerView(AccountRepository& accounts, TransactionStore& txns) : m_accounts(accounts), m_txns(txns) {}

    const Account* findAccount(const std::string& id) const override {
        auto it = m_accountCache.find(id);
        if (it == m_accountCache.end()) it = m_accountCache.emplace(id, m_accounts.find(id)).first;
        return it->second ? &*it->second : nullptr;
    }
    const FinancialTransaction* findTransaction(const std::string& id) const override {
        auto it = m_txnCache.find(id);
        if (it == m_txnCache.end()) it = m_txnCache.emplace(id, m_txns.find(id)).first;
        return it->second.get();
    }
    Money refundedAmount(const std::string& originalId, Currency c) const override {
        return m_txns.completedRefunds(originalId, c);
    }
    bool hasLiveReversal(const std::string& originalId, const std::string& excludingId) const override {
        return m_txns.hasLiveReversal(originalId, excludingId);
    }

private:
    AccountRepository& m_accounts;
    TransactionStore& m_txns;
    mutable std::map<std::string, std::optional<Account>> m_accountCache;
    mutable std::map<std::string, std::unique_ptr<FinancialTransaction>> m_txnCache;
};

std::int64_t startOfUtcDay(std::int64_t ms) { return ms - (ms % kMillisPerDay); }

bool isBusinessFailure(const TlxException& e) {
    // Rule violations discovered at execution time make the transaction
    // FAIL (recorded, auditable). Infrastructure problems (storage, crypto,
    // optimistic-concurrency conflicts) propagate instead so the caller can
    // retry and the transaction stays Approved.
    return dynamic_cast<const TransactionException*>(&e) != nullptr ||
           dynamic_cast<const ValidationException*>(&e) != nullptr ||
           dynamic_cast<const NotFoundException*>(&e) != nullptr;
}

Value legsJson(const std::vector<Posting>& legs) {
    Value arr = Value::array();
    for (const Posting& p : legs) {
        Value l = Value::object();
        l.set("account", Value(p.accountId));
        l.set("side", Value(toString(p.side)));
        l.set("amountMinor", Value(p.amount.minorUnits()));
        arr.pushBack(std::move(l));
    }
    return arr;
}

} // namespace

bool TransactionEngine::isUnsuccessfulTerminal(TransactionState s) noexcept {
    return s == TransactionState::Failed || s == TransactionState::Rejected || s == TransactionState::Expired ||
           s == TransactionState::Cancelled;
}

TransactionEngine::TransactionEngine(Store& store, const Clock& clock, const TransactionFactory& factory,
                                     DomainEventBus& bus)
    : m_store(store),
      m_clock(clock),
      m_factory(factory),
      m_bus(bus),
      m_accounts(store),
      m_txns(store, factory),
      m_journal(store),
      m_approvals(store),
      m_settings(store),
      m_chain(store),
      m_disputes(store) {}

std::string TransactionEngine::requestHash(const TransactionSpec& s) {
    std::string canon = s.kind + "|" + (s.amount ? std::to_string(s.amount->minorUnits()) : "") + "|" +
                        (s.amount ? currencyCode(s.amount->currency()) : "") + "|" + s.sourceAccountId + "|" +
                        s.destinationAccountId + "|" + s.originalTransactionId + "|" + s.memo + "|" + s.category +
                        "|" + (s.scheduledForMs ? std::to_string(*s.scheduledForMs) : "");
    return crypto::sha256Hex(canon);
}

Value TransactionEngine::txnPayload(const FinancialTransaction& t) const {
    Value o = Value::object();
    o.set("txnId", Value(t.id()));
    o.set("kind", Value(t.kindName()));
    o.set("version", Value(t.version()));
    o.set("digest", Value(t.digest()));
    o.set("state", Value(toString(t.state())));
    o.set("amountMinor", Value(t.amount().minorUnits()));
    o.set("currency", Value(currencyCode(t.amount().currency())));
    o.set("source", Value(t.sourceAccountId()));
    o.set("destination", Value(t.destinationAccountId()));
    o.set("original", Value(t.originalTransactionId()));
    o.set("requiredApprovals", Value(t.requiredApprovals()));
    return o;
}

std::unique_ptr<FinancialTransaction> TransactionEngine::load(const std::string& txnId) const {
    auto txn = m_txns.find(txnId);
    if (!txn) throw NotFoundException("Transaction '" + txnId + "' not found.");
    return txn;
}

ApprovalPolicy TransactionEngine::policy() const { return m_settings.loadPolicy(); }

void TransactionEngine::updatePolicy(const ApprovalPolicy& policy, const std::string& actorId) {
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    m_settings.savePolicy(policy);
    Value p = Value::object();
    Value rules = Value::array();
    for (const ApprovalRule& r : policy.rules()) {
        Value rv = Value::object();
        rv.set("currency", Value(currencyCode(r.currency)));
        rv.set("minAmountMinor", Value(r.minAmountMinor));
        rv.set("requiredApprovals", Value(r.requiredApprovals));
        rules.pushBack(std::move(rv));
    }
    p.set("rules", std::move(rules));
    p.set("approvalValidityMs", Value(policy.approvalValidityMs()));
    p.set("pendingExpiryMs", Value(policy.pendingExpiryMs()));
    uow.record("policy.updated", "approval-policy", actorId, "Approval policy updated", p);
    uow.commit();
}

// ===========================================================================
// submit
// ===========================================================================
void TransactionEngine::rejectSystemManagedAccounts(const std::string& sourceAccountId,
                                                    const std::string& destinationAccountId) {
    for (const std::string* id : {&sourceAccountId, &destinationAccountId}) {
        if (Account::isEnvelopeHoldId(*id)) {
            throw ValidationException("Account '" + *id + "' holds funds reserved for an offline spending envelope and is "
                                      "managed by the system; it cannot be used directly.");
        }
    }
}

TransactionEngine::SubmitResult TransactionEngine::submit(TransactionSpec spec, const std::string& actorId,
                                                          bool preAuthorized) {
    spec.createdBy = actorId;

    // A reversal may omit its amount: it is always the original's amount.
    if (spec.kind == "reversal" && !spec.amount && !spec.originalTransactionId.empty()) {
        if (auto orig = m_txns.find(spec.originalTransactionId)) spec.amount = orig->amount();
    }

    // Idempotency: same key + same request => return the original result;
    // same key + different request => conflict (never a silent duplicate).
    const std::string reqHash = requestHash(spec);
    if (const auto prior = m_txns.findByIdempotencyKey(actorId, spec.idempotencyKey)) {
        if (prior->second != reqHash) {
            throw ConflictException("Idempotency key '" + spec.idempotencyKey +
                                    "' was already used for a different request.");
        }
        return SubmitResult{load(prior->first), true};
    }

    auto txn = m_factory.create(spec);
    const std::int64_t now = m_clock.nowMillis();
    if (txn->scheduledForMs() && *txn->scheduledForMs() <= now) {
        throw ValidationException("scheduledFor must be in the future.");
    }

    {
        UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
        DbLedgerView view(m_accounts, m_txns);
        txn->transitionTo(TransactionState::PendingValidation, now);
        txn->validate(view);                                  // virtual: type-specific rules
        const auto legs = txn->postings(view);                // virtual: double-entry legs
        checkLimits(*txn, legs, view, now);

        const int required = preAuthorized ? 0 : policy().requiredApprovalsFor(txn->amount());
        txn->setRequiredApprovals(required);
        if (required > 0) {
            txn->transitionTo(TransactionState::PendingApproval, now);
        } else {
            txn->transitionTo(TransactionState::Approved, now);
            if (txn->scheduledForMs()) txn->transitionTo(TransactionState::Scheduled, now);
        }
        m_txns.insert(*txn, reqHash);
        Value payload = txnPayload(*txn);
        payload.set("legs", legsJson(legs));
        payload.set("preAuthorized", Value(preAuthorized));
        uow.record("txn.submitted", txn->id(), actorId, txn->describe(), payload);
        uow.commit();
    }

    if (txn->state() == TransactionState::Approved) {
        return SubmitResult{executeLoaded(std::move(txn), actorId), false};
    }
    return SubmitResult{std::move(txn), false};
}

void TransactionEngine::checkLimits(const FinancialTransaction& txn, const std::vector<Posting>& legs,
                                    const LedgerView& view, std::int64_t nowMs) const {
    if (!txn.subjectToLimits()) return;   // virtual: compensations are exempt
    for (const Posting& p : legs) {
        if (p.side != Side::Debit) continue;
        const Account* acc = view.findAccount(p.accountId);
        if (!acc || acc->kind() != AccountKind::Customer) continue;
        if (acc->perTransactionLimit() && p.amount > *acc->perTransactionLimit()) {
            throw LimitExceededException("Amount exceeds the per-transaction limit of " +
                                         acc->perTransactionLimit()->format() + " on " + acc->id() + ".");
        }
        if (acc->dailyDebitLimit()) {
            const Money used = m_txns.debitedSince(acc->id(), acc->currency(), startOfUtcDay(nowMs));
            if (used + p.amount > *acc->dailyDebitLimit()) {
                throw LimitExceededException("Daily debit limit of " + acc->dailyDebitLimit()->format() +
                                             " on " + acc->id() + " would be exceeded (already used " +
                                             used.format() + ").");
            }
        }
    }
}

// ===========================================================================
// execute
// ===========================================================================
std::unique_ptr<FinancialTransaction> TransactionEngine::execute(const std::string& txnId, const std::string& actorId) {
    auto txn = load(txnId);
    if (txn->state() == TransactionState::Scheduled) {
        throw StateTransitionException("Scheduled transactions are executed by the scheduler at their due time.");
    }
    if (txn->state() != TransactionState::Approved) {
        throw StateTransitionException(std::string("Only approved transactions can be executed (state: ") +
                                       toString(txn->state()) + ").");
    }
    // Approvals must still be valid at execution time (signatures + digest +
    // expiry). A transaction whose approvals lapsed expires instead.
    if (txn->requiredApprovals() > 0) {
        const auto approvals = m_approvals.forTransaction(txn->id());
        const std::int64_t now = m_clock.nowMillis();
        if (validApprovalCount(*txn, approvals, now) < txn->requiredApprovals()) {
            UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
            txn->transitionTo(TransactionState::Expired, now, "approvals expired before execution");
            m_txns.update(*txn);
            uow.record("txn.expired", txn->id(), actorId, "Approvals expired before execution", txnPayload(*txn));
            uow.commit();
            throw TransactionException("Approvals are no longer valid (expired or altered); the transaction expired.");
        }
    }
    return executeLoaded(std::move(txn), actorId);
}

std::unique_ptr<FinancialTransaction> TransactionEngine::executeLoaded(std::unique_ptr<FinancialTransaction> txn,
                                                                       const std::string& actorId) {
    const std::string txnId = txn->id();
    try {
        UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
        const std::int64_t now = uow.now();
        DbLedgerView view(m_accounts, m_txns);

        txn->transitionTo(TransactionState::Processing, now);
        txn->validate(view);                       // re-validate: state may have changed since submit
        const std::vector<Posting> legs = txn->postings(view);
        checkLimits(*txn, legs, view, now);

        // Load every referenced account (by value, owned here).
        std::map<std::string, Account> owned;
        std::map<std::string, std::int64_t> loadedVersions;
        for (const Posting& p : legs) {
            if (owned.count(p.accountId)) continue;
            if (p.accountId.rfind("EXT-", 0) == 0) m_accounts.ensureExternal(p.amount.currency(), now);
            auto acc = m_accounts.find(p.accountId);
            if (!acc) throw NotFoundException("Account '" + p.accountId + "' not found.");
            loadedVersions[p.accountId] = acc->version();
            owned.emplace(p.accountId, std::move(*acc));
        }
        std::map<std::string, Account*> ptrs;
        for (auto& kv : owned) ptrs[kv.first] = &kv.second;

        const JournalEntry entry(randomId("JRN", 8), txnId, legs, now);
        PostingEngine::apply(entry, ptrs);         // all-or-nothing in memory
        fault("after_posting_in_memory");

        m_journal.append(entry);
        fault("after_journal_append");
        bool first = true;
        for (const auto& kv : owned) {
            m_accounts.update(kv.second, loadedVersions.at(kv.first));
            if (first) { fault("after_first_account_update"); first = false; }
        }

        txn->transitionTo(TransactionState::Completed, now);
        m_txns.update(*txn);

        Value payload = txnPayload(*txn);
        payload.set("journalId", Value(entry.journalId()));
        payload.set("legs", legsJson(legs));

        if (!txn->originalTransactionId().empty()) {
            auto original = load(txn->originalTransactionId());
            txn->applyToOriginal(*original, now);    // virtual: refund vs reversal semantics
            // A refund issued for an upheld dispute settles that dispute: the
            // original leaves `disputed` only now that the money has moved.
            if (txn->category() == "dispute" && original->state() == TransactionState::Disputed) {
                original->transitionTo(TransactionState::Completed, now, "dispute settled by " + txnId);
            }
            m_txns.update(*original);
            payload.set("originalStateAfter", Value(toString(original->state())));
            payload.set("originalRefundedMinor", Value(original->refundedAmount().minorUnits()));
        }
        uow.record("txn.completed", txnId, actorId, txn->describe(), payload);
        fault("before_commit");
        uow.commit();
        return txn;
    } catch (const TlxException& e) {
        if (!isBusinessFailure(e)) throw;
        return recordFailure(txnId, actorId, e.what());
    }
}

std::unique_ptr<FinancialTransaction> TransactionEngine::recordFailure(const std::string& txnId,
                                                                       const std::string& actorId,
                                                                       const std::string& reason) {
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    auto txn = load(txnId);   // fresh copy: the failed attempt's changes were rolled back
    txn->transitionTo(TransactionState::Processing, uow.now());
    txn->transitionTo(TransactionState::Failed, uow.now(), reason);
    m_txns.update(*txn);
    Value payload = txnPayload(*txn);
    payload.set("reason", Value(reason));
    uow.record("txn.failed", txnId, actorId, "Execution failed: " + reason, payload);
    uow.commit();
    return txn;
}

// ===========================================================================
// approvals
// ===========================================================================
int TransactionEngine::validApprovalCount(const FinancialTransaction& txn, const std::vector<ApprovalRecord>& approvals,
                                          std::int64_t nowMs) const {
    const std::string digest = txn.digest();
    std::set<std::string> approvers;
    for (const ApprovalRecord& a : approvals) {
        if (a.decision != ApprovalDecision::Approve) continue;
        if (a.transactionVersion != txn.version() || !a.appliesTo(digest)) continue;   // stale version
        if (a.expiredAt(nowMs)) continue;
        if (a.approverId == txn.createdBy()) continue;                                 // separation of duties
        if (!a.signatureValid()) continue;                                             // tampered record
        approvers.insert(a.approverId);
    }
    return static_cast<int>(approvers.size());
}

std::unique_ptr<FinancialTransaction> TransactionEngine::decide(const std::string& txnId, const User& approver,
                                                                ApprovalDecision decision, const std::string& reason,
                                                                const Signer& signer) {
    if (!approver.can(Permission::ApproveTransaction)) {
        throw AuthorizationException("Only users with the approver role can approve or reject.");
    }
    auto txn = load(txnId);
    if (txn->state() != TransactionState::PendingApproval) {
        throw StateTransitionException(std::string("Transaction is not awaiting approval (state: ") +
                                       toString(txn->state()) + ").");
    }
    if (approver.id() == txn->createdBy()) {
        throw AuthorizationException("Separation of duties: you cannot approve a transaction you created.");
    }
    if (decision == ApprovalDecision::Reject && reason.empty()) {
        throw ValidationException("A rejection reason is required.");
    }
    const ApprovalPolicy pol = policy();
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    const std::int64_t now = uow.now();
    if (now - txn->createdAtMs() > pol.pendingExpiryMs()) {
        txn->transitionTo(TransactionState::Expired, now, "approval window elapsed");
        m_txns.update(*txn);
        uow.record("txn.expired", txnId, approver.id(), "Approval window elapsed", txnPayload(*txn));
        uow.commit();
        throw TransactionException("The approval window for this transaction has elapsed; it has expired.");
    }

    ApprovalRecord rec;
    rec.id = randomId("APR", 6);
    rec.transactionId = txnId;
    rec.transactionVersion = txn->version();
    rec.transactionDigest = txn->digest();
    rec.approverId = approver.id();
    rec.decision = decision;
    rec.reason = reason;
    rec.signedAtMs = now;
    rec.expiresAtMs = now + pol.approvalValidityMs();
    rec.signatureHex = signer(rec.signingMessage(), rec.publicKeyHex);
    if (rec.publicKeyHex != approver.signingPublicKey() || !rec.signatureValid()) {
        throw CryptographicException("Approval signature could not be verified against the approver's key.");
    }
    m_approvals.insert(rec);

    Value ap = Value::object();
    ap.set("approvalId", Value(rec.id));
    ap.set("txnId", Value(txnId));
    ap.set("version", Value(rec.transactionVersion));
    ap.set("digest", Value(rec.transactionDigest));
    ap.set("approver", Value(rec.approverId));
    ap.set("decision", Value(toString(decision)));
    ap.set("reasonSha256", Value(crypto::sha256Hex(reason)));
    ap.set("signedAtMs", Value(rec.signedAtMs));
    ap.set("expiresAtMs", Value(rec.expiresAtMs));
    ap.set("publicKey", Value(rec.publicKeyHex));
    ap.set("signature", Value(rec.signatureHex));
    uow.record("approval.recorded", txnId, approver.id(),
               std::string(decision == ApprovalDecision::Approve ? "Approved" : "Rejected") + " by " +
                   approver.username(),
               ap);

    if (decision == ApprovalDecision::Reject) {
        txn->transitionTo(TransactionState::Rejected, now, reason);
        m_txns.update(*txn);
        uow.record("txn.rejected", txnId, approver.id(), "Rejected: " + reason, txnPayload(*txn));
    } else {
        const int valid = validApprovalCount(*txn, m_approvals.forTransaction(txnId), now);
        if (valid >= txn->requiredApprovals()) {
            txn->transitionTo(TransactionState::Approved, now);
            if (txn->scheduledForMs() && *txn->scheduledForMs() > now) {
                txn->transitionTo(TransactionState::Scheduled, now);
            }
            m_txns.update(*txn);
            Value p = txnPayload(*txn);
            p.set("validApprovals", Value(valid));
            uow.record("txn.approved", txnId, approver.id(),
                       "All " + std::to_string(valid) + " required approvals collected", p);
        }
    }
    uow.commit();
    return txn;
}

std::unique_ptr<FinancialTransaction> TransactionEngine::amend(const std::string& txnId, const std::string& actorId,
                                                               std::optional<Money> newAmount,
                                                               std::optional<std::string> newMemo) {
    auto txn = load(txnId);
    if (txn->createdBy() != actorId) throw AuthorizationException("Only the creator may amend a transaction.");
    const std::string oldDigest = txn->digest();
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    txn->amend(newAmount, newMemo, uow.now());
    DbLedgerView view(m_accounts, m_txns);
    txn->validate(view);
    txn->setRequiredApprovals(std::max(1, policy().requiredApprovalsFor(txn->amount())));
    m_txns.update(*txn);
    Value p = txnPayload(*txn);
    p.set("previousDigest", Value(oldDigest));
    uow.record("txn.amended", txnId, actorId,
               "Amended to version " + std::to_string(txn->version()) + "; earlier approvals no longer apply", p);
    uow.commit();
    return txn;
}

std::unique_ptr<FinancialTransaction> TransactionEngine::cancel(const std::string& txnId, const User& actor,
                                                                const std::string& reason) {
    auto txn = load(txnId);
    if (txn->createdBy() != actor.id() && !actor.hasRole(Role::Admin)) {
        throw AuthorizationException("Only the creator or an administrator can cancel.");
    }
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    txn->transitionTo(TransactionState::Cancelled, uow.now(), reason.empty() ? "cancelled" : reason);
    m_txns.update(*txn);
    uow.record("txn.cancelled", txnId, actor.id(), "Cancelled: " + txn->failureReason(), txnPayload(*txn));
    uow.commit();
    return txn;
}

// ===========================================================================
// disputes
// ===========================================================================
Dispute TransactionEngine::openDispute(const std::string& txnId, const std::string& actorId, const std::string& reason) {
    if (reason.size() < 5) throw ValidationException("Describe the dispute reason (at least 5 characters).");
    auto txn = load(txnId);
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    txn->transitionTo(TransactionState::Disputed, uow.now());
    m_txns.update(*txn);
    Dispute d;
    d.id = randomId("DSP", 6);
    d.transactionId = txnId;
    d.openedBy = actorId;
    d.reason = reason;
    d.openedAtMs = uow.now();
    m_disputes.put(d, uow.now());
    Value p = txnPayload(*txn);
    p.set("disputeId", Value(d.id));
    p.set("reasonSha256", Value(crypto::sha256Hex(reason)));
    uow.record("dispute.opened", txnId, actorId, "Dispute opened: " + reason, p);
    uow.commit();
    return d;
}

Dispute TransactionEngine::resolveDispute(const std::string& disputeId, const std::string& actorId, bool upheld,
                                          const std::string& resolution) {
    auto d = m_disputes.get(disputeId);
    if (!d) throw NotFoundException("Dispute not found.");
    // An upheld dispute is settled only when its compensating transaction has
    // executed. If that transaction ended without moving money (rejected by
    // approvers, expired, cancelled or failed), the dispute may be decided
    // again: compensate anew, or close it with the original standing.
    bool retry = false;
    if (d->status == DisputeStatus::Upheld && !d->compensatingTransactionId.empty()) {
        const auto comp = m_txns.find(d->compensatingTransactionId);
        retry = comp && isUnsuccessfulTerminal(comp->state());
    }
    if (d->status != DisputeStatus::Open && !retry) {
        throw StateTransitionException(d->status == DisputeStatus::Upheld
                                           ? "Dispute is already upheld; its compensating transaction " +
                                                 d->compensatingTransactionId + " is still in progress or completed."
                                           : "Dispute is already resolved.");
    }
    if (resolution.size() < 5) throw ValidationException("A resolution note is required.");
    auto original = load(d->transactionId);

    std::string compensationId;
    const bool closeAsCompleted = !upheld;   // rejected dispute: the original stands
    if (upheld) {
        // Compensate with a NEW transaction. Full reversal when nothing was
        // refunded yet; otherwise refund the remainder. The original stays
        // `disputed` until that transaction actually executes (it may need
        // multi-party approval first); executeLoaded then closes it.
        TransactionSpec spec;
        spec.originalTransactionId = original->id();
        spec.memo = "Dispute " + d->id + " upheld: " + resolution;
        spec.category = "dispute";
        spec.idempotencyKey = "dispute-" + d->id + (retry ? "-retry-" + std::to_string(m_clock.nowMillis()) : "");
        if (original->refundedAmount().isZero()) {
            spec.kind = "reversal";
            spec.amount = original->amount();
        } else {
            spec.kind = "refund";
            spec.amount = original->amount() - original->refundedAmount();
        }
        auto result = submit(spec, actorId);
        compensationId = result.txn->id();
    }

    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    auto fresh = load(d->transactionId);
    if (fresh->state() == TransactionState::Disputed && closeAsCompleted) {
        fresh->transitionTo(TransactionState::Completed, uow.now());   // dispute closed; original stands
        m_txns.update(*fresh);
    }
    d->status = upheld ? DisputeStatus::Upheld : DisputeStatus::Rejected;
    d->resolution = resolution;
    d->resolvedBy = actorId;
    d->resolvedAtMs = uow.now();
    d->compensatingTransactionId = compensationId;
    m_disputes.put(*d, uow.now());
    Value p = Value::object();
    p.set("disputeId", Value(d->id));
    p.set("txnId", Value(d->transactionId));
    p.set("outcome", Value(toString(d->status)));
    p.set("compensatingTransactionId", Value(compensationId));
    p.set("originalStateAfter", Value(toString(fresh->state())));
    uow.record("dispute.resolved", d->transactionId, actorId,
               std::string("Dispute ") + (upheld ? "upheld" : "rejected") + ": " + resolution, p);
    uow.commit();
    return *d;
}

PagedResult<Dispute> TransactionEngine::disputes(PageRequest page, const std::string& status) const {
    return m_disputes.list(page, status);
}

// ===========================================================================
// scheduler tick
// ===========================================================================
TransactionEngine::TickReport TransactionEngine::runDue() {
    TickReport report;
    const std::int64_t now = m_clock.nowMillis();
    for (auto& txn : m_txns.dueScheduled(now)) {
        const std::string id = txn->id();
        // A scheduled transaction that needed approval runs only while those
        // approvals are still valid (same rule as a manual execute()): signed
        // over the current version and digest and not expired. Otherwise it
        // expires and nothing is posted.
        if (txn->requiredApprovals() > 0 &&
            validApprovalCount(*txn, m_approvals.forTransaction(id), now) < txn->requiredApprovals()) {
            UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
            txn->transitionTo(TransactionState::Expired, now, "approvals expired before the scheduled execution time");
            m_txns.update(*txn);
            uow.record("txn.expired", id, "scheduler", "Approvals expired before the scheduled execution time",
                       txnPayload(*txn));
            uow.commit();
            ++report.expired;
            continue;
        }
        // Scheduled -> Processing is allowed; executeLoaded performs it.
        auto done = executeLoaded(std::move(txn), "scheduler");
        if (done->state() == TransactionState::Completed) ++report.executed; else ++report.failed;
    }
    const ApprovalPolicy pol = policy();
    for (auto& txn : m_txns.byState("pending_approval", 500)) {
        if (now - txn->createdAtMs() <= pol.pendingExpiryMs()) continue;
        UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
        txn->transitionTo(TransactionState::Expired, now, "approval window elapsed");
        m_txns.update(*txn);
        uow.record("txn.expired", txn->id(), "scheduler", "Approval window elapsed", txnPayload(*txn));
        uow.commit();
        ++report.expired;
    }
    return report;
}

// ===========================================================================
// queries
// ===========================================================================
TransactionDetail TransactionEngine::detail(const std::string& txnId) const {
    TransactionDetail d;
    d.txn = load(txnId);
    d.approvals = m_approvals.forTransaction(txnId);
    d.validApprovals = validApprovalCount(*d.txn, d.approvals, m_clock.nowMillis());
    d.journal = m_journal.forTransaction(txnId);
    d.events = m_chain.forSubject(txnId);
    d.compensations = m_txns.compensationsOf(txnId);
    d.disputes = m_disputes.all("", txnId);
    d.nextStates = TransactionStateMachine::nextStates(d.txn->state());
    return d;
}

PagedResult<std::unique_ptr<FinancialTransaction>> TransactionEngine::list(const TransactionFilter& filter,
                                                                           PageRequest page) const {
    return m_txns.list(filter, page);
}

std::vector<std::unique_ptr<FinancialTransaction>> TransactionEngine::pendingApprovals(std::size_t limit) const {
    return m_txns.byState("pending_approval", limit);
}

// ===========================================================================
// AccountService
// ===========================================================================
AccountService::AccountService(Store& store, const Clock& clock, DomainEventBus& bus)
    : m_store(store), m_clock(clock), m_bus(bus), m_accounts(store), m_journal(store), m_chain(store) {}

Account AccountService::open(const std::string& holderName, Currency currency, AccountKind kind,
                             const std::string& actorId, const std::string& requestedId) {
    if (kind == AccountKind::External) throw ValidationException("External accounts are created by the system.");
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    std::string id = requestedId.empty() ? randomId("ACC", 5) : requestedId;
    for (char c : id) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) {
            throw ValidationException("Account id may contain only letters, digits, '-' and '_'.");
        }
    }
    if (id.rfind("EXT-", 0) == 0) throw ValidationException("The EXT- prefix is reserved for system accounts.");
    Account acc(id, holderName, currency, kind, uow.now());
    m_accounts.ensureExternal(currency, uow.now());
    m_accounts.insert(acc);
    Value p = Value::object();
    p.set("accountId", Value(acc.id()));
    p.set("currency", Value(currencyCode(currency)));
    p.set("kind", Value(toString(kind)));
    p.set("holderSha256", Value(crypto::sha256Hex(holderName)));
    uow.record("account.opened", acc.id(), actorId, "Account " + acc.id() + " opened", p);
    uow.commit();
    return acc;
}

Account AccountService::setStatus(const std::string& accountId, const std::string& action, const std::string& actorId) {
    auto acc = m_accounts.find(accountId);
    if (!acc) throw NotFoundException("Account not found.");
    if (acc->isEnvelopeHold()) {
        throw ValidationException("Envelope hold accounts are managed by the offline-sync service; release the envelope instead.");
    }
    const std::int64_t version = acc->version();
    if (action == "freeze") acc->freeze();
    else if (action == "unfreeze") acc->unfreeze();
    else if (action == "close") acc->close();
    else throw ValidationException("Action must be freeze, unfreeze or close.");
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    m_accounts.update(*acc, version);
    Value p = Value::object();
    p.set("accountId", Value(accountId));
    p.set("status", Value(toString(acc->status())));
    uow.record("account." + action, accountId, actorId, "Account " + accountId + " " + action, p);
    uow.commit();
    return *m_accounts.find(accountId);
}

Account AccountService::setLimits(const std::string& accountId, std::optional<Money> perTxn, std::optional<Money> daily,
                                  const std::string& actorId) {
    auto acc = m_accounts.find(accountId);
    if (!acc) throw NotFoundException("Account not found.");
    if (acc->isSystemManaged()) throw ValidationException("Limits cannot be set on system accounts.");
    const std::int64_t version = acc->version();
    acc->setLimits(perTxn, daily);
    UnitOfWork uow(m_store, m_chain, m_bus, m_clock);
    m_accounts.update(*acc, version);
    Value p = Value::object();
    p.set("accountId", Value(accountId));
    p.set("perTransactionLimitMinor", perTxn ? Value(perTxn->minorUnits()) : Value());
    p.set("dailyDebitLimitMinor", daily ? Value(daily->minorUnits()) : Value());
    uow.record("account.limits", accountId, actorId, "Limits updated on " + accountId, p);
    uow.commit();
    return *m_accounts.find(accountId);
}

PagedResult<Account> AccountService::list(PageRequest page, const std::string& kind, const std::string& status,
                                          const std::string& search) const {
    if (search.size() > 100) throw ValidationException("Search text is too long.");
    return m_accounts.list(page, kind, status, search);
}

AccountDetail AccountService::detail(const std::string& accountId, PageRequest linesPage) const {
    auto acc = m_accounts.find(accountId);
    if (!acc) throw NotFoundException("Account not found.");
    const auto balances = m_journal.balancesFromJournal();
    const auto it = balances.find(accountId);
    const std::int64_t journalBalance = it == balances.end() ? 0 : it->second;
    return AccountDetail{*acc, journalBalance, journalBalance == acc->balance().minorUnits(),
                         m_journal.forAccount(accountId, linesPage)};
}

} // namespace tlx

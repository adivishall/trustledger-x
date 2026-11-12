// TrustLedger X — domain + engine tests (M1 polymorphism, M2 financial engine).
#include "Fixtures.h"

#include "tlx/core/Errors.h"
#include "tlx/domain/Account.h"
#include "tlx/domain/Ledger.h"

using namespace tlx;
using tlxtest::EngineEnv;

namespace {
TransactionSpec specOf(const char* kind, Money amount) {
    TransactionSpec s;
    s.kind = kind;
    s.amount = amount;
    return s;
}

// In-memory LedgerView for pure domain tests (no database).
class MemoryView final : public LedgerView {
public:
    std::map<std::string, Account> accounts;
    std::map<std::string, std::unique_ptr<FinancialTransaction>> txns;
    const Account* findAccount(const std::string& id) const override {
        auto it = accounts.find(id);
        return it == accounts.end() ? nullptr : &it->second;
    }
    const FinancialTransaction* findTransaction(const std::string& id) const override {
        auto it = txns.find(id);
        return it == txns.end() ? nullptr : it->second.get();
    }
    Money refundedAmount(const std::string&, Currency c) const override { return Money::zero(c); }
    bool hasLiveReversal(const std::string&, const std::string&) const override { return false; }
};
} // namespace

TLX_TEST(state_machine_allows_only_documented_transitions) {
    CHECK(TransactionStateMachine::canTransition(TransactionState::PendingApproval, TransactionState::Approved));
    CHECK(TransactionStateMachine::canTransition(TransactionState::Completed, TransactionState::Disputed));
    CHECK(!TransactionStateMachine::canTransition(TransactionState::Completed, TransactionState::Processing));
    CHECK(!TransactionStateMachine::canTransition(TransactionState::Failed, TransactionState::Completed));
    CHECK(!TransactionStateMachine::canTransition(TransactionState::Draft, TransactionState::Completed));
    CHECK_THROWS_AS(TransactionStateMachine::require(TransactionState::Reversed, TransactionState::Completed),
                    StateTransitionException);
    CHECK(TransactionStateMachine::nextStates(TransactionState::Reversed).empty());
}

TLX_TEST(factory_builds_polymorphic_hierarchy_without_type_switches) {
    ManualClock clock(1'000);
    TransactionFactory factory(clock);
    CHECK_EQ(factory.kinds().size(), std::size_t{5});
    CHECK_THROWS_AS(factory.create(specOf("teleport", Money::parse("1", Currency::INR))), ValidationException);

    MemoryView view;
    view.accounts.emplace("A", Account("A", "Alice", Currency::INR, AccountKind::Customer, 0));
    view.accounts.emplace("B", Account("B", "Bob", Currency::INR, AccountKind::Customer, 0));

    std::vector<std::unique_ptr<FinancialTransaction>> txns;
    txns.push_back(factory.create(TransactionKind::Credit, Money::parse("100", Currency::INR), "", "A", "u1"));
    txns.push_back(factory.create(TransactionKind::Debit, Money::parse("40", Currency::INR), "A", "", "u1"));
    txns.push_back(factory.create(TransactionKind::Transfer, Money::parse("25", Currency::INR), "A", "B", "u1"));
    tetl::json::Value body = tetl::json::parse(
        R"({"type":"transfer","amount":"5.50","currency":"INR","sourceAccountId":"B","destinationAccountId":"A"})");
    txns.push_back(factory.create(body, "u1"));

    // One loop, base-class interface only: validate + postings are virtual.
    std::vector<std::string> kinds;
    for (const auto& t : txns) {
        t->validate(view);
        const auto legs = t->postings(view);
        JournalEntry entry("J", t->id(), legs, 0);
        CHECK(entry.isBalanced());
        kinds.push_back(t->kindName());
    }
    CHECK_EQ(kinds[0] + kinds[1] + kinds[2] + kinds[3], std::string("creditdebittransfertransfer"));
    CHECK_EQ(txns[3]->amount().minorUnits(), 550);
    // Credit legs: external debited, destination credited.
    const auto creditLegs = txns[0]->postings(view);
    CHECK_EQ(creditLegs[0].accountId, std::string("EXT-INR"));
    CHECK(creditLegs[0].side == Side::Debit);
    // Compensations mirror the ORIGINAL's legs through a virtual call.
    auto original = txns[2]->clone();
    original->transitionTo(TransactionState::PendingValidation, 1);
    original->transitionTo(TransactionState::Approved, 1);
    original->transitionTo(TransactionState::Processing, 1);
    original->transitionTo(TransactionState::Completed, 1);
    const std::string origId = original->id();
    view.txns.emplace(origId, std::move(original));
    TransactionSpec rs = specOf("refund", Money::parse("10", Currency::INR));
    rs.originalTransactionId = origId;
    rs.createdBy = "u1";
    auto refund = factory.create(rs);
    refund->validate(view);
    const auto refundLegs = refund->postings(view);
    CHECK_EQ(refundLegs[0].accountId, std::string("A"));
    CHECK(refundLegs[0].side == Side::Credit);   // money returns to A
    CHECK(!refund->subjectToLimits());
    CHECK(txns[2]->subjectToLimits());
    // Digest changes on amendment (approval binding).
    auto t = factory.create(TransactionKind::Transfer, Money::parse("9", Currency::INR), "A", "B", "u1");
    const std::string d1 = t->digest();
    t->transitionTo(TransactionState::PendingValidation, 2);
    t->transitionTo(TransactionState::PendingApproval, 2);
    t->amend(Money::parse("10", Currency::INR), std::nullopt, 3);
    CHECK(t->digest() != d1);
    CHECK_EQ(t->version(), 2);
}

TLX_TEST(posting_engine_is_all_or_nothing) {
    Account a("A", "Alice", Currency::INR, AccountKind::Customer, 0);
    Account ext("EXT-INR", "World", Currency::INR, AccountKind::External, 0);
    Account b("B", "Bob", Currency::INR, AccountKind::Customer, 0);
    std::map<std::string, Account*> ptrs{{"A", &a}, {"EXT-INR", &ext}, {"B", &b}};
    const Money hundred = Money::parse("100", Currency::INR);
    PostingEngine::apply(JournalEntry("J1", "T1", {{"EXT-INR", Side::Debit, hundred}, {"A", Side::Credit, hundred}}, 0), ptrs);
    CHECK_EQ(a.balance().minorUnits(), 10000);
    CHECK_EQ(ext.balance().minorUnits(), -10000);
    // Overdraft attempt: must throw and change NOTHING.
    const Money tooMuch = Money::parse("150", Currency::INR);
    CHECK_THROWS_AS(PostingEngine::apply(JournalEntry("J2", "T2", {{"A", Side::Debit, tooMuch}, {"B", Side::Credit, tooMuch}}, 0), ptrs),
                    InsufficientFundsException);
    CHECK_EQ(a.balance().minorUnits(), 10000);
    CHECK_EQ(b.balance().minorUnits(), 0);
    // Unbalanced entries are rejected outright.
    CHECK_THROWS_AS(PostingEngine::apply(JournalEntry("J3", "T3", {{"A", Side::Debit, hundred}, {"B", Side::Credit, tooMuch}}, 0), ptrs),
                    ValidationException);
    a.freeze();
    CHECK_THROWS_AS(PostingEngine::apply(JournalEntry("J4", "T4", {{"A", Side::Debit, hundred}, {"B", Side::Credit, hundred}}, 0), ptrs),
                    TransactionException);
    CHECK_THROWS_AS(a.close(), ValidationException);   // non-zero balance
}

TLX_TEST(engine_credit_debit_transfer_and_double_entry_invariants) {
    EngineEnv env("flows");
    const auto alice = env.openAccount("Alice Rao");
    const auto bob = env.openAccount("Bob Shah");
    auto dep = env.run("credit", "10000", "", alice);
    CHECK(dep->state() == TransactionState::Completed);
    CHECK_EQ(env.balance(alice), 1000000);
    auto wd = env.run("debit", "2500.25", alice, "");
    CHECK(wd->state() == TransactionState::Completed);
    auto tr = env.run("transfer", "1000", alice, bob);
    CHECK(tr->state() == TransactionState::Completed);
    CHECK_EQ(env.balance(alice), 1000000 - 250025 - 100000);
    CHECK_EQ(env.balance(bob), 100000);
    // Insufficient funds: recorded as FAILED, balances untouched.
    auto fail = env.run("transfer", "1500", bob, alice);
    CHECK(fail->state() == TransactionState::Failed);
    CHECK(fail->failureReason().find("Insufficient funds") != std::string::npos);
    CHECK_EQ(env.balance(bob), 100000);
    // Invariants: journal-derived balances == stored balances; currency sums to zero.
    JournalRepository journal(*env.store);
    std::int64_t sum = 0;
    for (const auto& [id, bal] : journal.balancesFromJournal()) {
        CHECK_EQ(bal, env.balance(id));
        sum += bal;
    }
    CHECK_EQ(sum, 0);
    CHECK_EQ(journal.forTransaction(tr->id()).size(), std::size_t{2});
    CHECK(journal.forTransaction(fail->id()).empty());
    // Validation errors are rejected before anything is stored.
    CHECK_THROWS_AS(env.run("transfer", "1", alice, alice), ValidationException);
    CHECK_THROWS_AS(env.run("transfer", "1", alice, "ACC-missing"), NotFoundException);
    const auto usdAcc = env.openAccount("Dollar Desk", Currency::USD);
    CHECK_THROWS_AS(env.run("transfer", "1", alice, usdAcc), CurrencyMismatchException);
    CHECK_THROWS_AS(env.run("credit", "-5", "", alice), ValidationException);
}

TLX_TEST(engine_refunds_reversals_never_rewrite_history) {
    EngineEnv env("compensation");
    const auto alice = env.openAccount("Alice");
    const auto shop = env.openAccount("Shop");
    env.run("credit", "5000", "", alice);
    auto purchase = env.run("transfer", "1200", alice, shop);
    auto r1 = env.run("refund", "200", "", "", purchase->id());
    CHECK(r1->state() == TransactionState::Completed);
    CHECK_EQ(env.balance(alice), 500000 - 120000 + 20000);
    auto orig = TransactionStore(*env.store, env.factory).find(purchase->id());
    CHECK_EQ(orig->refundedAmount().minorUnits(), 20000);
    CHECK(orig->state() == TransactionState::Completed);
    CHECK_EQ(orig->amount().minorUnits(), 120000);            // original never rewritten
    CHECK_THROWS_AS(env.run("refund", "1000.01", "", "", purchase->id()), ValidationException);   // exceeds remainder
    CHECK_THROWS_AS(env.run("reversal", "", "", "", purchase->id()), TransactionException);         // partially refunded
    auto other = env.run("transfer", "300", alice, shop);
    auto rev = env.run("reversal", "", "", "", other->id());
    CHECK(rev->state() == TransactionState::Completed);
    CHECK(TransactionStore(*env.store, env.factory).find(other->id())->state() == TransactionState::Reversed);
    CHECK_THROWS_AS(env.run("reversal", "", "", "", other->id()), TransactionException);            // original already reversed
    CHECK_THROWS_AS(env.run("refund", "1", "", "", rev->id()), TransactionException);               // cannot compensate a reversal
    // The journal has 2 legs per executed transaction; nothing was deleted.
    CHECK_EQ(JournalRepository(*env.store).lineCount(), 2 * 5);
}

TLX_TEST(engine_idempotency_keys_prevent_duplicates) {
    EngineEnv env("idempotency");
    const auto alice = env.openAccount("Alice");
    auto first = env.run("credit", "100", "", alice, "", "req-001");
    auto retry = env.engine->submit([&] {
        TransactionSpec s = specOf("credit", env.inr("100"));
        s.destinationAccountId = alice;
        s.idempotencyKey = "req-001";
        return s;
    }(), env.op->id());
    CHECK(retry.replayed);
    CHECK_EQ(retry.txn->id(), first->id());
    CHECK_EQ(env.balance(alice), 10000);                       // credited once
    CHECK_THROWS_AS(env.run("credit", "999", "", alice, "", "req-001"), ConflictException);
}

TLX_TEST(multi_party_approval_binding_separation_of_duties_and_amendment) {
    EngineEnv env("approvals");
    const auto treasury = env.openAccount("Treasury");
    const auto vendor = env.openAccount("Vendor");
    auto deposit = env.run("credit", "200000", "", treasury);   // 2 lakh deposit needs approval too
    CHECK(deposit->state() == TransactionState::PendingApproval);
    CHECK_EQ(deposit->requiredApprovals(), 2);
    env.engine->decide(deposit->id(), *env.ap1, ApprovalDecision::Approve, "", env.signerFor(env.tokAp1));
    env.engine->decide(deposit->id(), *env.ap2, ApprovalDecision::Approve, "", env.signerFor(env.tokAp2));
    env.engine->execute(deposit->id(), env.op->id());
    CHECK_EQ(env.balance(treasury), 20000000);

    auto big = env.run("transfer", "50000", treasury, vendor); // threshold -> 2 approvals
    CHECK(big->state() == TransactionState::PendingApproval);
    // Operators cannot approve; creator cannot approve own transaction.
    CHECK_THROWS_AS(env.engine->decide(big->id(), *env.op, ApprovalDecision::Approve, "", env.signerFor(env.tokOp)),
                    AuthorizationException);
    auto after1 = env.engine->decide(big->id(), *env.ap1, ApprovalDecision::Approve, "", env.signerFor(env.tokAp1));
    CHECK(after1->state() == TransactionState::PendingApproval);
    CHECK_THROWS_AS(env.engine->decide(big->id(), *env.ap1, ApprovalDecision::Approve, "", env.signerFor(env.tokAp1)),
                    ConflictException);                        // same approver twice
    // Amendment => new digest => approver 1's signature no longer counts.
    env.engine->amend(big->id(), env.op->id(), env.inr("60000"), std::nullopt);
    auto mid = env.engine->decide(big->id(), *env.ap2, ApprovalDecision::Approve, "", env.signerFor(env.tokAp2));
    CHECK(mid->state() == TransactionState::PendingApproval);
    auto detail = env.engine->detail(big->id());
    CHECK_EQ(detail.validApprovals, 1);
    CHECK_EQ(detail.approvals.size(), std::size_t{2});
    auto done = env.engine->decide(big->id(), *env.ap1, ApprovalDecision::Approve, "", env.signerFor(env.tokAp1));
    CHECK(done->state() == TransactionState::Approved);
    CHECK_EQ(env.balance(vendor), 0);                          // approved != executed
    auto executed = env.engine->execute(big->id(), env.op->id());
    CHECK(executed->state() == TransactionState::Completed);
    CHECK_EQ(env.balance(vendor), 6000000);
    // Every approval record carries a verifiable Ed25519 signature.
    for (const auto& a : ApprovalRepository(*env.store).forTransaction(big->id())) CHECK(a.signatureValid());
    // Rejection needs a reason and ends the transaction.
    auto rej = env.run("transfer", "75000", treasury, vendor);
    CHECK_THROWS_AS(env.engine->decide(rej->id(), *env.ap1, ApprovalDecision::Reject, "", env.signerFor(env.tokAp1)),
                    ValidationException);
    auto rejected = env.engine->decide(rej->id(), *env.ap1, ApprovalDecision::Reject, "Vendor not onboarded",
                                       env.signerFor(env.tokAp1));
    CHECK(rejected->state() == TransactionState::Rejected);
    CHECK_THROWS_AS(env.engine->execute(rej->id(), env.op->id()), StateTransitionException);
}

TLX_TEST(approval_expiry_scheduling_and_limits) {
    EngineEnv env("time");
    const auto a = env.openAccount("Alice");
    const auto b = env.openAccount("Bob");
    env.run("credit", "40000", "", a);
    // Approvals lapse if execution waits too long.
    auto t = env.run("transfer", "60000", a, b);   // needs approval, but also insufficient later
    env.engine->decide(t->id(), *env.ap1, ApprovalDecision::Approve, "", env.signerFor(env.tokAp1));
    env.engine->decide(t->id(), *env.ap2, ApprovalDecision::Approve, "", env.signerFor(env.tokAp2));
    env.clock.advanceMillis(49 * kMillisPerHour);
    CHECK_THROWS_AS(env.engine->execute(t->id(), env.op->id()), TransactionException);
    CHECK(TransactionStore(*env.store, env.factory).find(t->id())->state() == TransactionState::Expired);
    // Pending approvals expire after the window via the scheduler tick.
    auto p = env.run("transfer", "55000", a, b);
    env.clock.advanceMillis(73 * kMillisPerHour);
    const auto tick = env.engine->runDue();
    CHECK_EQ(tick.expired, 1);
    CHECK(TransactionStore(*env.store, env.factory).find(p->id())->state() == TransactionState::Expired);
    // Scheduled transaction executes only when due.
    TransactionSpec s = specOf("transfer", env.inr("100"));
    s.sourceAccountId = a;
    s.destinationAccountId = b;
    s.scheduledForMs = env.clock.nowMillis() + kMillisPerHour;
    auto sched = env.engine->submit(s, env.op->id()).txn;
    CHECK(sched->state() == TransactionState::Scheduled);
    CHECK_EQ(env.engine->runDue().executed, 0);
    env.clock.advanceMillis(kMillisPerHour + 1);
    CHECK_EQ(env.engine->runDue().executed, 1);
    CHECK_EQ(env.balance(b), 10000);
    // Configurable limits.
    env.accounts->setLimits(a, env.inr("500"), env.inr("800"), env.admin->id());
    CHECK_THROWS_AS(env.run("debit", "600", a, ""), LimitExceededException);
    CHECK(env.run("debit", "500", a, "")->state() == TransactionState::Completed);
    CHECK_THROWS_AS(env.run("debit", "400", a, ""), LimitExceededException);   // daily 500+400 > 800
    CHECK(env.run("debit", "200", a, "")->state() == TransactionState::Completed);   // 100 + 500 + 200 = 800
}

TLX_TEST(disputes_compensate_through_new_transactions) {
    EngineEnv env("disputes");
    const auto a = env.openAccount("Alice");
    const auto m = env.openAccount("Merchant");
    env.run("credit", "1000", "", a);
    auto buy = env.run("transfer", "400", a, m);
    auto d = env.engine->openDispute(buy->id(), env.op->id(), "Goods never delivered");
    CHECK(TransactionStore(*env.store, env.factory).find(buy->id())->state() == TransactionState::Disputed);
    auto resolved = env.engine->resolveDispute(d.id, env.op->id(), true, "Merchant confirmed non-delivery");
    CHECK(resolved.status == DisputeStatus::Upheld);
    CHECK(!resolved.compensatingTransactionId.empty());
    CHECK(TransactionStore(*env.store, env.factory).find(buy->id())->state() == TransactionState::Reversed);
    CHECK_EQ(env.balance(a), 100000);
    auto buy2 = env.run("transfer", "100", a, m);
    auto d2 = env.engine->openDispute(buy2->id(), env.op->id(), "Customer claims duplicate");
    auto r2 = env.engine->resolveDispute(d2.id, env.op->id(), false, "Evidence shows two distinct orders");
    CHECK(r2.status == DisputeStatus::Rejected);
    CHECK(TransactionStore(*env.store, env.factory).find(buy2->id())->state() == TransactionState::Completed);
}

TLX_TEST(fault_injection_crash_mid_transfer_rolls_back_completely) {
    EngineEnv env("faults");
    const auto a = env.openAccount("Alice");
    const auto b = env.openAccount("Bob");
    env.run("credit", "1000", "", a);
    const auto chainBefore = ChainRepository(*env.store).count();
    for (const char* point : {"after_journal_append", "after_first_account_update", "before_commit"}) {
        env.engine->setFaultHook([point](const std::string& p) {
            if (p == point) throw std::runtime_error(std::string("simulated crash at ") + point);
        });
        CHECK_THROWS_AS(env.run("transfer", "250", a, b), std::runtime_error);
        env.engine->setFaultHook(nullptr);
        CHECK_EQ(env.balance(a), 100000);                      // debit rolled back
        CHECK_EQ(env.balance(b), 0);                           // no orphan credit
    }
    // The submitted-but-crashed transactions remain Approved (retryable), and
    // no journal lines / completion events were left behind.
    JournalRepository journal(*env.store);
    CHECK_EQ(journal.lineCount(), 2);
    auto approved = TransactionStore(*env.store, env.factory).byState("approved", 10);
    CHECK_EQ(approved.size(), std::size_t{3});
    CHECK_EQ(ChainRepository(*env.store).count(), chainBefore + 3);   // only the 3 txn.submitted events
    auto retried = env.engine->execute(approved.front()->id(), env.op->id());
    CHECK(retried->state() == TransactionState::Completed);
    CHECK_EQ(env.balance(b), 25000);
}

// Regression (audit recheck, 12 Nov 2026): the scheduler executed a due
// scheduled transaction without re-checking its approvals, so a high-value
// transfer approved now but scheduled beyond the 48 h approval validity was
// still posted with expired signatures. The scheduler now applies the same
// rule as a manual execute(): it expires such a transaction and posts nothing.
TLX_TEST(scheduled_execution_revalidates_approvals_at_due_time) {
    EngineEnv env("sched-approvals");
    const auto a = env.openAccount("Treasury");
    const auto b = env.openAccount("Supplier");
    for (int i = 0; i < 3; ++i) env.run("credit", "40000", "", a);   // 120,000 (below the approval threshold each)
    auto scheduleTransfer = [&](std::int64_t dueInMs) {
        TransactionSpec s = specOf("transfer", env.inr("60000"));
        s.sourceAccountId = a;
        s.destinationAccountId = b;
        s.scheduledForMs = env.clock.nowMillis() + dueInMs;
        auto t = env.engine->submit(s, env.op->id()).txn;
        CHECK(t->state() == TransactionState::PendingApproval);
        env.engine->decide(t->id(), *env.ap1, ApprovalDecision::Approve, "", env.signerFor(env.tokAp1));
        const auto after = env.engine->decide(t->id(), *env.ap2, ApprovalDecision::Approve, "", env.signerFor(env.tokAp2));
        CHECK(after->state() == TransactionState::Scheduled);
        return t->id();
    };
    // Due in 72 h, approvals valid for 48 h: must expire, nothing posted.
    const std::string late = scheduleTransfer(72 * kMillisPerHour);
    env.clock.advanceMillis(72 * kMillisPerHour + 1);
    const auto tick = env.engine->runDue();
    CHECK_EQ(tick.executed, 0);
    CHECK_EQ(tick.expired, 1);
    CHECK(TransactionStore(*env.store, env.factory).find(late)->state() == TransactionState::Expired);
    CHECK_EQ(env.balance(a), std::int64_t{12000000});
    CHECK_EQ(env.balance(b), std::int64_t{0});
    // Due in 1 h with fresh approvals: executes normally.
    env.tokAp1 = env.auth->login("approver1", tlxtest::kPassword).token;
    env.tokAp2 = env.auth->login("approver2", tlxtest::kPassword).token;
    const std::string onTime = scheduleTransfer(kMillisPerHour);
    env.clock.advanceMillis(kMillisPerHour + 1);
    CHECK_EQ(env.engine->runDue().executed, 1);
    CHECK(TransactionStore(*env.store, env.factory).find(onTime)->state() == TransactionState::Completed);
    CHECK_EQ(env.balance(b), std::int64_t{6000000});
}

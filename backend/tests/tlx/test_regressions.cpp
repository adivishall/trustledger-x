// TrustLedger X — tests/tlx/test_regressions.cpp
//
// Regression tests for defects found by the end-to-end product audit, each
// reproduced first through the real HTTP API on a disposable instance:
//   * envelope hold accounts (HLD-*) could be used directly by ordinary
//     transactions, offline spends and CSV imports, and could be frozen or
//     given limits, breaking the invariant "hold balance == unspent envelope";
//   * releasing an envelope recorded "released" (and the returned amount) even
//     when the release transfer failed;
//   * a JSON number as `amount` produced HTTP 500 instead of a 400;
//   * reversing a FULLY refunded transaction reported it as "partially refunded".
#include "TestHarness.h"

#include "tlx/api/TlxApi.h"
#include "tlx/core/Clock.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/BackupService.h"
#include "tlx/services/Platform.h"
#include "tlx/services/Sync.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/storage/Repositories.h"
#include "util/Json.h"

using namespace tlx;
using tetl::json::Value;

namespace {
const char* kPw = "regression-test-password";

struct Env {
    std::unique_ptr<Platform> p;
    std::unique_ptr<TlxApi> api;
    std::map<std::string, std::string> tok;
    std::string opId;

    Env() {
        PlatformConfig c;
        c.dataDir = tlxtest::tempDir("regress").string();
        c.startScheduler = false;
        c.autoCheckpointEvery = 0;
        p = std::make_unique<Platform>(c);
        api = std::make_unique<TlxApi>(*p);
        p->auth().createUser("admin", "Admin", {Role::Admin}, kPw);
        opId = p->auth().createUser("operator", "Operator", {Role::Operator}, kPw).id();
        p->auth().createUser("approver1", "Approver", {Role::Approver}, kPw);
        p->auth().createUser("approver2", "Second Approver", {Role::Approver}, kPw);
        for (const char* u : {"admin", "operator", "approver1", "approver2"}) {
            Value b = Value::object();
            b.set("username", Value(u));
            b.set("password", Value(kPw));
            tok[u] = data(call("POST", "/api/v2/auth/login", "", b.serialize())).getOptionalString("token");
        }
    }
    std::pair<int, Value> call(const std::string& method, const std::string& path, const std::string& user,
                               const std::string& body = "") {
        tetl::HttpRequest r;
        r.method = method;
        r.path = path;
        r.body = body;
        if (!user.empty()) r.headers["authorization"] = "Bearer " + tok[user];
        const auto res = api->handle(r);
        Value v;
        try {
            v = tetl::json::parse(res.body);
        } catch (...) {
            v = Value(res.body);
        }
        return {res.status, v};
    }
    static Value data(const std::pair<int, Value>& r) {
        const Value* d = r.second.find("data");
        return d ? *d : Value::object();
    }
    std::string openAccount(const std::string& name) {
        return data(call("POST", "/api/v2/accounts", "operator", R"({"holderName":")" + name + R"(","currency":"INR"})"))
            .getOptionalString("id");
    }
    void credit(const std::string& acc, const std::string& amount) {
        call("POST", "/api/v2/transactions", "operator",
             R"({"kind":"credit","amount":")" + amount + R"(","currency":"INR","destinationAccountId":")" + acc + R"("})");
    }
    std::string error(const std::pair<int, Value>& r) const { return r.second.getOptionalString("error"); }
};
} // namespace

TLX_TEST(regression_envelope_hold_accounts_cannot_be_used_directly) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string b = env.openAccount("Holder B");
    env.credit(a, "1000");
    const Value dev = Env::data(env.call("POST", "/api/v2/sync/devices", "operator", R"({"name":"Regression device"})"));
    const std::string devId = dev.getOptionalString("id");
    const Value envl = Env::data(env.call("POST", "/api/v2/sync/devices/" + devId + "/envelopes", "operator",
                                          R"({"accountId":")" + a + R"(","amount":"300","validityHours":24})"));
    const std::string hold = envl.getOptionalString("holdAccountId");
    CHECK(hold.rfind("HLD-", 0) == 0);

    // Ordinary transactions from / to the hold account.
    auto r = env.call("POST", "/api/v2/transactions", "operator",
                      R"({"kind":"transfer","amount":"1","currency":"INR","sourceAccountId":")" + hold +
                          R"(","destinationAccountId":")" + b + R"("})");
    CHECK_EQ(r.first, 400);
    CHECK(env.error(r).find("managed by the system") != std::string::npos);
    r = env.call("POST", "/api/v2/transactions", "operator",
                 R"({"kind":"transfer","amount":"1","currency":"INR","sourceAccountId":")" + a +
                     R"(","destinationAccountId":")" + hold + R"("})");
    CHECK_EQ(r.first, 400);
    // Offline spends naming the hold account.
    r = env.call("POST", "/api/v2/sync/devices/" + devId + "/offline-transactions", "operator",
                 R"({"kind":"transfer","amount":"10","sourceAccountId":")" + hold + R"(","destinationAccountId":")" + b + R"("})");
    CHECK_EQ(r.first, 400);
    // Status and limit changes.
    CHECK_EQ(env.call("POST", "/api/v2/accounts/" + hold + "/status", "admin", R"({"action":"freeze"})").first, 400);
    CHECK_EQ(env.call("POST", "/api/v2/accounts/" + hold + "/status", "admin", R"({"action":"close"})").first, 400);
    CHECK_EQ(env.call("POST", "/api/v2/accounts/" + hold + "/limits", "admin", R"({"perTransaction":"5"})").first, 400);
    CHECK_EQ(env.call("POST", "/api/v2/accounts/EXT-INR/limits", "admin", R"({"perTransaction":"5"})").first, 400);
    // CSV import rows naming the hold account are rejected per row.
    {
        std::lock_guard<std::mutex> lock(env.p->mutex());
        const auto rep = env.p->backups().importCsv("type,amount,currency,source,destination,memo,key\ntransfer,1,INR," + hold +
                                                        "," + b + ",x,k1\n",
                                                    env.opId, "best_effort");
        CHECK_EQ(rep.imported, std::size_t{0});
        CHECK_EQ(rep.rejected, std::size_t{1});
    }
    // The hold still holds exactly the unspent envelope amount, so release returns all of it.
    {
        std::lock_guard<std::mutex> lock(env.p->mutex());
        CHECK_EQ(AccountRepository(env.p->store()).find(hold)->balance().minorUnits(), std::int64_t{30000});
    }
    const auto rel = env.call("POST", "/api/v2/sync/envelopes/" + envl.getOptionalString("id") + "/release", "operator");
    CHECK_EQ(rel.first, 200);
    std::lock_guard<std::mutex> lock(env.p->mutex());
    CHECK_EQ(AccountRepository(env.p->store()).find(hold)->balance().minorUnits(), std::int64_t{0});
    CHECK_EQ(AccountRepository(env.p->store()).find(a)->balance().minorUnits(), std::int64_t{100000});
}

TLX_TEST(regression_failed_envelope_release_is_not_recorded_as_released) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string b = env.openAccount("Holder B");
    env.credit(a, "1000");
    std::lock_guard<std::mutex> lock(env.p->mutex());
    const auto dev = env.p->sync().provisionDevice("Regression device", env.opId);
    const auto envl = env.p->sync().allocateEnvelope(dev.id, a, Money::parse("300", Currency::INR), env.opId, kMillisPerDay);
    // Drain the hold behind the envelope's back (simulates any inconsistency).
    TransactionSpec drain;
    drain.kind = "transfer";
    drain.amount = Money::parse("300", Currency::INR);
    drain.sourceAccountId = envl.holdAccountId;
    drain.destinationAccountId = b;
    env.p->engine().submit(drain, env.opId, true);
    bool threw = false;
    try {
        env.p->sync().releaseEnvelope(envl.id, env.opId);
    } catch (const TlxException& e) {
        threw = std::string(e.what()).find("stays active") != std::string::npos;
    }
    CHECK(threw);
    bool stillActive = false;
    for (const auto& e : env.p->sync().envelopes(dev.id)) {
        if (e.id == envl.id) stillActive = e.status == "active";
    }
    CHECK(stillActive);
}

TLX_TEST(regression_numeric_json_amount_is_a_validation_error) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const auto r = env.call("POST", "/api/v2/transactions", "operator",
                            R"({"kind":"credit","amount":1000,"currency":"INR","destinationAccountId":")" + a + R"("})");
    CHECK_EQ(r.first, 400);
    CHECK_EQ(r.second.getOptionalString("code"), std::string("validation_failed"));
    CHECK(env.error(r).find("must be a JSON string") != std::string::npos);
    std::lock_guard<std::mutex> lock(env.p->mutex());
    CHECK_EQ(AccountRepository(env.p->store()).find(a)->balance().minorUnits(), std::int64_t{0});   // nothing posted
}

TLX_TEST(regression_reversal_of_fully_refunded_transaction_message) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string b = env.openAccount("Holder B");
    env.credit(a, "100");
    const std::string t = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                             R"({"kind":"transfer","amount":"40","currency":"INR","sourceAccountId":")" + a +
                                                 R"(","destinationAccountId":")" + b + R"("})"))
                              .getOptionalString("id");
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + t + "/refund", "operator", R"({"amount":"40","reason":"returned"})").first,
             201);
    const auto r = env.call("POST", "/api/v2/transactions/" + t + "/reverse", "operator", R"({"reason":"x"})");
    CHECK_EQ(r.first, 422);
    CHECK(env.error(r).find("already been fully refunded") != std::string::npos);
}

// Notifications asked approvers to approve transactions that were already
// approved, rejected, cancelled or failed, so the bell never cleared.
TLX_TEST(regression_notifications_hide_work_that_is_already_done) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const Value pending = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                             R"({"kind":"credit","amount":"60000","currency":"INR","destinationAccountId":")" + a + R"("})"));
    const std::string id = pending.getOptionalString("id");
    CHECK_EQ(pending.getOptionalString("state"), std::string("pending_approval"));
    auto mentions = [&](const std::string& user) {
        const Value list = Env::data(env.call("GET", "/api/v2/notifications", user));
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (list.at(i).getOptionalString("subjectId") == id) return true;
        }
        return false;
    };
    CHECK(mentions("approver1"));
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/reject", "approver1", R"({"reason":"No invoice"})").first, 200);
    CHECK(!mentions("approver1"));

    // Notices stored before `actionableWhile` existed derive it from their wording.
    Value legacy = Value::object();
    legacy.set("id", Value("NTF-legacy"));
    legacy.set("role", Value("approver"));
    legacy.set("message", Value("Transfer of INR 65,000.00 from A to B needs 2 approval(s)."));
    legacy.set("subjectId", Value("TXN-x"));
    CHECK_EQ(DocumentTraits<Notification>::fromJson(legacy).actionableWhile, std::string("pending_approval"));
    legacy.set("message", Value("Approved and ready to execute: TXN-x"));
    CHECK_EQ(DocumentTraits<Notification>::fromJson(legacy).actionableWhile, std::string("approved"));
    legacy.set("message", Value("Insufficient funds (TXN-x)"));
    CHECK(DocumentTraits<Notification>::fromJson(legacy).actionableWhile.empty());
}

// The rapid pass-through rule flagged one outgoing payment once per preceding
// inflow, so the risk list (and the overview's indicator count) showed the
// same finding several times.
TLX_TEST(regression_rapid_pass_through_flags_each_outflow_once) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string b = env.openAccount("Holder B");
    for (int i = 0; i < 3; ++i) env.credit(a, "40000");
    const std::string out = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                               R"({"kind":"transfer","amount":"45000","currency":"INR","sourceAccountId":")" + a +
                                                   R"(","destinationAccountId":")" + b + R"("})"))
                                .getOptionalString("id");
    const Value flags = Env::data(env.call("GET", "/api/v2/analytics/anomalies", "admin"));
    int passThrough = 0;
    for (std::size_t i = 0; i < flags.size(); ++i) {
        if (flags.at(i).getOptionalString("rule") == "rapid_pass_through" &&
            flags.at(i).getOptionalString("transactionId") == out) {
            ++passThrough;
            CHECK(flags.at(i).getOptionalString("explanation").find("less than a minute") != std::string::npos);
        }
    }
    CHECK_EQ(passThrough, 1);
}

// Submission and completion of the same transaction produced two identical
// audit-trail lines; each line now names the lifecycle step.
TLX_TEST(regression_audit_trail_names_the_transaction_step) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string id = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                              R"({"kind":"credit","amount":"10","currency":"INR","destinationAccountId":")" + a + R"("})"))
                               .getOptionalString("id");
    const Value page = Env::data(env.call("GET", "/api/v2/audit", "admin"));
    const Value* items = page.find("items");
    CHECK(items != nullptr);
    std::set<std::string> messages;
    for (std::size_t i = 0; items && i < items->size(); ++i) {
        if (items->at(i).getOptionalString("subjectId") == id) messages.insert(items->at(i).getOptionalString("message"));
    }
    CHECK_EQ(messages.size(), std::size_t{2});
    bool submitted = false, completed = false;
    for (const auto& m : messages) {
        submitted = submitted || m.rfind("Submitted: ", 0) == 0;
        completed = completed || m.rfind("Completed: ", 0) == 0;
    }
    CHECK(submitted);
    CHECK(completed);
}

// The dashboard called the disabled legacy logger's endpoints (HTTP 503) on
// every visit; /health now says whether that logger exists.
TLX_TEST(regression_health_reports_legacy_logger_availability) {
    Env env;
    CHECK(!Env::data(env.call("GET", "/api/v2/health", "")).find("legacyLogger")->asBool());
    env.api->setLegacyLoggerEnabled(true);
    CHECK(Env::data(env.call("GET", "/api/v2/health", "")).find("legacyLogger")->asBool());
}

// "Most active accounts" summed minor units across currencies and the page
// formatted every figure as INR; each entry now carries its currency and the
// ranking is per currency.
TLX_TEST(regression_top_accounts_are_ranked_per_currency) {
    Env env;
    const std::string inr = env.openAccount("Rupee holder");
    const std::string jpy = Env::data(env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Yen holder","currency":"JPY"})"))
                                .getOptionalString("id");
    env.credit(inr, "10");   // 1,000 minor units
    env.call("POST", "/api/v2/transactions", "operator",
             R"({"kind":"credit","amount":"5000","currency":"JPY","destinationAccountId":")" + jpy + R"("})");   // 5,000 minor units
    const Value top = *Env::data(env.call("GET", "/api/v2/analytics/summary", "admin")).find("topAccounts");
    bool sawInr = false, sawJpy = false;
    for (std::size_t i = 0; i < top.size(); ++i) {
        const auto id = top.at(i).getOptionalString("accountId");
        if (id == inr) sawInr = top.at(i).getOptionalString("currency") == "INR" && top.at(i).find("volumeMinor")->asInt() == 1000;
        if (id == jpy) sawJpy = top.at(i).getOptionalString("currency") == "JPY" && top.at(i).find("volumeMinor")->asInt() == 5000;
    }
    CHECK(sawInr);
    CHECK(sawJpy);
}

// Regression (audit recheck, 12 Nov 2026): upholding a dispute marked it final
// (and, on the refund path, marked the original `completed`) while the
// compensating refund/reversal was still waiting for multi-party approval —
// and nothing changed if approvers then rejected that compensation. A dispute
// now reports its real settlement, the original stays `disputed` until money
// actually moves, and an unsuccessful compensation can be decided again.
TLX_TEST(regression_dispute_is_settled_only_when_its_compensation_executes) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string b = env.openAccount("Holder B");
    for (int i = 0; i < 3; ++i) env.credit(a, "40000");
    auto txnState = [&](const std::string& id) { return Env::data(env.call("GET", "/api/v2/transactions/" + id, "admin")).getOptionalString("state"); };
    auto approveBoth = [&](const std::string& id) {
        CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/approve", "approver1", R"({"reason":"ok"})").first, 200);
        CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/approve", "approver2", R"({"reason":"ok"})").first, 200);
        CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/execute", "operator").first, 200);
    };
    const std::string t = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                             R"({"kind":"transfer","amount":"60000","currency":"INR","sourceAccountId":")" + a +
                                                 R"(","destinationAccountId":")" + b + R"("})")).getOptionalString("id");
    approveBoth(t);
    CHECK_EQ(txnState(t), std::string("completed"));
    const std::string dsp = Env::data(env.call("POST", "/api/v2/transactions/" + t + "/dispute", "operator",
                                               R"({"reason":"Goods never delivered"})")).getOptionalString("id");
    // Uphold: the 60,000 reversal needs two approvals, so nothing is settled yet.
    Value d = Env::data(env.call("POST", "/api/v2/disputes/" + dsp + "/resolve", "admin", R"({"upheld":true,"resolution":"Supplier confirmed non-delivery"})"));
    CHECK_EQ(d.getOptionalString("status"), std::string("upheld"));
    CHECK_EQ(d.getOptionalString("settlement"), std::string("awaiting_compensation"));
    CHECK_EQ(d.getOptionalString("compensationState"), std::string("pending_approval"));
    CHECK_EQ(txnState(t), std::string("disputed"));
    const std::string comp1 = d.getOptionalString("compensatingTransactionId");
    // A second decision while the compensation is in progress is refused.
    CHECK_EQ(env.call("POST", "/api/v2/disputes/" + dsp + "/resolve", "admin", R"({"upheld":true,"resolution":"again please"})").first, 409);
    // Approvers reject the reversal: no money moved, the dispute says so and may be decided again.
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + comp1 + "/reject", "approver1", R"({"reason":"Need supplier letter"})").first, 200);
    const Value list = *Env::data(env.call("GET", "/api/v2/disputes", "admin")).find("items");
    CHECK_EQ(list.at(0).getOptionalString("settlement"), std::string("compensation_unsuccessful"));
    CHECK_EQ(txnState(t), std::string("disputed"));
    {
        std::lock_guard<std::mutex> lock(env.p->mutex());
        CHECK_EQ(AccountRepository(env.p->store()).find(b)->balance().minorUnits(), std::int64_t{6000000});
    }
    d = Env::data(env.call("POST", "/api/v2/disputes/" + dsp + "/resolve", "admin", R"({"upheld":true,"resolution":"Supplier letter received"})"));
    const std::string comp2 = d.getOptionalString("compensatingTransactionId");
    CHECK(comp2 != comp1 && !comp2.empty());
    CHECK_EQ(d.getOptionalString("settlement"), std::string("awaiting_compensation"));
    approveBoth(comp2);
    CHECK_EQ(txnState(t), std::string("reversed"));
    const Value detail = Env::data(env.call("GET", "/api/v2/transactions/" + t, "admin"));
    CHECK_EQ(detail.find("disputes")->at(0).getOptionalString("settlement"), std::string("settled"));
    CHECK_EQ(env.call("POST", "/api/v2/disputes/" + dsp + "/resolve", "admin", R"({"upheld":false,"resolution":"too late now"})").first, 409);
    std::lock_guard<std::mutex> lock(env.p->mutex());
    CHECK_EQ(AccountRepository(env.p->store()).find(a)->balance().minorUnits(), std::int64_t{12000000});
    CHECK_EQ(AccountRepository(env.p->store()).find(b)->balance().minorUnits(), std::int64_t{0});
}

// Refund path of the same rule: after a partial refund, an upheld dispute
// refunds the remainder; the original returns to `completed` only once that
// refund has executed.
TLX_TEST(regression_dispute_refund_path_closes_original_after_refund) {
    Env env;
    const std::string a = env.openAccount("Holder A");
    const std::string b = env.openAccount("Holder B");
    env.credit(a, "1000");
    const std::string t = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                             R"({"kind":"transfer","amount":"1000","currency":"INR","sourceAccountId":")" + a +
                                                 R"(","destinationAccountId":")" + b + R"("})")).getOptionalString("id");
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + t + "/refund", "operator", R"({"amount":"100","memo":"partial"})").first, 201);
    const std::string dsp = Env::data(env.call("POST", "/api/v2/transactions/" + t + "/dispute", "operator",
                                               R"({"reason":"Rest of order missing"})")).getOptionalString("id");
    const Value d = Env::data(env.call("POST", "/api/v2/disputes/" + dsp + "/resolve", "admin", R"({"upheld":true,"resolution":"Refund the remainder"})"));
    CHECK_EQ(d.getOptionalString("settlement"), std::string("settled"));      // 900 is below the threshold: executed at once
    const Value orig = Env::data(env.call("GET", "/api/v2/transactions/" + t, "admin"));
    CHECK_EQ(orig.getOptionalString("state"), std::string("completed"));
    CHECK_EQ(orig.find("refunded")->find("minor")->asInt(), std::int64_t{100000});
    // A rejected dispute closes with the original standing.
    const std::string t2 = Env::data(env.call("POST", "/api/v2/transactions", "operator",
                                              R"({"kind":"transfer","amount":"50","currency":"INR","sourceAccountId":")" + a +
                                                  R"(","destinationAccountId":")" + b + R"("})")).getOptionalString("id");
    const std::string d2 = Env::data(env.call("POST", "/api/v2/transactions/" + t2 + "/dispute", "operator", R"({"reason":"Customer unsure"})")).getOptionalString("id");
    const Value r2 = Env::data(env.call("POST", "/api/v2/disputes/" + d2 + "/resolve", "admin", R"({"upheld":false,"resolution":"Valid purchase"})"));
    CHECK_EQ(r2.getOptionalString("settlement"), std::string("closed_original_stands"));
    CHECK_EQ(Env::data(env.call("GET", "/api/v2/transactions/" + t2, "admin")).getOptionalString("state"), std::string("completed"));
}

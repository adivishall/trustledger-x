// TrustLedger X — HTTP API v2 contract + security tests (no sockets: requests
// go straight into TlxApi::handle, exactly as the server would deliver them).
#include "TestHarness.h"

#include "tlx/api/TlxApi.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/Platform.h"
#include "util/Json.h"

using namespace tlx;
using tetl::json::Value;

namespace {
struct ApiEnv {
    std::unique_ptr<Platform> p;
    std::unique_ptr<TlxApi> api;
    std::map<std::string, std::string> tokens;

    explicit ApiEnv(bool allowDeviceAttackSimulation = false) {
        PlatformConfig c;
        c.dataDir = tlxtest::tempDir("api").string();
        c.startScheduler = false;
        c.autoCheckpointEvery = 0;
        c.allowDeviceAttackSimulation = allowDeviceAttackSimulation;
        p = std::make_unique<Platform>(c);
        api = std::make_unique<TlxApi>(*p);
        const char* pw = "api-test-password";
        p->auth().createUser("admin", "Admin", {Role::Admin}, pw);
        p->auth().createUser("operator", "Operator", {Role::Operator}, pw);
        p->auth().createUser("approver1", "Approver 1", {Role::Approver}, pw);
        p->auth().createUser("approver2", "Approver 2", {Role::Approver}, pw);
        p->auth().createUser("auditor", "Auditor", {Role::Auditor}, pw);
        for (const char* u : {"admin", "operator", "approver1", "approver2", "auditor"}) {
            Value body = Value::object();
            body.set("username", Value(u));
            body.set("password", Value(pw));
            tokens[u] = call("POST", "/api/v2/auth/login", "", body.serialize()).second.find("data")->getOptionalString("token");
        }
    }

    std::pair<int, Value> call(const std::string& method, const std::string& path, const std::string& user,
                               const std::string& body = "", std::map<std::string, std::string> headers = {}) {
        tetl::HttpRequest req;
        req.method = method;
        const auto q = path.find('?');
        req.path = path.substr(0, q);
        if (q != std::string::npos) {
            std::stringstream ss(path.substr(q + 1));
            std::string kv;
            while (std::getline(ss, kv, '&')) {
                const auto eq = kv.find('=');
                req.params[kv.substr(0, eq)] = eq == std::string::npos ? "" : kv.substr(eq + 1);
            }
        }
        req.body = body;
        req.headers = std::move(headers);
        if (!user.empty()) req.headers["authorization"] = "Bearer " + tokens[user];
        const auto res = api->handle(req);
        Value v;
        try {
            v = tetl::json::parse(res.body);
        } catch (...) {
            v = Value(res.body);
        }
        return {res.status, v};
    }
    Value data(const std::pair<int, Value>& r) { return *r.second.find("data"); }
};
} // namespace

TLX_TEST(api_authentication_authorization_and_errors) {
    ApiEnv env;
    CHECK_EQ(env.call("GET", "/api/v2/health", "").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/overview", "").first, 401);                       // no token
    CHECK_EQ(env.call("POST", "/api/v2/auth/login", "", R"({"username":"admin","password":"wrong-password"})").first, 401);
    CHECK_EQ(env.call("GET", "/api/v2/overview", "auditor").first, 200);
    CHECK_EQ(env.call("POST", "/api/v2/accounts", "auditor", R"({"holderName":"X"})").first, 403);   // read-only role
    CHECK_EQ(env.call("POST", "/api/v2/accounts", "operator", "{not json").first, 400);
    CHECK_EQ(env.call("GET", "/api/v2/nope", "operator").first, 404);
    CHECK_EQ(env.call("DELETE", "/api/v2/accounts", "operator").first, 405);
    const auto me = env.data(env.call("GET", "/api/v2/auth/me", "approver1"));
    CHECK(me.serialize().find("approve_transaction") != std::string::npos);
    CHECK(me.serialize().find("password") == std::string::npos);                       // no secrets leak
    CHECK_EQ(env.call("POST", "/api/v2/auth/logout", "auditor").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/overview", "auditor").first, 401);                // token revoked
}

TLX_TEST(api_end_to_end_maker_checker_flow_and_evidence) {
    ApiEnv env;
    auto acc = env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Treasury","currency":"INR"})");
    CHECK_EQ(acc.first, 201);
    const std::string treasury = env.data(acc).getOptionalString("id");
    const std::string vendor = env.data(env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Vendor"})")).getOptionalString("id");
    for (int i = 0; i < 2; ++i) {
        CHECK_EQ(env.call("POST", "/api/v2/transactions", "operator",
                          R"({"type":"credit","amount":"40000","destinationAccountId":")" + treasury + R"("})").first, 201);
    }
    // Idempotency-Key header: second POST replays.
    const std::string body = R"({"type":"transfer","amount":"60000","sourceAccountId":")" + treasury +
                             R"(","destinationAccountId":")" + vendor + R"(","memo":"Supplier"})";
    auto created = env.call("POST", "/api/v2/transactions", "operator", body, {{"idempotency-key", "k-1"}});
    CHECK_EQ(created.first, 201);
    const std::string id = env.data(created).getOptionalString("id");
    CHECK_EQ(env.data(created).getOptionalString("state"), std::string("pending_approval"));
    auto replay = env.call("POST", "/api/v2/transactions", "operator", body, {{"idempotency-key", "k-1"}});
    CHECK_EQ(replay.first, 200);
    CHECK_EQ(env.data(replay).getOptionalString("id"), id);
    // Approval queue + approvals with signatures.
    const auto pending = env.data(env.call("GET", "/api/v2/approvals/pending", "approver1"));
    CHECK_EQ(pending.size(), std::size_t{1});
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/approve", "operator", "{}").first, 403);
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/approve", "approver1", R"({"reason":"ok"})").first, 200);
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/execute", "operator").first, 409);   // not yet approved
    CHECK_EQ(env.call("POST", "/api/v2/transactions/" + id + "/approve", "approver2", "{}").first, 200);
    const auto executed = env.call("POST", "/api/v2/transactions/" + id + "/execute", "operator");
    CHECK_EQ(env.data(executed).getOptionalString("state"), std::string("completed"));
    const auto detail = env.data(env.call("GET", "/api/v2/transactions/" + id, "auditor"));
    CHECK_EQ(detail.find("approvals")->size(), std::size_t{2});
    CHECK_EQ(detail.find("journal")->size(), std::size_t{2});
    CHECK(detail.find("events")->size() >= 4);
    // Insufficient funds is a recorded failure, not a 500.
    auto failed = env.call("POST", "/api/v2/transactions", "operator",
                           R"({"type":"debit","amount":"30000","sourceAccountId":")" + vendor + R"("})");
    CHECK_EQ(failed.first, 201);
    CHECK_EQ(env.data(env.call("POST", "/api/v2/transactions", "operator",
                               R"({"type":"debit","amount":"70000","sourceAccountId":")" + vendor + R"("})")).getOptionalString("state"),
             std::string("pending_approval"));
    // Evidence export -> verify through the API with deployment anchors.
    auto pkg = env.call("GET", "/api/v2/evidence/" + id, "auditor");
    CHECK_EQ(pkg.first, 200);
    Value vbody = Value::object();
    vbody.set("package", pkg.second);
    const auto report = env.data(env.call("POST", "/api/v2/evidence/verify", "auditor", vbody.serialize()));
    CHECK_EQ(report.getOptionalString("status"), std::string("VERIFIED"));
    // Integrity + forensics + analytics endpoints respond.
    CHECK_EQ(env.data(env.call("POST", "/api/v2/integrity/verify", "auditor", R"({"strategy":"full"})")).getOptionalString("status"),
             std::string("valid"));
    CHECK_EQ(env.call("POST", "/api/v2/forensics/simulate", "auditor", R"({"attack":"timestamp_change"})").first, 201);
    CHECK_EQ(env.call("GET", "/api/v2/forensics/incidents", "auditor").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/analytics/summary", "auditor").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/analytics/anomalies", "auditor").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/integrity/chain?limit=5", "auditor").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/audit", "auditor").first, 200);
    CHECK_EQ(env.call("GET", "/api/v2/audit", "operator").first, 403);
}

TLX_TEST(api_sync_and_policy_endpoints) {
    ApiEnv env;
    const std::string a = env.data(env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Alice"})")).getOptionalString("id");
    const std::string b = env.data(env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Shop"})")).getOptionalString("id");
    env.call("POST", "/api/v2/transactions", "operator", R"({"type":"credit","amount":"1000","destinationAccountId":")" + a + R"("})");
    const auto dev = env.data(env.call("POST", "/api/v2/sync/devices", "operator", R"({"name":"Tablet"})"));
    const std::string d = dev.getOptionalString("id");
    CHECK_EQ(env.call("POST", "/api/v2/sync/devices/" + d + "/envelopes", "operator",
                      R"({"accountId":")" + a + R"(","amount":"300"})").first, 201);
    CHECK_EQ(env.call("POST", "/api/v2/sync/devices/" + d + "/online", "operator", R"({"online":false})").first, 200);
    CHECK_EQ(env.call("POST", "/api/v2/sync/devices/" + d + "/offline-transactions", "operator",
                      R"({"amount":"250","sourceAccountId":")" + a + R"(","destinationAccountId":")" + b + R"("})").first, 201);
    env.call("POST", "/api/v2/sync/devices/" + d + "/online", "operator", R"({"online":true})");
    const auto session = env.data(env.call("POST", "/api/v2/sync/devices/" + d + "/sync", "operator", "{}"));
    CHECK_EQ(session.getOptionalString("status"), std::string("completed"));
    CHECK_EQ(session.find("applied")->asInt(), 1);
    const auto detail = env.data(env.call("GET", "/api/v2/sync/devices/" + d, "operator"));
    CHECK_EQ(detail.find("localLog")->size(), std::size_t{1});
    // Policy: admin can change thresholds, operator cannot.
    const std::string pol = R"({"rules":[{"currency":"INR","minAmount":"500","requiredApprovals":1}],"approvalValidityHours":24,"pendingExpiryHours":48})";
    CHECK_EQ(env.call("PUT", "/api/v2/policy", "operator", pol).first, 403);
    CHECK_EQ(env.call("PUT", "/api/v2/policy", "admin", pol).first, 200);
    const auto t = env.data(env.call("POST", "/api/v2/transactions", "operator",
                                     R"({"type":"transfer","amount":"600","sourceAccountId":")" + a + R"(","destinationAccountId":")" + b + R"("})"));
    CHECK_EQ(t.getOptionalString("state"), std::string("pending_approval"));
}

TLX_TEST(api_conflict_visibility_and_device_attack_opt_in) {
    // Approvers decide conflicts, so they must be able to list them; roles with
    // neither manage_devices nor resolve_conflicts must not.
    for (const char* who : {"operator", "approver1", "admin"}) {
        CHECK_EQ(ApiEnv().call("GET", "/api/v2/sync/conflicts?status=open", who).first, 200);
    }
    ApiEnv env;
    CHECK_EQ(env.call("GET", "/api/v2/sync/conflicts", "auditor").first, 403);
    CHECK_EQ(env.call("GET", "/api/v2/sync/conflicts", "").first, 401);

    // The cloned-device simulation writes to a live device log, so it is refused
    // unless the instance was explicitly started for disposable demo data.
    const std::string a = env.data(env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Alice"})")).getOptionalString("id");
    const std::string b = env.data(env.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Shop"})")).getOptionalString("id");
    const std::string d = env.data(env.call("POST", "/api/v2/sync/devices", "operator", R"({"name":"Tablet"})")).getOptionalString("id");
    const std::string forge = R"({"deviceSeq":1,"amount":"5","sourceAccountId":")" + a + R"(","destinationAccountId":")" + b + R"("})";
    const auto refused = env.call("POST", "/api/v2/sync/devices/" + d + "/equivocate", "auditor", forge);
    CHECK_EQ(refused.first, 409);
    CHECK_EQ(env.data(env.call("GET", "/api/v2/health", "")).find("deviceAttackSimulation")->asBool(), false);

    ApiEnv demo(true);
    CHECK_EQ(env.data(demo.call("GET", "/api/v2/health", "")).find("deviceAttackSimulation")->asBool(), true);
    const std::string a2 = demo.data(demo.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Alice"})")).getOptionalString("id");
    const std::string b2 = demo.data(demo.call("POST", "/api/v2/accounts", "operator", R"({"holderName":"Shop"})")).getOptionalString("id");
    demo.call("POST", "/api/v2/transactions", "operator", R"({"type":"credit","amount":"100","destinationAccountId":")" + a2 + R"("})");
    const std::string d2 = demo.data(demo.call("POST", "/api/v2/sync/devices", "operator", R"({"name":"Tablet"})")).getOptionalString("id");
    demo.call("POST", "/api/v2/sync/devices/" + d2 + "/online", "operator", R"({"online":false})");
    CHECK_EQ(demo.call("POST", "/api/v2/sync/devices/" + d2 + "/offline-transactions", "operator",
                       R"({"amount":"5","sourceAccountId":")" + a2 + R"(","destinationAccountId":")" + b2 + R"("})").first, 201);
    const std::string forge2 = R"({"deviceSeq":1,"amount":"6","sourceAccountId":")" + a2 + R"(","destinationAccountId":")" + b2 + R"("})";
    CHECK_EQ(demo.call("POST", "/api/v2/sync/devices/" + d2 + "/equivocate", "auditor", forge2).first, 201);
}

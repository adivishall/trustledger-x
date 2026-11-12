// TrustLedger X — api/TlxApi.cpp  (HTTP API v2)
#include "tlx/api/TlxApi.h"

#include "repositories/Database.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/Analytics.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/BackupService.h"
#include "tlx/services/EvidenceService.h"
#include "tlx/services/Forensics.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/Sync.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <algorithm>
#include <iostream>

namespace tlx {

using tetl::HttpRequest;
using tetl::HttpResponse;
using tetl::json::Value;

namespace {

// ---------------------------------------------------------------------------
// Serializers
// ---------------------------------------------------------------------------
Value iso(std::int64_t ms) { return Value(isoFromMillis(ms)); }
Value isoOpt(const std::optional<std::int64_t>& ms) { return ms ? iso(*ms) : Value(); }

Value moneyJson(const Money& m) {
    Value o = Value::object();
    o.set("minor", Value(m.minorUnits()));
    o.set("currency", Value(currencyCode(m.currency())));
    o.set("decimal", Value(m.toDecimalString()));
    o.set("display", Value(m.format()));
    return o;
}

Value userJson(const User& u, bool withPermissions = false) {
    Value o = Value::object();
    o.set("id", Value(u.id()));
    o.set("username", Value(u.username()));
    o.set("displayName", Value(u.displayName()));
    Value roles = Value::array();
    for (Role r : u.roles()) roles.pushBack(Value(toString(r)));
    o.set("roles", std::move(roles));
    o.set("active", Value(u.active()));
    o.set("signingKeyId", Value(crypto::Ed25519KeyPair::keyIdFor(u.signingPublicKey())));
    if (withPermissions) {
        Value perms = Value::array();
        for (Permission p : u.permissions()) perms.pushBack(Value(toString(p)));
        o.set("permissions", std::move(perms));
    }
    return o;
}

Value accountJson(const Account& a) {
    Value o = Value::object();
    o.set("id", Value(a.id()));
    o.set("holderName", Value(a.holderName()));
    o.set("currency", Value(currencyCode(a.currency())));
    o.set("kind", Value(toString(a.kind())));
    o.set("status", Value(toString(a.status())));
    o.set("balance", moneyJson(a.balance()));
    o.set("perTransactionLimit", a.perTransactionLimit() ? moneyJson(*a.perTransactionLimit()) : Value());
    o.set("dailyDebitLimit", a.dailyDebitLimit() ? moneyJson(*a.dailyDebitLimit()) : Value());
    o.set("createdAt", iso(a.createdAtMs()));
    return o;
}

Value txnJson(const FinancialTransaction& t) {
    Value o = Value::object();
    o.set("id", Value(t.id()));
    o.set("kind", Value(t.kindName()));
    o.set("state", Value(toString(t.state())));
    o.set("amount", moneyJson(t.amount()));
    o.set("sourceAccountId", Value(t.sourceAccountId()));
    o.set("destinationAccountId", Value(t.destinationAccountId()));
    o.set("originalTransactionId", Value(t.originalTransactionId()));
    o.set("memo", Value(t.memo()));
    o.set("category", Value(t.category()));
    o.set("createdBy", Value(t.createdBy()));
    o.set("createdAt", iso(t.createdAtMs()));
    o.set("updatedAt", iso(t.updatedAtMs()));
    o.set("executedAt", isoOpt(t.executedAtMs()));
    o.set("scheduledFor", isoOpt(t.scheduledForMs()));
    o.set("requiredApprovals", Value(t.requiredApprovals()));
    o.set("version", Value(t.version()));
    o.set("digest", Value(t.digest()));
    o.set("refunded", moneyJson(t.refundedAmount()));
    o.set("failureReason", Value(t.failureReason()));
    o.set("originDevice", Value(t.originDeviceId()));
    o.set("description", Value(t.describe()));
    return o;
}

Value approvalJson(const ApprovalRecord& a, const FinancialTransaction* t, std::int64_t now) {
    Value o = Value::object();
    o.set("id", Value(a.id));
    o.set("transactionId", Value(a.transactionId));
    o.set("version", Value(a.transactionVersion));
    o.set("digest", Value(a.transactionDigest));
    o.set("approverId", Value(a.approverId));
    o.set("decision", Value(toString(a.decision)));
    o.set("reason", Value(a.reason));
    o.set("signedAt", iso(a.signedAtMs));
    o.set("expiresAt", iso(a.expiresAtMs));
    o.set("publicKeyId", Value(crypto::Ed25519KeyPair::keyIdFor(a.publicKeyHex)));
    o.set("signature", Value(a.signatureHex));
    o.set("signatureValid", Value(a.signatureValid()));
    std::string status = "valid";
    if (t && (a.transactionVersion != t->version() || !a.appliesTo(t->digest()))) status = "stale_version";
    else if (a.expiredAt(now)) status = "expired";
    o.set("status", Value(status));
    return o;
}

Value lineJson(const JournalLine& l) {
    Value o = Value::object();
    o.set("lineId", Value(l.lineId));
    o.set("journalId", Value(l.journalId));
    o.set("transactionId", Value(l.transactionId));
    o.set("accountId", Value(l.accountId));
    o.set("side", Value(toString(l.side)));
    o.set("amount", moneyJson(l.amount));
    o.set("createdAt", iso(l.createdAtMs));
    return o;
}

Value eventJson(const ChainEvent& e) {
    Value o = Value::object();
    o.set("seq", Value(e.seq));
    o.set("eventId", Value(e.eventId));
    o.set("type", Value(e.type));
    o.set("subjectId", Value(e.subjectId));
    o.set("payload", Value(e.payload));
    o.set("payloadHash", Value(e.payloadHash));
    o.set("prevHash", Value(e.prevHash));
    o.set("hash", Value(e.hash));
    o.set("createdAt", iso(e.createdAtMs));
    return o;
}

Value checkpointJson(const Checkpoint& c) {
    Value o = Value::object();
    o.set("id", Value(c.id));
    o.set("treeSize", Value(c.treeSize));
    o.set("headHash", Value(c.headHash));
    o.set("merkleRoot", Value(c.merkleRoot));
    o.set("createdAt", iso(c.createdAtMs));
    o.set("previousCheckpointHash", Value(c.previousCheckpointHash));
    o.set("witnessId", Value(c.witnessId));
    o.set("witnessKeyId", Value(crypto::Ed25519KeyPair::keyIdFor(c.witnessPublicKey)));
    o.set("signatureValid", Value(c.signatureValid()));
    o.set("checkpointHash", Value(c.checkpointHash));
    return o;
}

template <typename T>
Value docJson(const T& d) {   // function template over the DocumentTraits specializations
    return DocumentTraits<T>::toJson(d);
}

// A dispute plus its settlement, derived at read time from the compensating
// transaction's real state (stored disputes keep their original format):
//   awaiting_decision            open, no decision yet
//   closed_original_stands       rejected: the original transaction stands
//   awaiting_compensation        upheld; the refund/reversal has not executed yet
//                                (e.g. it is waiting for multi-party approval)
//   settled                      upheld and the compensation executed
//   compensation_unsuccessful    upheld, but the compensation was rejected,
//                                expired, cancelled or failed; no money moved
//                                and the dispute can be decided again
Value disputeJson(const Dispute& d, const TransactionStore& txns) {
    Value o = docJson(d);
    std::string compState;
    if (!d.compensatingTransactionId.empty()) {
        if (const auto comp = txns.find(d.compensatingTransactionId)) compState = toString(comp->state());
    }
    std::string settlement = "awaiting_decision";
    if (d.status == DisputeStatus::Rejected) {
        settlement = "closed_original_stands";
    } else if (d.status == DisputeStatus::Upheld) {
        if (compState.empty() || compState == "completed") settlement = "settled";
        else if (compState == "failed" || compState == "rejected" || compState == "expired" || compState == "cancelled")
            settlement = "compensation_unsuccessful";
        else settlement = "awaiting_compensation";
    }
    o.set("compensationState", Value(compState));
    o.set("settlement", Value(settlement));
    return o;
}


template <typename T, typename F>
Value pageJson(const PagedResult<T>& page, F&& toJson) {
    Value o = Value::object();
    Value items = Value::array();
    for (const auto& item : page.items) items.pushBack(toJson(item));
    o.set("items", std::move(items));
    o.set("total", Value(page.total));
    o.set("page", Value(page.page));
    o.set("pageSize", Value(page.pageSize));
    o.set("totalPages", Value(page.totalPages()));
    return o;
}

PageRequest pageOf(const RouteContext& c) {
    return PageRequest{c.queryInt("page", 1), c.queryInt("pageSize", 20)}.normalized();
}

std::string bodyStr(const RouteContext& c, const char* key) { return c.body.getOptionalString(key); }
std::string requireStr(const RouteContext& c, const char* key) {
    const std::string v = c.body.getOptionalString(key);
    if (v.empty()) throw ValidationException(std::string("Field '") + key + "' is required.");
    return v;
}

Currency currencyParam(const std::string& code) {
    const auto c = currencyFromCode(code.empty() ? "INR" : code);
    if (!c) throw ValidationException("Unsupported currency '" + code + "'.");
    return *c;
}

Value reconciliationJson(const ReconciliationReport& r) {
    Value o = Value::object();
    o.set("status", Value(r.status));
    o.set("accountsChecked", Value(r.accountsChecked));
    o.set("journalLines", Value(r.journalLines));
    Value totals = Value::object();
    for (const auto& [c, v] : r.currencyTotals) totals.set(c, Value(v));
    o.set("currencyTotals", std::move(totals));
    Value fs = Value::array();
    for (const auto& f : r.findings) fs.pushBack(toJson(f));
    o.set("findings", std::move(fs));
    o.set("at", iso(r.atMs));
    return o;
}

Value witnessComparisonJson(const WitnessComparison& c) {
    Value o = Value::object();
    o.set("witnessId", Value(c.witnessId));
    o.set("status", Value(c.status));
    o.set("detail", Value(c.detail));
    o.set("witnessedTreeSize", Value(c.witnessedTreeSize));
    o.set("liveTreeSize", Value(c.liveTreeSize));
    return o;
}

Value anomalyJson(const AnomalyFlag& f) {
    Value o = Value::object();
    o.set("transactionId", Value(f.transactionId));
    o.set("accountId", Value(f.accountId));
    o.set("rule", Value(f.rule));
    o.set("severity", Value(f.severity));
    o.set("score", Value(f.score));
    o.set("explanation", Value(f.explanation));
    o.set("at", iso(f.atMs));
    return o;
}

Value offlineEventJson(const OfflineEvent& e) {
    Value o = Value::object();
    o.set("deviceSeq", Value(e.deviceSeq));
    o.set("eventId", Value(e.eventId));
    o.set("hash", Value(e.hash));
    o.set("prevHash", Value(e.prevHash));
    o.set("signature", Value(e.signature));
    o.set("outcome", Value(e.outcome));
    o.set("recordedAt", iso(e.recordedAtMs));
    try {
        o.set("payload", tetl::json::parse(e.payload));
    } catch (const std::exception&) {
        o.set("payload", Value(e.payload));
    }
    return o;
}

} // namespace

// ===========================================================================
TlxApi::TlxApi(Platform& platform, LoginRateLimitPolicy loginPolicy)
    : m_platform(platform), m_loginLimiter(loginPolicy) {
    m_router.setAuthenticator([this](const std::string& token) { return m_platform.auth().authenticate(token); });
    registerRoutes();
}

namespace {
// Maps every exception to a JSON error response (TlxApi::handle never throws).
template <typename F>
HttpResponse guarded(F&& f) {
    try {
        return f();
    } catch (const TlxException& e) {
        return fail(e.httpStatus(), e.code(), e.what());   // virtual dispatch on the exception type
    } catch (const tetl::sqlite_error& e) {
        std::cerr << "[tlx api] storage error: " << e.what() << "\n";
        return fail(500, "storage_failure", "A storage error occurred; the operation was rolled back.");
    } catch (const std::runtime_error& e) {
        const std::string msg = e.what();
        if (msg.find("JSON parse error") != std::string::npos) return fail(400, "malformed_json", msg);
        // Wrong JSON types from the request body (e.g. "amount": 1000 instead of
        // "1000") are client errors. Amounts are deliberately strings: no
        // binary floating point ever touches money.
        if (msg.rfind("field must be a string: ", 0) == 0) {
            const std::string field = msg.substr(24);
            return fail(400, "validation_failed",
                        "Field '" + field + "' must be a JSON string" +
                            (field == "amount" ? " such as \"1250.50\" (amounts are never JSON numbers)." : "."));
        }
        if (msg.rfind("field must be an integer: ", 0) == 0) {
            return fail(400, "validation_failed", "Field '" + msg.substr(26) + "' must be a whole number.");
        }
        std::cerr << "[tlx api] " << msg << "\n";
        return fail(500, "internal_error", msg);
    } catch (const std::exception& e) {
        std::cerr << "[tlx api] " << e.what() << "\n";
        return fail(500, "internal_error", e.what());
    }
}
} // namespace

HttpResponse TlxApi::handle(const HttpRequest& original) {
    HttpRequest req = original;
    const std::string prefix = "/api/v2";
    req.path = req.path.size() > prefix.size() ? req.path.substr(prefix.size()) : "/";
    if (req.method == "POST" && req.path == "/auth/login") return guarded([&] { return login(req); });
    return guarded([&] {
        std::lock_guard<std::mutex> lock(m_platform.mutex());   // single SQLite writer
        if (auto res = m_router.dispatch(req)) {
            res->contentType = res->contentType.empty() ? "application/json; charset=utf-8" : res->contentType;
            return *res;
        }
        return fail(404, "not_found", "Unknown endpoint: " + original.path);
    });
}

HttpResponse TlxApi::login(const HttpRequest& req) {
    Platform& P = m_platform;
    Value body;
    try {
        body = req.body.empty() ? Value::object() : tetl::json::parse(req.body);
    } catch (const std::exception&) {
        throw ValidationException("Request body is not valid JSON.");
    }
    if (!body.isObject()) throw ValidationException("Request body must be a JSON object.");
    const std::string username = body.getOptionalString("username");
    const std::string password = body.getOptionalString("password");
    if (username.empty()) throw ValidationException("Field 'username' is required.");
    if (password.empty()) throw ValidationException("Field 'password' is required.");
    if (password.size() > 1024) throw ValidationException("Field 'password' is too long.");

    const auto decision = m_loginLimiter.tryBegin(username, P.clock().nowMillis());
    if (!decision.allowed) {
        const std::int64_t secs = std::max<std::int64_t>(1, (decision.retryAfterMs + 999) / 1000);
        HttpResponse r = fail(429, "rate_limited",
                              "Too many sign-in attempts. Try again in " + std::to_string(secs) + " seconds.");
        r.headers.emplace_back("Retry-After", std::to_string(secs));
        return r;
    }
    bool settled = false;
    try {
        const LoginCandidate candidate = [&] {
            std::lock_guard<std::mutex> lock(P.mutex());
            return P.auth().findLoginCandidate(username);
        }();
        // PBKDF2 (twice on success) WITHOUT the platform mutex: other requests keep flowing.
        auto verified = P.auth().verifyCredentials(candidate, password);
        if (!verified) {
            m_loginLimiter.recordFailure(username, P.clock().nowMillis());
            settled = true;
            throw AuthenticationException("Invalid username or password.");
        }
        const LoginResult res = [&] {
            std::lock_guard<std::mutex> lock(P.mutex());
            return P.auth().completeLogin(std::move(*verified));
        }();
        m_loginLimiter.recordSuccess(username, P.clock().nowMillis());
        settled = true;
        Value o = Value::object();
        o.set("token", Value(res.token));
        o.set("expiresAt", iso(res.expiresAtMs));
        o.set("user", userJson(res.user, true));
        return ok(o);
    } catch (...) {
        if (!settled) m_loginLimiter.recordFailure(username, P.clock().nowMillis());
        throw;
    }
}

void TlxApi::registerRoutes() {
    Platform& P = m_platform;
    Router& R = m_router;
    using Ctx = RouteContext;

    // ---------------------------------------------------------------- health
    R.add("GET", "/health", [&P, this](Ctx&) {
        Value o = Value::object();
        o.set("status", Value("ok"));
        o.set("product", Value("TrustLedger X"));
        o.set("time", iso(P.clock().nowMillis()));
        o.set("schemaVersion", Value(P.store().schemaVersion()));
        o.set("chainEvents", Value(ChainRepository(P.store()).count()));
        o.set("witnesses", Value(static_cast<std::int64_t>(P.witnesses().witnesses().size())));
        o.set("witnessQuorum", Value(static_cast<std::int64_t>(P.witnesses().quorum())));
        o.set("sandbox", Value(P.config().sandbox));
        o.set("deviceAttackSimulation", Value(P.config().sandbox || P.config().allowDeviceAttackSimulation));
        o.set("legacyLogger", Value(m_legacyLogger.load()));
        return ok(o);
    });

    // ------------------------------------------------------------------ auth
    // POST /auth/login is handled by TlxApi::login (rate limited, PBKDF2 outside the mutex).
    R.addAuthenticated("POST", "/auth/logout", [&P](Ctx& c) {
        P.auth().logout(c.token);
        return ok(Value(true));
    });
    R.addAuthenticated("GET", "/auth/me", [](Ctx& c) { return ok(userJson(c.actor(), true)); });
    R.addAuthenticated("GET", "/directory", [&P](Ctx&) {
        Value arr = Value::array();
        for (const User& u : P.auth().users()) arr.pushBack(userJson(u));
        return ok(arr);
    });
    R.addProtected("POST", "/users", Permission::ManageUsers, [&P](Ctx& c) {
        std::set<Role> roles;
        if (const Value* rs = c.body.find("roles"); rs && rs->isArray()) {
            for (std::size_t i = 0; i < rs->size(); ++i) roles.insert(parseOrThrow<Role>(rs->at(i).asString(), "role"));
        }
        const User u = P.auth().createUser(requireStr(c, "username"), bodyStr(c, "displayName"), roles,
                                           requireStr(c, "password"));
        return ok(userJson(u, true), 201);
    });
    R.addProtected("POST", "/users/:id/active", Permission::ManageUsers, [&P](Ctx& c) {
        const Value* a = c.body.find("active");
        if (!a) throw ValidationException("Field 'active' is required.");
        if (c.param("id") == c.actor().id()) throw ValidationException("You cannot deactivate yourself.");
        P.auth().setUserActive(c.param("id"), a->asBool());
        return ok(Value(true));
    });

    // -------------------------------------------------------------- overview
    R.addAuthenticated("GET", "/overview", [&P](Ctx&) {
        Value o = P.analytics().overview();
        Value live = Value::object();
        for (const auto& [k, v] : P.liveMetrics().snapshot()) live.set(k, Value(v));
        o.set("live", std::move(live));
        const auto latest = P.integrity().latest();
        o.set("latestVerification", latest ? docJson(*latest) : Value());
        Value ws = Value::array();
        for (const auto& w : P.witnesses().compareAll()) ws.pushBack(witnessComparisonJson(w));
        o.set("witnesses", std::move(ws));
        o.set("eventsSinceCheckpoint", Value(P.eventsSinceCheckpoint()));
        const auto recon = P.lastReconciliation();
        o.set("reconciliation", recon ? reconciliationJson(*recon) : Value());
        o.set("schedulerError", Value(P.lastSchedulerError()));
        const auto audit = AuditLogRepository(P.store()).list(PageRequest{1, 12});
        Value recent = Value::array();
        for (const auto& a : audit.items) {
            Value e = Value::object();
            e.set("at", iso(a.atMs));
            e.set("actor", Value(a.actor));
            e.set("category", Value(a.category));
            e.set("message", Value(a.message));
            e.set("subjectId", Value(a.subjectId));
            e.set("chainSeq", Value(a.chainSeq));
            recent.pushBack(std::move(e));
        }
        o.set("recentActivity", std::move(recent));
        return ok(o);
    });

    // -------------------------------------------------------------- accounts
    R.addProtected("GET", "/accounts", Permission::ViewTransactions, [&P](Ctx& c) {
        return ok(pageJson(P.accounts().list(pageOf(c), c.query("kind"), c.query("status"), c.query("q")), accountJson));
    });
    R.addProtected("POST", "/accounts", Permission::OpenAccount, [&P](Ctx& c) {
        AccountKind kind = AccountKind::Customer;
        if (!bodyStr(c, "kind").empty()) kind = parseOrThrow<AccountKind>(bodyStr(c, "kind"), "account kind");
        const Account a = P.accounts().open(requireStr(c, "holderName"), currencyParam(bodyStr(c, "currency")), kind,
                                            c.actor().id());
        return ok(accountJson(a), 201);
    });
    R.addProtected("GET", "/accounts/:id", Permission::ViewTransactions, [&P](Ctx& c) {
        const auto d = P.accounts().detail(c.param("id"), pageOf(c));
        Value o = accountJson(d.account);
        o.set("journalBalance", moneyJson(Money::fromMinor(d.journalBalanceMinor, d.account.currency())));
        o.set("reconciled", Value(d.reconciled));
        o.set("lines", pageJson(d.recentLines, lineJson));
        TransactionFilter f;
        f.accountId = c.param("id");
        o.set("transactions", pageJson(P.engine().list(f, PageRequest{1, 10}),
                                       [](const std::unique_ptr<FinancialTransaction>& t) { return txnJson(*t); }));
        return ok(o);
    });
    R.addProtected("POST", "/accounts/:id/status", Permission::ManageAccounts, [&P](Ctx& c) {
        return ok(accountJson(P.accounts().setStatus(c.param("id"), requireStr(c, "action"), c.actor().id())));
    });
    R.addProtected("POST", "/accounts/:id/limits", Permission::ManageAccounts, [&P](Ctx& c) {
        const auto acc = AccountRepository(P.store()).find(c.param("id"));
        if (!acc) throw NotFoundException("Account not found.");
        auto lim = [&](const char* key) -> std::optional<Money> {
            const std::string v = bodyStr(c, key);
            if (v.empty()) return std::nullopt;
            return Money::parse(v, acc->currency());
        };
        return ok(accountJson(P.accounts().setLimits(c.param("id"), lim("perTransaction"), lim("daily"), c.actor().id())));
    });

    // ---------------------------------------------------------- transactions
    R.addProtected("GET", "/transactions", Permission::ViewTransactions, [&P](Ctx& c) {
        TransactionFilter f;
        f.state = c.query("state");
        f.kind = c.query("kind");
        f.accountId = c.query("account");
        f.search = c.query("search");
        f.category = c.query("category");
        if (!c.query("from").empty()) f.fromMs = millisFromIso(c.query("from") + "T00:00:00Z");
        if (!c.query("to").empty()) f.toMs = millisFromIso(c.query("to") + "T23:59:59Z");
        return ok(pageJson(P.engine().list(f, pageOf(c)),
                           [](const std::unique_ptr<FinancialTransaction>& t) { return txnJson(*t); }));
    });
    R.addProtected("POST", "/transactions", Permission::CreateTransaction, [&P](Ctx& c) {
        TransactionSpec spec = TransactionFactory::specFromJson(c.body, c.actor().id());
        TransactionEngine::rejectSystemManagedAccounts(spec.sourceAccountId, spec.destinationAccountId);
        const auto hdr = c.request.headers.find("idempotency-key");
        if (spec.idempotencyKey.empty() && hdr != c.request.headers.end()) spec.idempotencyKey = hdr->second;
        auto res = P.engine().submit(spec, c.actor().id());
        Value o = txnJson(*res.txn);
        o.set("replayed", Value(res.replayed));
        return ok(o, res.replayed ? 200 : 201);
    });
    R.addProtected("GET", "/transactions/:id", Permission::ViewTransactions, [&P](Ctx& c) {
        const auto d = P.engine().detail(c.param("id"));
        const std::int64_t now = P.clock().nowMillis();
        Value o = txnJson(*d.txn);
        Value approvals = Value::array();
        for (const auto& a : d.approvals) approvals.pushBack(approvalJson(a, d.txn.get(), now));
        o.set("approvals", std::move(approvals));
        o.set("validApprovals", Value(d.validApprovals));
        Value lines = Value::array();
        for (const auto& l : d.journal) lines.pushBack(lineJson(l));
        o.set("journal", std::move(lines));
        Value events = Value::array();
        for (const auto& e : d.events) events.pushBack(eventJson(e));
        o.set("events", std::move(events));
        Value comps = Value::array();
        for (const auto& t : d.compensations) comps.pushBack(txnJson(*t));
        o.set("compensations", std::move(comps));
        Value disputes = Value::array();
        const TransactionStore txnStore(P.store(), P.factory());
        for (const auto& ds : d.disputes) disputes.pushBack(disputeJson(ds, txnStore));
        o.set("disputes", std::move(disputes));
        Value next = Value::array();
        for (auto s : d.nextStates) next.pushBack(Value(toString(s)));
        o.set("nextStates", std::move(next));
        o.set("canonicalJson", Value(d.txn->canonicalJson()));
        return ok(o);
    });
    R.addProtected("POST", "/transactions/:id/execute", Permission::ExecuteTransaction, [&P](Ctx& c) {
        return ok(txnJson(*P.engine().execute(c.param("id"), c.actor().id())));
    });
    auto decide = [&P](Ctx& c, ApprovalDecision d) {
        const std::string token = c.token;
        auto signer = [&P, token](const std::string& msg, std::string& pub) { return P.auth().sign(token, msg, pub); };
        return ok(txnJson(*P.engine().decide(c.param("id"), c.actor(), d, bodyStr(c, "reason"), signer)));
    };
    R.addProtected("POST", "/transactions/:id/approve", Permission::ApproveTransaction,
                   [decide](Ctx& c) { return decide(c, ApprovalDecision::Approve); });
    R.addProtected("POST", "/transactions/:id/reject", Permission::ApproveTransaction,
                   [decide](Ctx& c) { return decide(c, ApprovalDecision::Reject); });
    R.addProtected("POST", "/transactions/:id/amend", Permission::CreateTransaction, [&P](Ctx& c) {
        auto txn = TransactionStore(P.store(), P.factory()).find(c.param("id"));
        if (!txn) throw NotFoundException("Transaction not found.");
        std::optional<Money> amount;
        if (!bodyStr(c, "amount").empty()) amount = Money::parse(bodyStr(c, "amount"), txn->amount().currency());
        std::optional<std::string> memo;
        if (c.body.has("memo")) memo = bodyStr(c, "memo");
        return ok(txnJson(*P.engine().amend(c.param("id"), c.actor().id(), amount, memo)));
    });
    R.addAuthenticated("POST", "/transactions/:id/cancel", [&P](Ctx& c) {
        return ok(txnJson(*P.engine().cancel(c.param("id"), c.actor(), bodyStr(c, "reason"))));
    });
    R.addProtected("POST", "/transactions/:id/refund", Permission::CreateTransaction, [&P](Ctx& c) {
        auto orig = TransactionStore(P.store(), P.factory()).find(c.param("id"));
        if (!orig) throw NotFoundException("Transaction not found.");
        TransactionSpec s;
        s.kind = "refund";
        s.amount = Money::parse(requireStr(c, "amount"), orig->amount().currency());
        s.originalTransactionId = orig->id();
        s.memo = bodyStr(c, "memo");
        s.category = "refund";
        s.idempotencyKey = bodyStr(c, "idempotencyKey");
        return ok(txnJson(*P.engine().submit(s, c.actor().id()).txn), 201);
    });
    R.addProtected("POST", "/transactions/:id/reverse", Permission::CreateTransaction, [&P](Ctx& c) {
        TransactionSpec s;
        s.kind = "reversal";
        s.originalTransactionId = c.param("id");
        s.memo = bodyStr(c, "memo");
        s.category = "reversal";
        s.idempotencyKey = bodyStr(c, "idempotencyKey");
        return ok(txnJson(*P.engine().submit(s, c.actor().id()).txn), 201);
    });
    R.addProtected("POST", "/transactions/:id/dispute", Permission::ManageDisputes, [&P](Ctx& c) {
        return ok(docJson(P.engine().openDispute(c.param("id"), c.actor().id(), requireStr(c, "reason"))), 201);
    });

    // ------------------------------------------------- approvals & disputes
    R.addProtected("GET", "/approvals/pending", Permission::ViewTransactions, [&P](Ctx& c) {
        const std::int64_t now = P.clock().nowMillis();
        Value arr = Value::array();
        for (const auto& t : P.engine().pendingApprovals(200)) {
            Value o = txnJson(*t);
            const auto approvals = ApprovalRepository(P.store()).forTransaction(t->id());
            o.set("validApprovals", Value(P.engine().validApprovalCount(*t, approvals, now)));
            bool decidedByMe = false;
            Value list = Value::array();
            for (const auto& a : approvals) {
                if (a.approverId == c.actor().id() && a.transactionVersion == t->version()) decidedByMe = true;
                list.pushBack(approvalJson(a, t.get(), now));
            }
            o.set("approvals", std::move(list));
            o.set("decidedByMe", Value(decidedByMe));
            o.set("canDecide", Value(c.actor().can(Permission::ApproveTransaction) && !decidedByMe &&
                                     t->createdBy() != c.actor().id()));
            o.set("ageMs", Value(now - t->createdAtMs()));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("GET", "/approvals/history", Permission::ViewTransactions, [&P](Ctx& c) {
        const std::int64_t now = P.clock().nowMillis();
        return ok(pageJson(ApprovalRepository(P.store()).recent(pageOf(c)),
                           [now](const ApprovalRecord& a) { return approvalJson(a, nullptr, now); }));
    });
    R.addAuthenticated("GET", "/policy", [&P](Ctx&) {
        const ApprovalPolicy pol = P.engine().policy();
        Value o = Value::object();
        Value rules = Value::array();
        for (const auto& r : pol.rules()) {
            Value v = Value::object();
            v.set("currency", Value(currencyCode(r.currency)));
            v.set("minAmount", moneyJson(Money::fromMinor(r.minAmountMinor, r.currency)));
            v.set("requiredApprovals", Value(r.requiredApprovals));
            rules.pushBack(std::move(v));
        }
        o.set("rules", std::move(rules));
        o.set("approvalValidityHours", Value(pol.approvalValidityMs() / kMillisPerHour));
        o.set("pendingExpiryHours", Value(pol.pendingExpiryMs() / kMillisPerHour));
        return ok(o);
    });
    R.addProtected("PUT", "/policy", Permission::ManagePolicy, [&P](Ctx& c) {
        ApprovalPolicy pol = P.engine().policy();
        std::vector<ApprovalRule> rules;
        const Value* rs = c.body.find("rules");
        if (!rs || !rs->isArray()) throw ValidationException("Field 'rules' must be an array.");
        for (std::size_t i = 0; i < rs->size(); ++i) {
            const Value& r = rs->at(i);
            const Currency cur = currencyParam(r.getOptionalString("currency"));
            const Value* n = r.find("requiredApprovals");
            rules.push_back({cur, Money::parse(r.getOptionalString("minAmount"), cur).minorUnits(),
                             static_cast<int>(n ? n->asInt() : 0)});
        }
        pol.setRules(std::move(rules));
        const Value* v = c.body.find("approvalValidityHours");
        const Value* e = c.body.find("pendingExpiryHours");
        pol.setDurations(v ? v->asInt() * kMillisPerHour : pol.approvalValidityMs(),
                         e ? e->asInt() * kMillisPerHour : pol.pendingExpiryMs());
        P.engine().updatePolicy(pol, c.actor().id());
        return ok(Value(true));
    });
    R.addProtected("GET", "/disputes", Permission::ViewTransactions, [&P](Ctx& c) {
        const TransactionStore txnStore(P.store(), P.factory());
        return ok(pageJson(P.engine().disputes(pageOf(c), c.query("status")),
                           [&txnStore](const Dispute& d) { return disputeJson(d, txnStore); }));
    });
    R.addProtected("POST", "/disputes/:id/resolve", Permission::ManageDisputes, [&P](Ctx& c) {
        const Value* up = c.body.find("upheld");
        if (!up) throw ValidationException("Field 'upheld' is required.");
        const Dispute d = P.engine().resolveDispute(c.param("id"), c.actor().id(), up->asBool(), requireStr(c, "resolution"));
        return ok(disputeJson(d, TransactionStore(P.store(), P.factory())));
    });

    // -------------------------------------------------------------- integrity
    R.addProtected("GET", "/integrity/strategies", Permission::VerifyIntegrity, [&P](Ctx&) {
        Value arr = Value::array();
        for (const auto& [n, d] : P.integrity().strategies()) {
            Value o = Value::object();
            o.set("name", Value(n));
            o.set("description", Value(d));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("POST", "/integrity/verify", Permission::VerifyIntegrity, [&P](Ctx& c) {
        const std::string s = bodyStr(c, "strategy").empty() ? "full" : bodyStr(c, "strategy");
        return ok(docJson(P.integrity().run(s, c.actor().username())));
    });
    R.addProtected("GET", "/integrity/runs", Permission::VerifyIntegrity, [&P](Ctx& c) {
        return ok(pageJson(P.integrity().history(pageOf(c)), [](const VerificationRun& r) { return docJson(r); }));
    });
    R.addProtected("GET", "/integrity/runs/:id", Permission::VerifyIntegrity, [&P](Ctx& c) {
        const auto r = P.integrity().get(c.param("id"));
        if (!r) throw NotFoundException("Verification run not found.");
        return ok(docJson(*r));
    });
    R.addProtected("GET", "/integrity/chain", Permission::VerifyIntegrity, [&P](Ctx& c) {
        ChainRepository chain(P.store());
        const auto head = chain.head();
        const std::int64_t headSeq = head ? head->seq : 0;
        const std::int64_t limit = std::clamp<std::int64_t>(c.queryInt("limit", 30), 1, 200);
        const std::int64_t to = std::min(headSeq, c.queryInt("to", headSeq));
        const std::int64_t from = std::max<std::int64_t>(1, to - limit + 1);
        Value o = Value::object();
        Value arr = Value::array();
        for (const auto& e : chain.range(from, to)) arr.pushBack(eventJson(e));
        o.set("events", std::move(arr));
        o.set("headSeq", Value(headSeq));
        const auto cp = CheckpointRepository(P.store()).latest();
        o.set("latestCheckpoint", cp ? checkpointJson(*cp) : Value());
        return ok(o);
    });
    R.addProtected("GET", "/integrity/checkpoints", Permission::VerifyIntegrity, [&P](Ctx&) {
        Value arr = Value::array();
        for (const auto& cp : CheckpointRepository(P.store()).recent(50)) arr.pushBack(checkpointJson(cp));
        return ok(arr);
    });
    R.addProtected("POST", "/integrity/checkpoints", Permission::VerifyIntegrity, [&P](Ctx&) {
        Value arr = Value::array();
        for (const auto& cp : P.witnesses().checkpointNow(P.clock().nowMillis())) arr.pushBack(checkpointJson(cp));
        return ok(arr, 201);
    });
    R.addProtected("GET", "/integrity/witnesses", Permission::VerifyIntegrity, [&P](Ctx&) {
        Value arr = Value::array();
        const auto cmps = P.witnesses().compareAll();
        for (std::size_t i = 0; i < cmps.size(); ++i) {
            Value o = witnessComparisonJson(cmps[i]);
            const auto& w = P.witnesses().witnesses()[i];
            o.set("publicKey", Value(w->publicKeyHex()));
            o.set("keyId", Value(crypto::Ed25519KeyPair::keyIdFor(w->publicKeyHex())));
            Value hist = Value::array();
            for (const auto& cp : w->history()) hist.pushBack(checkpointJson(cp));
            o.set("history", std::move(hist));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("GET", "/integrity/reconciliation", Permission::VerifyIntegrity, [&P](Ctx&) {
        return ok(reconciliationJson(P.reconciliation().reconcile(P.clock().nowMillis())));
    });

    // -------------------------------------------------------------- forensics
    R.addProtected("GET", "/forensics/attacks", Permission::RunForensics, [](Ctx&) {
        Value arr = Value::array();
        for (const auto& a : ForensicLab::catalog()) {
            Value o = Value::object();
            o.set("id", Value(a.id));
            o.set("title", Value(a.title));
            o.set("description", Value(a.description));
            o.set("expectedDetection", Value(a.expectedDetection));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("POST", "/forensics/simulate", Permission::RunForensics, [&P](Ctx& c) {
        return ok(docJson(P.forensics().simulate(requireStr(c, "attack"), c.actor().username())), 201);
    });
    R.addProtected("POST", "/forensics/investigate", Permission::RunForensics, [&P](Ctx& c) {
        const auto inc = P.forensics().investigateLive(c.actor().username());
        Value o = Value::object();
        o.set("clean", Value(!inc.has_value()));
        o.set("incident", inc ? docJson(*inc) : Value());
        return ok(o);
    });
    R.addProtected("GET", "/forensics/incidents", Permission::RunForensics, [&P](Ctx& c) {
        return ok(pageJson(P.forensics().incidents(pageOf(c), c.query("status"), c.query("scope")),
                           [](const Incident& i) { return docJson(i); }));
    });
    R.addProtected("GET", "/forensics/incidents/:id", Permission::RunForensics, [&P](Ctx& c) {
        const auto inc = P.forensics().incident(c.param("id"));
        if (!inc) throw NotFoundException("Incident not found.");
        return ok(docJson(*inc));
    });
    R.addProtected("GET", "/forensics/incidents/:id/report", Permission::RunForensics, [&P](Ctx& c) {
        HttpResponse r;
        r.status = 200;
        r.contentType = "text/markdown; charset=utf-8";
        r.body = P.forensics().markdownReport(c.param("id"));
        return r;
    });
    R.addProtected("POST", "/forensics/incidents/:id/close", Permission::RunForensics, [&P](Ctx& c) {
        return ok(docJson(P.forensics().close(c.param("id"), c.actor().username(), requireStr(c, "note"))));
    });

    // --------------------------------------------------------------- evidence
    R.addProtected("GET", "/evidence/anchors", Permission::ExportEvidence, [&P](Ctx&) {
        const auto a = P.evidence().defaultAnchors();
        Value o = Value::object();
        Value w = Value::array();
        for (const auto& k : a.witnessKeys) w.pushBack(Value(k));
        Value org = Value::array();
        for (const auto& k : a.organizationKeys) org.pushBack(Value(k));
        o.set("witnessKeys", std::move(w));
        o.set("organizationKeys", std::move(org));
        return ok(o);
    });
    R.addProtected("GET", "/evidence/:txnId", Permission::ExportEvidence, [&P](Ctx& c) {
        HttpResponse r;
        r.status = 200;
        r.body = P.evidence().exportPackage(c.param("txnId"), c.actor().username());
        return r;
    });
    R.addAuthenticated("POST", "/evidence/verify", [&P](Ctx& c) {
        const Value* pkg = c.body.find("package");
        if (!pkg) throw ValidationException("Field 'package' is required.");
        const std::string pkgJson = pkg->isString() ? pkg->asString() : pkg->serialize();
        EvidenceTrustAnchors anchors;
        const std::string mode = bodyStr(c, "anchors");
        if (mode.empty() || mode == "deployment") anchors = P.evidence().defaultAnchors();
        auto addKeys = [&](const char* key, std::set<std::string>& out) {
            if (const Value* ks = c.body.find(key); ks && ks->isArray()) {
                for (std::size_t i = 0; i < ks->size(); ++i) out.insert(ks->at(i).asString());
            }
        };
        addKeys("witnessKeys", anchors.witnessKeys);
        addKeys("organizationKeys", anchors.organizationKeys);
        const EvidenceReport rep = EvidenceVerifier::verify(pkgJson, anchors);
        Value o = tetl::json::parse(rep.toJson());
        o.set("text", Value(rep.toText()));
        return ok(o);
    });

    // ------------------------------------------------------------------- sync
    R.addProtected("GET", "/sync/devices", Permission::ManageDevices, [&P](Ctx&) {
        Value arr = Value::array();
        for (const auto& d : P.sync().devices()) {
            Value o = docJson(d);
            const auto m = P.sync().node(d.id).manifest();
            o.set("localHeadSeq", Value(m.headSeq));
            o.set("unsynced", Value(m.unacknowledged));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("POST", "/sync/devices", Permission::ManageDevices, [&P](Ctx& c) {
        return ok(docJson(P.sync().provisionDevice(requireStr(c, "name"), c.actor().id())), 201);
    });
    R.addProtected("GET", "/sync/devices/:id", Permission::ManageDevices, [&P](Ctx& c) {
        const std::string id = c.param("id");
        auto& node = P.sync().node(id);
        Value o = Value::object();
        for (const auto& d : P.sync().devices()) if (d.id == id) o = docJson(d);
        Value local = Value::array();
        for (const auto& e : node.all()) local.pushBack(offlineEventJson(e));
        o.set("localLog", std::move(local));
        Value envs = Value::array();
        for (const auto& e : P.sync().envelopes(id)) {
            Value ev = docJson(e);
            ev.set("deviceRemainingMinor", Value(node.envelopeRemaining(e.id)));
            envs.pushBack(std::move(ev));
        }
        o.set("envelopes", std::move(envs));
        Value server = Value::array();
        for (auto& e : P.sync().serverEvents(id)) server.pushBack(std::move(e));
        o.set("serverEvents", std::move(server));
        o.set("sessions", pageJson(P.sync().sessions(PageRequest{1, 20}, id), [](const SyncSession& s) { return docJson(s); }));
        o.set("baseServerSeq", Value(node.baseServerSeq()));
        return ok(o);
    });
    R.addProtected("POST", "/sync/devices/:id/online", Permission::ManageDevices, [&P](Ctx& c) {
        const Value* v = c.body.find("online");
        if (!v) throw ValidationException("Field 'online' is required.");
        return ok(docJson(P.sync().setOnline(c.param("id"), v->asBool(), c.actor().id())));
    });
    R.addProtected("POST", "/sync/devices/:id/reinstate", Permission::ResolveConflicts, [&P](Ctx& c) {
        return ok(docJson(P.sync().reinstate(c.param("id"), c.actor().id())));
    });
    R.addProtected("POST", "/sync/devices/:id/offline-transactions", Permission::ManageDevices, [&P](Ctx& c) {
        const Currency cur = currencyParam(bodyStr(c, "currency"));
        DeviceNode::Spend s{bodyStr(c, "kind").empty() ? "transfer" : bodyStr(c, "kind"),
                            Money::parse(requireStr(c, "amount"), cur), requireStr(c, "sourceAccountId"),
                            bodyStr(c, "destinationAccountId"), c.actor().id(), bodyStr(c, "idempotencyKey")};
        return ok(offlineEventJson(P.sync().recordOffline(c.param("id"), s)), 201);
    });
    R.addProtected("POST", "/sync/devices/:id/sync", Permission::ManageDevices, [&P](Ctx& c) {
        SyncService::SyncOptions opts;
        if (const Value* n = c.body.find("interruptAfter"); n && n->isNumber()) {
            opts.interruptAfter = static_cast<std::size_t>(std::max<std::int64_t>(0, n->asInt()));
        }
        if (const Value* d = c.body.find("dropReceipt")) opts.dropReceipt = d->asBool();
        return ok(docJson(P.sync().synchronize(c.param("id"), c.actor().id(), opts)));
    });
    R.addProtected("POST", "/sync/devices/:id/envelopes", Permission::ManageDevices, [&P](Ctx& c) {
        const Currency cur = currencyParam(bodyStr(c, "currency"));
        const Value* h = c.body.find("validityHours");
        return ok(docJson(P.sync().allocateEnvelope(c.param("id"), requireStr(c, "accountId"),
                                                    Money::parse(requireStr(c, "amount"), cur), c.actor().id(),
                                                    (h ? h->asInt() : 24) * kMillisPerHour)),
                  201);
    });
    R.addProtected("POST", "/sync/devices/:id/equivocate", Permission::RunForensics, [&P](Ctx& c) {
        // This writes a forged (validly signed) event into a device log of THIS
        // platform. Attack simulations must never touch real records, so it is
        // refused unless the operator explicitly started a disposable instance
        // with TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1 (or this is a sandbox).
        if (!P.config().sandbox && !P.config().allowDeviceAttackSimulation) {
            throw ConflictException(
                "Cloned-device simulation is disabled on this server because it writes to live device logs. "
                "Use it only on a disposable demo data directory started with TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1.");
        }
        const Currency cur = currencyParam(bodyStr(c, "currency"));
        const Value* seq = c.body.find("deviceSeq");
        DeviceNode::Spend s{"transfer", Money::parse(requireStr(c, "amount"), cur), requireStr(c, "sourceAccountId"),
                            requireStr(c, "destinationAccountId"), c.actor().id(), ""};
        return ok(offlineEventJson(P.sync().node(c.param("id")).forgeEquivocation(seq ? seq->asInt() : 1, s,
                                                                                    P.clock().nowMillis())),
                  201);
    });
    R.addProtected("POST", "/sync/envelopes/:id/release", Permission::ManageDevices, [&P](Ctx& c) {
        return ok(docJson(P.sync().releaseEnvelope(c.param("id"), c.actor().id())));
    });
    // Listed by those who run devices (operators) AND by those who decide
    // conflicts (approvers): an approver must be able to see what they resolve.
    R.addAuthenticated("GET", "/sync/conflicts", [&P](Ctx& c) {
        if (!c.actor().can(Permission::ManageDevices) && !c.actor().can(Permission::ResolveConflicts)) {
            throw AuthorizationException("Your role does not permit 'manage_devices' or 'resolve_conflicts'.");
        }
        return ok(pageJson(P.sync().conflicts(pageOf(c), c.query("status")), [](const SyncConflict& s) { return docJson(s); }));
    });
    R.addProtected("POST", "/sync/conflicts/:id/resolve", Permission::ResolveConflicts, [&P](Ctx& c) {
        std::map<std::string, bool> decisions;
        if (const Value* d = c.body.find("decisions"); d && d->isObject()) {
            for (const auto& [eventId, v] : d->members()) {
                const std::string choice = v.asString();
                if (choice != "accept" && choice != "reject") throw ValidationException("Decisions must be accept or reject.");
                decisions[eventId] = choice == "accept";
            }
        }
        return ok(docJson(P.sync().resolveConflict(c.param("id"), decisions, requireStr(c, "note"), c.actor().id())));
    });

    // -------------------------------------------------------------- analytics
    R.addProtected("GET", "/analytics/summary", Permission::ViewAnalytics, [&P](Ctx&) {
        Value o = Value::object();
        auto mapJson = [](const std::map<std::string, std::int64_t>& m) {
            Value v = Value::object();
            for (const auto& [k, n] : m) v.set(k, Value(n));
            return v;
        };
        o.set("byKind", mapJson(P.analytics().countByKind()));
        o.set("byState", mapJson(P.analytics().countByState()));
        o.set("failureReasons", mapJson(P.analytics().failureReasons()));
        const auto d = P.analytics().approvalDelays();
        Value delays = Value::object();
        delays.set("decided", Value(d.decided));
        delays.set("pending", Value(d.pending));
        delays.set("averageMs", Value(d.averageMs));
        delays.set("p50Ms", Value(d.p50Ms));
        delays.set("p90Ms", Value(d.p90Ms));
        delays.set("maxMs", Value(d.maxMs));
        delays.set("oldestPendingMs", Value(d.oldestPendingMs));
        o.set("approvalDelays", std::move(delays));
        Value top = Value::array();
        for (const auto& a : P.analytics().topAccountsByVolume(8)) {
            Value t = Value::object();
            t.set("accountId", Value(a.accountId));
            t.set("currency", Value(a.currency));
            t.set("volumeMinor", Value(a.volumeMinor));
            top.pushBack(std::move(t));
        }
        o.set("topAccounts", std::move(top));
        return ok(o);
    });
    R.addProtected("GET", "/analytics/daily", Permission::ViewAnalytics, [&P](Ctx& c) {
        Value arr = Value::array();
        for (const auto& d : P.analytics().daily(static_cast<int>(c.queryInt("days", 30)))) {
            Value o = Value::object();
            o.set("day", Value(d.day));
            o.set("completed", Value(d.completed));
            o.set("failed", Value(d.failed));
            Value vol = Value::object();
            for (const auto& [cur, v] : d.volumeMinor) vol.set(cur, Value(v));
            o.set("volumeMinor", std::move(vol));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("GET", "/analytics/anomalies", Permission::ViewAnalytics, [&P](Ctx&) {
        Value arr = Value::array();
        for (const auto& f : P.analytics().anomalies()) arr.pushBack(anomalyJson(f));
        return ok(arr);
    });

    // ------------------------------------------------- audit, notifications, ops
    R.addProtected("GET", "/audit", Permission::ViewAudit, [&P](Ctx& c) {
        return ok(pageJson(AuditLogRepository(P.store()).list(pageOf(c), c.query("subject")), [](const AuditEntry& a) {
            Value e = Value::object();
            e.set("id", Value(a.id));
            e.set("at", iso(a.atMs));
            e.set("actor", Value(a.actor));
            e.set("category", Value(a.category));
            e.set("message", Value(a.message));
            e.set("subjectId", Value(a.subjectId));
            e.set("chainSeq", Value(a.chainSeq));
            return e;
        }));
    });
    R.addAuthenticated("GET", "/notifications", [&P](Ctx& c) {
        // Newest first, at most 25 per role. A notice that asks for action
        // ("needs approval", "ready to execute") is shown only while its
        // transaction is still in that state.
        Value arr = Value::array();
        DocumentRepository<Notification> repo(P.store());
        TransactionStore txns(P.store(), P.factory());
        for (Role r : c.actor().roles()) {
            std::size_t shown = 0;
            for (const auto& n : repo.list(PageRequest{1, 100}, "", toString(r)).items) {
                if (shown == 25) break;
                if (!n.actionableWhile.empty()) {
                    const auto t = txns.find(n.subjectId);
                    if (!t || toString(t->state()) != n.actionableWhile) continue;
                }
                arr.pushBack(docJson(n));
                ++shown;
            }
        }
        return ok(arr);
    });
    R.addProtected("GET", "/backups", Permission::ManageUsers, [&P](Ctx&) {
        Value arr = Value::array();
        for (const auto& b : P.backups().listBackups()) {
            Value o = Value::object();
            o.set("path", Value(b.path));
            o.set("createdAt", iso(b.createdAtMs));
            o.set("chainHeadSeq", Value(b.chainHeadSeq));
            o.set("plaintextSha256", Value(b.plaintextSha256));
            o.set("bytes", Value(b.bytes));
            arr.pushBack(std::move(o));
        }
        return ok(arr);
    });
    R.addProtected("POST", "/backups", Permission::ManageUsers, [&P](Ctx&) {
        const auto b = P.backups().createBackup();
        Value o = Value::object();
        o.set("path", Value(b.path));
        o.set("chainHeadSeq", Value(b.chainHeadSeq));
        o.set("bytes", Value(b.bytes));
        return ok(o, 201);
    });
    R.addProtected("POST", "/imports", Permission::CreateTransaction, [&P](Ctx& c) {
        const auto rep = P.backups().importCsv(requireStr(c, "csv"), c.actor().id(),
                                               bodyStr(c, "mode").empty() ? "all_or_nothing" : bodyStr(c, "mode"));
        Value o = Value::object();
        o.set("mode", Value(rep.mode));
        o.set("rows", Value(static_cast<std::int64_t>(rep.rows)));
        o.set("imported", Value(static_cast<std::int64_t>(rep.imported)));
        o.set("rejected", Value(static_cast<std::int64_t>(rep.rejected)));
        o.set("committed", Value(rep.committed));
        Value rows = Value::array();
        for (const auto& r : rep.results) {
            Value x = Value::object();
            x.set("line", Value(static_cast<std::int64_t>(r.line)));
            x.set("ok", Value(r.ok));
            x.set("message", Value(r.message));
            x.set("transactionId", Value(r.transactionId));
            x.set("state", Value(r.state));
            rows.pushBack(std::move(x));
        }
        o.set("results", std::move(rows));
        return ok(o);
    });
    R.addProtected("POST", "/reports/audit", Permission::ViewAudit, [&P](Ctx& c) {
        Value o = Value::object();
        o.set("path", Value(P.backups().writeAuditReport(c.actor().username())));
        return ok(o, 201);
    });
}

} // namespace tlx

// TETL — api/ApiRoutes.cpp
#include "api/ApiRoutes.h"
#include "api/ServerContext.h"

#include "repositories/TransactionRepository.h"
#include "util/Json.h"
#include "util/Time.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <sstream>
#include <stdexcept>

#include "services/EncryptionManager.h"
#include "services/HashManager.h"
#include "services/TransactionService.h"

namespace tetl {

ServerContext::ServerContext(Database&& database, const EncryptionManager& cryptoRef,
                             const std::string& dataDir, std::string openingBalance)
    : db(std::move(database)),
      crypto(cryptoRef),
      txns(db),
      audit(db),
      transactions(db, crypto, hasher),
      integrity(db, txns, hasher, crypto, dataDir),
      analytics(db, txns, audit),
      openingBalancePaise(std::move(openingBalance)) {
    TransactionRepository::initializeSchema(db);
    AuditRepository::initializeSchema(db);
}

namespace {

using json::Value;

Value okBody(Value data) {
    Value v = Value::object();
    v.set("ok", Value(true));
    v.set("data", std::move(data));
    return v;
}

std::string serializeOk(Value data) {
    return okBody(std::move(data)).serialize();
}

// - - - - - helpers converting service structs to JSON - - - - - - - - - - -
Value txnViewToJson(const TransactionView& v) {
    Value o = Value::object();
    o.set("seq", Value(v.seq));
    o.set("txnId", Value(v.txnId));
    o.set("type", Value(v.type));
    o.set("amountPaise", Value(v.amountPaise));
    o.set("customerName", Value(v.customerName));
    o.set("description", Value(v.description));
    o.set("createdAt", Value(v.createdAtIso));
    o.set("integrity", Value([&] {
        if (v.decryptionFailed) return std::string("verification_failed");
        return std::string("unverified");   // status only changes after verify
    }()));
    return o;
}

Value summaryToJson(const TransactionService::Summary& s) {
    Value o = Value::object();
    o.set("totalRecords", Value(s.totalRecords));
    o.set("validRecords", Value(s.validRecords));
    o.set("failedRecords", Value(s.failedRecords + s.malformedRecords));
    o.set("totalCreditsPaise", Value(s.totalCreditsPaise));
    o.set("totalDebitsPaise", Value(s.totalDebitsPaise));
    o.set("netFlowPaise", Value(s.netFlowPaise));
    o.set("openingBalancePaise", Value(s.openingBalancePaise));
    o.set("balancePaise", Value(s.balancePaise));
    o.set("verificationStatus", Value(s.verificationStatus));
    o.set("largestTxnId", Value(s.largestTxnId));
    o.set("largestPaise", Value(s.largestPaise));
    return o;
}

Value findingToJson(const IntegrityFinding& f) {
    Value o = Value::object();
    o.set("category", Value(f.category));
    o.set("seq", Value(f.seq));
    o.set("txnId", Value(f.txnId));
    o.set("detail", Value(f.detailHuman));
    o.set("storedHash", Value(f.storedHash));
    o.set("calculatedHash", Value(f.calculatedHash));
    return o;
}

Value reportToJson(const IntegrityReport& r, bool withFindings) {
    Value o = Value::object();
    o.set("id", Value(r.id));
    o.set("startedAt", Value(r.startedAtIso));
    o.set("completedAt", Value(r.completedAtIso));
    o.set("status", Value(r.status));
    o.set("recordsChecked", Value(r.recordsChecked));
    o.set("validRecords", Value(r.validRecords));
    o.set("failedRecords", Value(r.failedRecords));
    o.set("malformedRecords", Value(r.malformedRecords));
    o.set("brokenLinks", Value(r.brokenLinks));
    o.set("chainEndSeq", Value(r.chainEndSeq));
    o.set("chainEndHash", Value(r.chainEndHash));
    o.set("checkpointStatus", Value(r.checkpointStatus));
    o.set("durationMs", Value(r.durationMs));
    if (withFindings) {
        Value arr = Value::array();
        for (const IntegrityFinding& f : r.findings) {
            arr.pushBack(findingToJson(f));
        }
        o.set("findings", std::move(arr));
    }
    return o;
}

Value alertToJson(const Alert& a) {
    Value o = Value::object();
    o.set("id", Value(a.id));
    o.set("category", Value(a.category));
    o.set("txnId", Value(a.txnId));
    o.set("seq", Value(a.seq));
    o.set("message", Value(a.message));
    o.set("firstSeen", Value(a.firstSeenIso));
    o.set("lastSeen", Value(a.lastSeenIso));
    o.set("status", Value(a.status));
    o.set("resolvedAt", Value(a.resolvedAtIso));
    o.set("resolutionNote", Value(a.resolutionNote));
    o.set("timesSeen", Value(a.timesSeen));
    return o;
}

bool parsePaging(const HttpRequest& req, TransactionService::ListQuery& q,
                 HttpResponse& err) {
    auto getParamInt = [&](const char* name, std::int64_t& out) -> bool {
        auto it = req.params.find(name);
        if (it == req.params.end() || it->second.empty()) return true;
        try {
            std::size_t used = 0;
            const std::int64_t v = std::stoll(it->second, &used);
            if (used != it->second.size()) {
                err = HttpServer::errorResponse(400, std::string(name) + " must be an integer.");
                return false;
            }
            out = v;
        } catch (const std::exception&) {
            err = HttpServer::errorResponse(400, std::string(name) + " must be an integer.");
            return false;
        }
        return true;
    };

    auto itSearch = req.params.find("search");
    if (itSearch != req.params.end()) q.contains = itSearch->second;
    auto itType = req.params.find("type");
    if (itType != req.params.end()) q.typeFilter = itType->second;
    auto itFrom = req.params.find("from");
    if (itFrom != req.params.end()) q.fromDateIso = itFrom->second;
    auto itTo = req.params.find("to");
    if (itTo != req.params.end()) q.toDateIso = itTo->second;
    auto itSort = req.params.find("sort");
    if (itSort != req.params.end()) {
        const std::string& sort = itSort->second;
        if (sort != "date" && sort != "amount" && sort != "id") {
            err = HttpServer::errorResponse(400, "sort must be one of: date, amount, id");
            return false;
        }
        q.sortBy = sort;
    }
    auto itOrder = req.params.find("order");
    if (itOrder != req.params.end()) {
        if (itOrder->second == "asc") q.descending = false;
        else if (itOrder->second == "desc") q.descending = true;
        else {
            err = HttpServer::errorResponse(400, "order must be asc or desc");
            return false;
        }
    }
    // date format guard
    auto validDate = [](const std::string& d) { return d.empty() || isValidDateIso(d); };
    if (!validDate(q.fromDateIso) || !validDate(q.toDateIso)) {
        err = HttpServer::errorResponse(400, "from/to must be YYYY-MM-DD");
        return false;
    }
    if (q.typeFilter != "" && q.typeFilter != "credit" && q.typeFilter != "debit") {
        err = HttpServer::errorResponse(400, "type must be credit or debit");
        return false;
    }
    return getParamInt("page", q.page) && getParamInt("pageSize", q.pageSize);
}

bool parseRange(const HttpRequest& req, AnalyticsService::RangeQuery& q,
                HttpResponse& err) {
    auto itFrom = req.params.find("from");
    if (itFrom != req.params.end()) q.fromDateIso = itFrom->second;
    auto itTo = req.params.find("to");
    if (itTo != req.params.end()) q.toDateIso = itTo->second;
    auto itType = req.params.find("type");
    if (itType != req.params.end() && !itType->second.empty()) {
        if (itType->second != "credit" && itType->second != "debit") {
            err = HttpServer::errorResponse(400, "type must be credit or debit");
            return false;
        }
        q.typeFilter = itType->second;
    }
    auto validDate = [](const std::string& d) { return d.empty() || isValidDateIso(d); };
    if (!validDate(q.fromDateIso) || !validDate(q.toDateIso)) {
        err = HttpServer::errorResponse(400, "from/to must be YYYY-MM-DD");
        return false;
    }
    return true;
}

bool validTxnIdParam(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (char c : id) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

} // namespace

HttpResponse ApiRoutes::dispatch(const HttpRequest& req) {
    // HTTP workers share one SQLite connection. Keep complete service operations
    // together so concurrent inserts cannot choose the same chain predecessor or
    // interfere with another request's SQLite transaction/last-inserted row ID.
    const std::lock_guard<std::mutex> lock(m_ctx.requestMutex);
    try {
        return handle(req);
    } catch (const std::invalid_argument& e) {
        return HttpServer::errorResponse(400, e.what());
    } catch (const sqlite_error& e) {
        return HttpServer::errorResponse(500, std::string("Storage error: ") + e.what());
    } catch (const std::runtime_error& e) {
        // JSON parse errors and similar user-input problems are 400s.
        const std::string msg = e.what();
        if (msg.find("JSON parse error") != std::string::npos) {
            return HttpServer::errorResponse(400, "Malformed JSON request body: " + msg);
        }
        return HttpServer::errorResponse(400, msg);
    } catch (const std::exception& e) {
        return HttpServer::errorResponse(500, std::string("Unexpected server error: ") + e.what());
    }
}

HttpResponse ApiRoutes::handle(const HttpRequest& req) {
    const std::string& p = req.path;

    // health ---------------------------------------------------------------
    if (p == "/api/health" && req.method == "GET") {
        Value o = Value::object();
        o.set("status", Value("ok"));
        o.set("time", Value(timestampIso8601()));
        o.set("transactionCount", Value(m_ctx.txns.count()));
        return HttpServer::jsonResponse(200, okBody(std::move(o)).serialize());
    }

    // settings ---------------------------------------------------------------
    if (p == "/api/settings" && req.method == "GET") {
        Value o = Value::object();
        o.set("openingBalancePaise", Value(static_cast<std::int64_t>(std::stoll(m_ctx.openingBalancePaise.empty() ?
                                                      std::string("0") : m_ctx.openingBalancePaise))));
        o.set("currency", Value("INR"));
        const auto latest = m_ctx.integrity.latestReport();
        o.set("verificationStatus", Value(latest ? latest->status : std::string("never_verified")));
        o.set("encryption", Value("AES-256-GCM (sensitive fields; key from environment)"));
        o.set("hashChain", Value("SHA-256 (unkeyed) over canonical stored records with trusted checkpoints"));
        return HttpServer::jsonResponse(200, okBody(std::move(o)).serialize());
    }

    // transactions -----------------------------------------------------------
    if (p == "/api/transactions") {
        if (req.method == "GET") {
            TransactionService::ListQuery q;
            HttpResponse err;
            if (!parsePaging(req, q, err)) return err;
            const auto res = m_ctx.transactions.list(q);
            Value o = Value::object();
            Value arr = Value::array();
            for (const auto& v : res.rows) arr.pushBack(txnViewToJson(v));
            o.set("transactions", std::move(arr));
            o.set("total", Value(res.total));
            o.set("page", Value(res.page));
            o.set("pageSize", Value(res.pageSize));
            return HttpServer::jsonResponse(200, serializeOk(std::move(o)));
        }
        if (req.method == "POST") {
            json::Value body = json::parse(req.body);   // throws -> 400
            if (!body.isObject()) {
                return HttpServer::errorResponse(400, "Request body must be a JSON object.");
            }
            NewTransactionRequest ntr;
            ntr.txnId = body.getOptionalString("txnId");
            ntr.transactionType = body.getString("type");
            ntr.amountString = body.getString("amount");
            ntr.customerName = body.getString("customerName");
            ntr.description = body.getOptionalString("description");
            const auto created = m_ctx.transactions.create(ntr);
            Value o = txnViewToJson(created);
            return HttpServer::jsonResponse(201, serializeOk(std::move(o)));
        }
        return HttpServer::errorResponse(405, "Method not allowed.");
    }

    if (p == "/api/transactions/summary" && req.method == "GET") {
        auto s = m_ctx.transactions.summary();
        s.openingBalancePaise = std::stoll(m_ctx.openingBalancePaise.empty() ?
                                           std::string("0") : m_ctx.openingBalancePaise);
        s.balancePaise = s.openingBalancePaise + s.netFlowPaise;
        return HttpServer::jsonResponse(200, serializeOk(summaryToJson(s)));
    }

    if (p.rfind("/api/transactions/", 0) == 0 && req.method == "GET") {
        const std::string id = p.substr(std::string("/api/transactions/").size());
        if (!validTxnIdParam(id)) {
            return HttpServer::errorResponse(400, "Invalid transaction id.");
        }
        auto v = m_ctx.transactions.byId(id);
        if (!v) return HttpServer::errorResponse(404, "Transaction not found: " + id);
        return HttpServer::jsonResponse(200, serializeOk(txnViewToJson(*v)));
    }

    // integrity ---------------------------------------------------------------
    if (p == "/api/integrity/verify" && req.method == "POST") {
        const auto report = m_ctx.integrity.runVerification("dashboard");
        return HttpServer::jsonResponse(200, serializeOk(reportToJson(report, true)));
    }
    if (p == "/api/integrity/status" && req.method == "GET") {
        Value o = Value::object();
        const auto latest = m_ctx.integrity.latestReport();
        if (latest) {
            o.set("report", reportToJson(*latest, true));
        } else {
            o.set("report", Value());   // null => never verified
        }
        // current trusted checkpoint info (safe metadata only)
        const auto cmp = m_ctx.integrity.compareCheckpoint();
        Value cp = Value::object();
        cp.set("status", Value(cmp.status));
        cp.set("detail", Value(cmp.detailHuman));
        cp.set("lastSeq", Value(cmp.checkpointLastSeq));
        o.set("checkpoint", std::move(cp));
        o.set("trustedCheckpointFileExists", Value(m_ctx.integrity.trustedCheckpointExists()));
        o.set("openAlerts", Value(m_ctx.audit.openAlertCount()));
        return HttpServer::jsonResponse(200, serializeOk(std::move(o)));
    }
    if (p == "/api/integrity/reports" && req.method == "GET") {
        std::int64_t limit = 20;
        auto it = req.params.find("limit");
        if (it != req.params.end() && !it->second.empty()) {
            limit = std::stoll(it->second);
            limit = std::max<std::int64_t>(1, std::min<std::int64_t>(limit, 100));
        }
        const auto reports = m_ctx.integrity.reportSummaries(limit);
        Value arr = Value::array();
        for (const auto& r : reports) arr.pushBack(reportToJson(r, false));
        return HttpServer::jsonResponse(200, serializeOk(std::move(arr)));
    }
    if (p.rfind("/api/integrity/reports/", 0) == 0 && req.method == "GET") {
        const std::string idStr = p.substr(std::string("/api/integrity/reports/").size());
        try {
            const auto report = m_ctx.integrity.reportById(std::stoll(idStr));
            if (!report) return HttpServer::errorResponse(404, "Report not found.");
            return HttpServer::jsonResponse(200, serializeOk(reportToJson(*report, true)));
        } catch (const std::exception&) {
            return HttpServer::errorResponse(400, "Invalid report id.");
        }
    }

    // alerts -------------------------------------------------------------------
    if (p == "/api/alerts" && req.method == "GET") {
        std::string statusFilter = "";
        auto it = req.params.find("status");
        if (it != req.params.end() && !it->second.empty()) {
            if (it->second != "open" && it->second != "resolved") {
                return HttpServer::errorResponse(400, "status must be open or resolved");
            }
            statusFilter = it->second;
        }
        const auto alerts = m_ctx.audit.alerts(statusFilter, 100);
        Value arr = Value::array();
        for (const auto& a : alerts) arr.pushBack(alertToJson(a));
        Value o = Value::object();
        o.set("alerts", std::move(arr));
        o.set("openCount", Value(m_ctx.audit.openAlertCount()));
        return HttpServer::jsonResponse(200, serializeOk(std::move(o)));
    }
    if (p.rfind("/api/alerts/", 0) == 0 && p.find("/resolve") == std::string::npos &&
        req.method == "GET") {
        // GET /api/alerts/{id}
        const std::string idStr = p.substr(std::string("/api/alerts/").size());
        try {
            const auto alert = m_ctx.audit.alert(std::stoll(idStr));
            if (!alert) return HttpServer::errorResponse(404, "Alert not found.");
            return HttpServer::jsonResponse(200, serializeOk(alertToJson(*alert)));
        } catch (const std::exception&) {
            return HttpServer::errorResponse(400, "Invalid alert id.");
        }
    }
    if (p.rfind("/api/alerts/", 0) == 0 && p.find("/resolve") != std::string::npos &&
        req.method == "POST") {
        // POST /api/alerts/{id}/resolve
        std::size_t slash = p.find('/', std::string("/api/alerts/").size());
        if (slash == std::string::npos || p.substr(slash) != "/resolve") {
            return HttpServer::errorResponse(404, "Unknown endpoint.");
        }
        const std::string idStr = p.substr(std::string("/api/alerts/").size(),
                                           slash - std::string("/api/alerts/").size());
        std::int64_t id = 0;
        try {
            id = std::stoll(idStr);
        } catch (const std::exception&) {
            return HttpServer::errorResponse(400, "Invalid alert id.");
        }
        if (req.body.empty()) {
            return HttpServer::errorResponse(400, "A resolution note is required (JSON {\"note\":\"...\"}).");
        }
        json::Value body = json::parse(req.body);
        const std::string note = body.getOptionalString("note");
        if (note.empty()) {
            return HttpServer::errorResponse(400, "Resolution note is required.");
        }
        const bool done = m_ctx.audit.resolveAlert(id, note, timestampIso8601());
        if (!done) {
            return HttpServer::errorResponse(404, "Alert not found or already resolved.");
        }
        json::Value d = json::Value::object();
        d.set("alert_id", json::Value(id));
        m_ctx.audit.addAuditEvent("alert", "alert resolved explicitly by user", d.serialize());
        Value o = Value::object();
        o.set("resolved", Value(true));
        return HttpServer::jsonResponse(200, serializeOk(std::move(o)));
    }

    // analytics ------------------------------------------------------------------
    if (p == "/api/analytics/overview" && req.method == "GET") {
        AnalyticsService::RangeQuery q;
        HttpResponse err;
        if (!parseRange(req, q, err)) return err;
        const auto o = m_ctx.analytics.overview(q);
        Value out = Value::object();
        out.set("totalCreditsPaise", Value(o.totalCreditsPaise));
        out.set("totalDebitsPaise", Value(o.totalDebitsPaise));
        out.set("netFlowPaise", Value(o.netFlowPaise));
        out.set("count", Value(o.count));
        out.set("averageAmountPaise", Value(o.averageAmountPaise));
        out.set("largestPaise", Value(o.largestPaise));
        out.set("largestTxnId", Value(o.largestTxnId));
        out.set("excludedUnverified", Value(o.excludedUnverified));
        return HttpServer::jsonResponse(200, serializeOk(std::move(out)));
    }
    if (p == "/api/analytics/timeseries" && req.method == "GET") {
        AnalyticsService::RangeQuery q;
        HttpResponse err;
        if (!parseRange(req, q, err)) return err;
        const auto points = m_ctx.analytics.dailyTimeseries(q);
        Value arr = Value::array();
        for (const auto& t : points) {
            Value pt = Value::object();
            pt.set("day", Value(t.dayIso));
            pt.set("creditsPaise", Value(t.creditsPaise));
            pt.set("debitsPaise", Value(t.debitsPaise));
            pt.set("count", Value(t.count));
            arr.pushBack(std::move(pt));
        }
        return HttpServer::jsonResponse(200, serializeOk(std::move(arr)));
    }
    if (p == "/api/analytics/distribution" && req.method == "GET") {
        AnalyticsService::RangeQuery q;
        HttpResponse err;
        if (!parseRange(req, q, err)) return err;
        const auto points = m_ctx.analytics.typeDistribution(q);
        Value arr = Value::array();
        for (const auto& d : points) {
            Value pt = Value::object();
            pt.set("type", Value(d.type));
            pt.set("count", Value(d.count));
            pt.set("amountPaise", Value(d.amountPaise));
            arr.pushBack(std::move(pt));
        }
        return HttpServer::jsonResponse(200, serializeOk(std::move(arr)));
    }

    return HttpServer::errorResponse(404, "Unknown endpoint: " + req.path);
}

} // namespace tetl

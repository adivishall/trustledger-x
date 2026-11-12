// TrustLedger X — services/Records.cpp (DocumentTraits specializations)
#include "tlx/services/Records.h"

#include <sstream>

namespace tlx {

using tetl::json::Value;
using namespace docjson;

std::string SpendingEnvelope::grantMessage() const {
    std::ostringstream ss;
    ss << "TLX-ENVELOPE-v1|" << id << "|" << deviceId << "|" << accountId << "|" << holdAccountId << "|" << currency
       << "|" << amountMinor << "|" << createdAtMs << "|" << expiresAtMs;
    return ss.str();
}

Value toJson(const Finding& f) {
    Value o = Value::object();
    o.set("category", Value(f.category));
    o.set("severity", Value(f.severity));
    o.set("seq", Value(f.seq));
    o.set("eventId", Value(f.eventId));
    o.set("subjectId", Value(f.subjectId));
    o.set("expected", Value(f.expected));
    o.set("actual", Value(f.actual));
    o.set("detail", Value(f.detail));
    return o;
}

Finding findingFromJson(const Value& v) {
    Finding f;
    f.category = str(v, "category");
    f.severity = str(v, "severity");
    f.seq = num(v, "seq");
    f.eventId = str(v, "eventId");
    f.subjectId = str(v, "subjectId");
    f.expected = str(v, "expected");
    f.actual = str(v, "actual");
    f.detail = str(v, "detail");
    return f;
}

namespace {
Value findingsJson(const std::vector<Finding>& fs) {
    Value arr = Value::array();
    for (const auto& f : fs) arr.pushBack(toJson(f));
    return arr;
}
std::vector<Finding> findingsFrom(const Value& v, const char* key) {
    std::vector<Finding> out;
    const Value* arr = v.find(key);
    if (!arr || !arr->isArray()) return out;
    for (std::size_t i = 0; i < arr->size(); ++i) out.push_back(findingFromJson(arr->at(i)));
    return out;
}
} // namespace

// ---------------------------------------------------------------------------
const char* const DocumentTraits<VerificationRun>::kind = "verification";
std::string DocumentTraits<VerificationRun>::id(const VerificationRun& d) { return d.id; }
std::string DocumentTraits<VerificationRun>::status(const VerificationRun& d) { return d.status; }
std::string DocumentTraits<VerificationRun>::subject(const VerificationRun& d) { return d.strategy; }
std::int64_t DocumentTraits<VerificationRun>::createdAt(const VerificationRun& d) { return d.startedAtMs; }
Value DocumentTraits<VerificationRun>::toJson(const VerificationRun& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("strategy", Value(d.strategy));
    o.set("status", Value(d.status));
    o.set("requestedBy", Value(d.requestedBy));
    o.set("startedAtMs", Value(d.startedAtMs));
    o.set("completedAtMs", Value(d.completedAtMs));
    o.set("durationMicros", Value(d.durationMicros));
    o.set("fromSeq", Value(d.fromSeq));
    o.set("toSeq", Value(d.toSeq));
    o.set("eventsChecked", Value(d.eventsChecked));
    o.set("threadsUsed", Value(d.threadsUsed));
    o.set("witnessStatus", Value(d.witnessStatus));
    o.set("rollbackSuspected", Value(d.rollbackSuspected));
    o.set("checkpointTreeSize", Value(d.checkpointTreeSize));
    o.set("findings", findingsJson(d.findings));
    return o;
}
VerificationRun DocumentTraits<VerificationRun>::fromJson(const Value& v) {
    VerificationRun d;
    d.id = str(v, "id");
    d.strategy = str(v, "strategy");
    d.status = str(v, "status");
    d.requestedBy = str(v, "requestedBy");
    d.startedAtMs = num(v, "startedAtMs");
    d.completedAtMs = num(v, "completedAtMs");
    d.durationMicros = num(v, "durationMicros");
    d.fromSeq = num(v, "fromSeq");
    d.toSeq = num(v, "toSeq");
    d.eventsChecked = num(v, "eventsChecked");
    d.threadsUsed = num(v, "threadsUsed");
    d.witnessStatus = str(v, "witnessStatus");
    d.rollbackSuspected = flag(v, "rollbackSuspected");
    d.checkpointTreeSize = num(v, "checkpointTreeSize");
    d.findings = findingsFrom(v, "findings");
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<Incident>::kind = "incident";
std::string DocumentTraits<Incident>::id(const Incident& d) { return d.id; }
std::string DocumentTraits<Incident>::status(const Incident& d) { return d.status; }
std::string DocumentTraits<Incident>::subject(const Incident& d) { return d.sandbox ? "sandbox" : "live"; }
std::int64_t DocumentTraits<Incident>::createdAt(const Incident& d) { return d.detectedAtMs; }
Value DocumentTraits<Incident>::toJson(const Incident& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("sandbox", Value(d.sandbox));
    o.set("attackType", Value(d.attackType));
    o.set("status", Value(d.status));
    o.set("title", Value(d.title));
    o.set("summary", Value(d.summary));
    o.set("detectedAtMs", Value(d.detectedAtMs));
    o.set("affectedTransactions", strings(d.affectedTransactions));
    o.set("accountImpact", strings(d.accountImpact));
    o.set("findings", findingsJson(d.findings));
    o.set("integrityStatus", Value(d.integrityStatus));
    o.set("witnessStatus", Value(d.witnessStatus));
    o.set("checkpointTreeSize", Value(d.checkpointTreeSize));
    o.set("rollbackSuspected", Value(d.rollbackSuspected));
    o.set("evidenceStrength", Value(d.evidenceStrength));
    o.set("evidenceRationale", Value(d.evidenceRationale));
    Value tl = Value::array();
    for (const auto& t : d.timeline) {
        Value e = Value::object();
        e.set("atMs", Value(t.atMs));
        e.set("label", Value(t.label));
        e.set("detail", Value(t.detail));
        tl.pushBack(std::move(e));
    }
    o.set("timeline", std::move(tl));
    o.set("reproduction", Value(d.reproduction));
    o.set("verificationRunId", Value(d.verificationRunId));
    o.set("closedBy", Value(d.closedBy));
    o.set("closingNote", Value(d.closingNote));
    return o;
}
Incident DocumentTraits<Incident>::fromJson(const Value& v) {
    Incident d;
    d.id = str(v, "id");
    d.sandbox = flag(v, "sandbox");
    d.attackType = str(v, "attackType");
    d.status = str(v, "status");
    d.title = str(v, "title");
    d.summary = str(v, "summary");
    d.detectedAtMs = num(v, "detectedAtMs");
    d.affectedTransactions = stringList(v, "affectedTransactions");
    d.accountImpact = stringList(v, "accountImpact");
    d.findings = findingsFrom(v, "findings");
    d.integrityStatus = str(v, "integrityStatus");
    d.witnessStatus = str(v, "witnessStatus");
    d.checkpointTreeSize = num(v, "checkpointTreeSize");
    d.rollbackSuspected = flag(v, "rollbackSuspected");
    d.evidenceStrength = str(v, "evidenceStrength");
    d.evidenceRationale = str(v, "evidenceRationale");
    if (const Value* tl = v.find("timeline"); tl && tl->isArray()) {
        for (std::size_t i = 0; i < tl->size(); ++i) {
            const Value& e = tl->at(i);
            d.timeline.push_back({num(e, "atMs"), str(e, "label"), str(e, "detail")});
        }
    }
    d.reproduction = str(v, "reproduction");
    d.verificationRunId = str(v, "verificationRunId");
    d.closedBy = str(v, "closedBy");
    d.closingNote = str(v, "closingNote");
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<DeviceRecord>::kind = "device";
std::string DocumentTraits<DeviceRecord>::id(const DeviceRecord& d) { return d.id; }
std::string DocumentTraits<DeviceRecord>::status(const DeviceRecord& d) { return d.status; }
std::string DocumentTraits<DeviceRecord>::subject(const DeviceRecord& d) { return d.registeredBy; }
std::int64_t DocumentTraits<DeviceRecord>::createdAt(const DeviceRecord& d) { return d.registeredAtMs; }
Value DocumentTraits<DeviceRecord>::toJson(const DeviceRecord& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("name", Value(d.name));
    o.set("publicKey", Value(d.publicKey));
    o.set("status", Value(d.status));
    o.set("registeredBy", Value(d.registeredBy));
    o.set("registeredAtMs", Value(d.registeredAtMs));
    o.set("lastSyncAtMs", Value(d.lastSyncAtMs));
    o.set("lastAppliedSeq", Value(d.lastAppliedSeq));
    o.set("lastAppliedHash", Value(d.lastAppliedHash));
    o.set("baseServerSeq", Value(d.baseServerSeq));
    return o;
}
DeviceRecord DocumentTraits<DeviceRecord>::fromJson(const Value& v) {
    DeviceRecord d;
    d.id = str(v, "id");
    d.name = str(v, "name");
    d.publicKey = str(v, "publicKey");
    d.status = str(v, "status");
    d.registeredBy = str(v, "registeredBy");
    d.registeredAtMs = num(v, "registeredAtMs");
    d.lastSyncAtMs = num(v, "lastSyncAtMs");
    d.lastAppliedSeq = num(v, "lastAppliedSeq");
    d.lastAppliedHash = str(v, "lastAppliedHash");
    d.baseServerSeq = num(v, "baseServerSeq");
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<SpendingEnvelope>::kind = "envelope";
std::string DocumentTraits<SpendingEnvelope>::id(const SpendingEnvelope& d) { return d.id; }
std::string DocumentTraits<SpendingEnvelope>::status(const SpendingEnvelope& d) { return d.status; }
std::string DocumentTraits<SpendingEnvelope>::subject(const SpendingEnvelope& d) { return d.deviceId; }
std::int64_t DocumentTraits<SpendingEnvelope>::createdAt(const SpendingEnvelope& d) { return d.createdAtMs; }
Value DocumentTraits<SpendingEnvelope>::toJson(const SpendingEnvelope& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("deviceId", Value(d.deviceId));
    o.set("accountId", Value(d.accountId));
    o.set("holdAccountId", Value(d.holdAccountId));
    o.set("currency", Value(d.currency));
    o.set("amountMinor", Value(d.amountMinor));
    o.set("settledMinor", Value(d.settledMinor));
    o.set("status", Value(d.status));
    o.set("createdAtMs", Value(d.createdAtMs));
    o.set("expiresAtMs", Value(d.expiresAtMs));
    o.set("allocationTxnId", Value(d.allocationTxnId));
    o.set("releaseTxnId", Value(d.releaseTxnId));
    o.set("signature", Value(d.signature));
    o.set("signerPublicKey", Value(d.signerPublicKey));
    return o;
}
SpendingEnvelope DocumentTraits<SpendingEnvelope>::fromJson(const Value& v) {
    SpendingEnvelope d;
    d.id = str(v, "id");
    d.deviceId = str(v, "deviceId");
    d.accountId = str(v, "accountId");
    d.holdAccountId = str(v, "holdAccountId");
    d.currency = str(v, "currency");
    d.amountMinor = num(v, "amountMinor");
    d.settledMinor = num(v, "settledMinor");
    d.status = str(v, "status");
    d.createdAtMs = num(v, "createdAtMs");
    d.expiresAtMs = num(v, "expiresAtMs");
    d.allocationTxnId = str(v, "allocationTxnId");
    d.releaseTxnId = str(v, "releaseTxnId");
    d.signature = str(v, "signature");
    d.signerPublicKey = str(v, "signerPublicKey");
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<SyncConflict>::kind = "conflict";
std::string DocumentTraits<SyncConflict>::id(const SyncConflict& d) { return d.id; }
std::string DocumentTraits<SyncConflict>::status(const SyncConflict& d) { return d.status; }
std::string DocumentTraits<SyncConflict>::subject(const SyncConflict& d) { return d.accountId; }
std::int64_t DocumentTraits<SyncConflict>::createdAt(const SyncConflict& d) { return d.createdAtMs; }
Value DocumentTraits<SyncConflict>::toJson(const SyncConflict& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("type", Value(d.type));
    o.set("status", Value(d.status));
    o.set("deviceIds", strings(d.deviceIds));
    o.set("eventIds", strings(d.eventIds));
    o.set("accountId", Value(d.accountId));
    o.set("description", Value(d.description));
    o.set("evidence", Value(d.evidence));
    o.set("createdAtMs", Value(d.createdAtMs));
    o.set("resolvedBy", Value(d.resolvedBy));
    o.set("resolvedAtMs", Value(d.resolvedAtMs));
    o.set("resolution", Value(d.resolution));
    o.set("decisions", strings(d.decisions));
    return o;
}
SyncConflict DocumentTraits<SyncConflict>::fromJson(const Value& v) {
    SyncConflict d;
    d.id = str(v, "id");
    d.type = str(v, "type");
    d.status = str(v, "status");
    d.deviceIds = stringList(v, "deviceIds");
    d.eventIds = stringList(v, "eventIds");
    d.accountId = str(v, "accountId");
    d.description = str(v, "description");
    d.evidence = str(v, "evidence");
    d.createdAtMs = num(v, "createdAtMs");
    d.resolvedBy = str(v, "resolvedBy");
    d.resolvedAtMs = num(v, "resolvedAtMs");
    d.resolution = str(v, "resolution");
    d.decisions = stringList(v, "decisions");
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<SyncSession>::kind = "sync_session";
std::string DocumentTraits<SyncSession>::id(const SyncSession& d) { return d.id; }
std::string DocumentTraits<SyncSession>::status(const SyncSession& d) { return d.status; }
std::string DocumentTraits<SyncSession>::subject(const SyncSession& d) { return d.deviceId; }
std::int64_t DocumentTraits<SyncSession>::createdAt(const SyncSession& d) { return d.startedAtMs; }
Value DocumentTraits<SyncSession>::toJson(const SyncSession& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("deviceId", Value(d.deviceId));
    o.set("status", Value(d.status));
    o.set("startedAtMs", Value(d.startedAtMs));
    o.set("completedAtMs", Value(d.completedAtMs));
    o.set("received", Value(d.received));
    o.set("applied", Value(d.applied));
    o.set("duplicates", Value(d.duplicates));
    o.set("conflicts", Value(d.conflicts));
    o.set("rejected", Value(d.rejected));
    o.set("cursorSeq", Value(d.cursorSeq));
    o.set("receipt", Value(d.receipt));
    o.set("receiptSignature", Value(d.receiptSignature));
    return o;
}
SyncSession DocumentTraits<SyncSession>::fromJson(const Value& v) {
    SyncSession d;
    d.id = str(v, "id");
    d.deviceId = str(v, "deviceId");
    d.status = str(v, "status");
    d.startedAtMs = num(v, "startedAtMs");
    d.completedAtMs = num(v, "completedAtMs");
    d.received = num(v, "received");
    d.applied = num(v, "applied");
    d.duplicates = num(v, "duplicates");
    d.conflicts = num(v, "conflicts");
    d.rejected = num(v, "rejected");
    d.cursorSeq = num(v, "cursorSeq");
    d.receipt = str(v, "receipt");
    d.receiptSignature = str(v, "receiptSignature");
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<Notification>::kind = "notification";
std::string DocumentTraits<Notification>::id(const Notification& d) { return d.id; }
std::string DocumentTraits<Notification>::status(const Notification& d) { return d.read ? "read" : "unread"; }
std::string DocumentTraits<Notification>::subject(const Notification& d) { return d.role; }
std::int64_t DocumentTraits<Notification>::createdAt(const Notification& d) { return d.createdAtMs; }
Value DocumentTraits<Notification>::toJson(const Notification& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("role", Value(d.role));
    o.set("message", Value(d.message));
    o.set("subjectId", Value(d.subjectId));
    o.set("createdAtMs", Value(d.createdAtMs));
    o.set("read", Value(d.read));
    o.set("actionableWhile", Value(d.actionableWhile));
    return o;
}
Notification DocumentTraits<Notification>::fromJson(const Value& v) {
    Notification d;
    d.id = str(v, "id");
    d.role = str(v, "role");
    d.message = str(v, "message");
    d.subjectId = str(v, "subjectId");
    d.createdAtMs = num(v, "createdAtMs");
    d.read = flag(v, "read");
    d.actionableWhile = str(v, "actionableWhile");
    if (!v.has("actionableWhile")) {
        // Notices stored before this field existed: derive it from the fixed
        // wording the notification service has always used.
        const std::string approvalSuffix = "approval(s).";
        if (d.message.size() >= approvalSuffix.size() &&
            d.message.compare(d.message.size() - approvalSuffix.size(), approvalSuffix.size(), approvalSuffix) == 0) {
            d.actionableWhile = "pending_approval";
        } else if (d.message.rfind("Approved and ready to execute", 0) == 0) {
            d.actionableWhile = "approved";
        }
    }
    return d;
}

// ---------------------------------------------------------------------------
const char* const DocumentTraits<Dispute>::kind = "dispute";
std::string DocumentTraits<Dispute>::id(const Dispute& d) { return d.id; }
std::string DocumentTraits<Dispute>::status(const Dispute& d) { return toString(d.status); }
std::string DocumentTraits<Dispute>::subject(const Dispute& d) { return d.transactionId; }
std::int64_t DocumentTraits<Dispute>::createdAt(const Dispute& d) { return d.openedAtMs; }
Value DocumentTraits<Dispute>::toJson(const Dispute& d) {
    Value o = Value::object();
    o.set("id", Value(d.id));
    o.set("transactionId", Value(d.transactionId));
    o.set("openedBy", Value(d.openedBy));
    o.set("reason", Value(d.reason));
    o.set("status", Value(toString(d.status)));
    o.set("resolution", Value(d.resolution));
    o.set("resolvedBy", Value(d.resolvedBy));
    o.set("compensatingTransactionId", Value(d.compensatingTransactionId));
    o.set("openedAtMs", Value(d.openedAtMs));
    o.set("resolvedAtMs", Value(d.resolvedAtMs));
    return o;
}
Dispute DocumentTraits<Dispute>::fromJson(const Value& v) {
    Dispute d;
    d.id = str(v, "id");
    d.transactionId = str(v, "transactionId");
    d.openedBy = str(v, "openedBy");
    d.reason = str(v, "reason");
    parse(str(v, "status"), d.status);
    d.resolution = str(v, "resolution");
    d.resolvedBy = str(v, "resolvedBy");
    d.compensatingTransactionId = str(v, "compensatingTransactionId");
    d.openedAtMs = num(v, "openedAtMs");
    d.resolvedAtMs = num(v, "resolvedAtMs");
    return d;
}

} // namespace tlx

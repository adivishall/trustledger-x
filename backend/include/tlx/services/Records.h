#pragma once
// ===========================================================================
// TrustLedger X — services/Records.h
//
// Supporting record types persisted through DocumentRepository<T>, and the
// DocumentTraits<T> FULL SPECIALIZATIONS that teach the generic repository
// how to store each one.
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

#include "tlx/domain/Security.h"
#include "tlx/storage/Documents.h"

namespace tlx {

struct Finding {
    std::string category;   // e.g. "payload_modified", "rollback_detected"
    std::string severity;   // critical | high | medium | info
    std::int64_t seq{0};
    std::string eventId;
    std::string subjectId;
    std::string expected;
    std::string actual;
    std::string detail;
};

struct VerificationRun {
    std::string id;
    std::string strategy;          // full | incremental | evidence
    std::string status;            // valid | invalid
    std::string requestedBy;
    std::int64_t startedAtMs{0};
    std::int64_t completedAtMs{0};
    std::int64_t durationMicros{0};
    std::int64_t fromSeq{0};
    std::int64_t toSeq{0};
    std::int64_t eventsChecked{0};
    std::int64_t threadsUsed{1};
    std::string witnessStatus;     // consistent | rollback | divergent | no_witness_checkpoint | ...
    bool rollbackSuspected{false};
    std::int64_t checkpointTreeSize{0};
    std::vector<Finding> findings;
};

struct TimelineEntry {
    std::int64_t atMs{0};
    std::string label;
    std::string detail;
};

struct Incident {
    std::string id;
    bool sandbox{false};
    std::string attackType;        // or "live_detection"
    std::string status;            // open | investigating | closed
    std::string title;
    std::string summary;
    std::int64_t detectedAtMs{0};
    std::vector<std::string> affectedTransactions;
    std::vector<std::string> accountImpact;   // "ACC-x: stored 100.00 vs journal 50.00"
    std::vector<Finding> findings;
    std::string integrityStatus;   // valid | invalid
    std::string witnessStatus;
    std::int64_t checkpointTreeSize{0};
    bool rollbackSuspected{false};
    std::string evidenceStrength;  // strong | moderate | weak
    std::string evidenceRationale;
    std::vector<TimelineEntry> timeline;
    std::string reproduction;      // how to reproduce (sandbox seed/steps)
    std::string verificationRunId;
    std::string closedBy;
    std::string closingNote;
};

struct DeviceRecord {
    std::string id;
    std::string name;
    std::string publicKey;
    std::string status;            // online | offline | suspended
    std::string registeredBy;
    std::int64_t registeredAtMs{0};
    std::int64_t lastSyncAtMs{0};
    std::int64_t lastAppliedSeq{0};
    std::string lastAppliedHash;
    std::int64_t baseServerSeq{0};   // server chain seq the device last saw
};

struct SpendingEnvelope {
    std::string id;
    std::string deviceId;
    std::string accountId;
    std::string holdAccountId;
    std::string currency;
    std::int64_t amountMinor{0};
    std::int64_t settledMinor{0};    // confirmed by sync merges
    std::string status;              // active | released
    std::int64_t createdAtMs{0};
    std::int64_t expiresAtMs{0};
    std::string allocationTxnId;
    std::string releaseTxnId;
    std::string signature;           // org signature over the grant
    std::string signerPublicKey;

    std::string grantMessage() const;
};

struct SyncConflict {
    std::string id;
    std::string type;                // overdraft | equivocation | insufficient_funds | stale_reference
    std::string status;              // open | resolved
    std::vector<std::string> deviceIds;
    std::vector<std::string> eventIds;
    std::string accountId;
    std::string description;
    std::string evidence;            // JSON text (hashes/signatures that prove the conflict)
    std::int64_t createdAtMs{0};
    std::string resolvedBy;
    std::int64_t resolvedAtMs{0};
    std::string resolution;
    std::vector<std::string> decisions;   // "EVT-..:accept" / "EVT-..:reject"
};

struct SyncSession {
    std::string id;
    std::string deviceId;
    std::string status;              // running | completed | interrupted
    std::int64_t startedAtMs{0};
    std::int64_t completedAtMs{0};
    std::int64_t received{0};
    std::int64_t applied{0};
    std::int64_t duplicates{0};
    std::int64_t conflicts{0};
    std::int64_t rejected{0};
    std::int64_t cursorSeq{0};
    std::string receipt;             // JSON finality receipt
    std::string receiptSignature;
};

struct Notification {
    std::string id;
    std::string role;                // audience role
    std::string message;
    std::string subjectId;
    std::int64_t createdAtMs{0};
    bool read{false};
    // Transaction state in which this notice still asks for action
    // ("pending_approval" for approvers, "approved" for operators). Empty for
    // purely informational notices. The inbox hides a notice once its
    // transaction has left that state, so the bell never points at work that
    // is already done.
    std::string actionableWhile;
};

// ---- JSON helpers shared by API + traits --------------------------------
tetl::json::Value toJson(const Finding& f);
Finding findingFromJson(const tetl::json::Value& v);

// ---- DocumentTraits specializations --------------------------------------
#define TLX_DECLARE_DOC_TRAITS(Type)                                          \
    template <>                                                               \
    struct DocumentTraits<Type> {                                             \
        static const char* const kind;                                        \
        static std::string id(const Type& d);                                 \
        static std::string status(const Type& d);                             \
        static std::string subject(const Type& d);                            \
        static std::int64_t createdAt(const Type& d);                         \
        static tetl::json::Value toJson(const Type& d);                       \
        static Type fromJson(const tetl::json::Value& v);                     \
    };

TLX_DECLARE_DOC_TRAITS(VerificationRun)
TLX_DECLARE_DOC_TRAITS(Incident)
TLX_DECLARE_DOC_TRAITS(DeviceRecord)
TLX_DECLARE_DOC_TRAITS(SpendingEnvelope)
TLX_DECLARE_DOC_TRAITS(SyncConflict)
TLX_DECLARE_DOC_TRAITS(SyncSession)
TLX_DECLARE_DOC_TRAITS(Notification)
TLX_DECLARE_DOC_TRAITS(Dispute)

#undef TLX_DECLARE_DOC_TRAITS

} // namespace tlx

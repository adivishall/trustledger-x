#pragma once
// ===========================================================================
// TETL — repositories/AuditRepository.h
//
// The integrity bookkeeping side of the DB:
//   * audit_events      — every security-relevant operation, append-only
//   * integrity_reports — one row per verification run (+ totals)
//   * integrity_findings— record-level failures per report
//   * alerts            — deduplicated, actionable view on findings
//   * trusted_checkpoints — internal copy of the checkpoint state (see the
//     external checkpoint file for the independently protected copy)
//
// Kept in the same SQLite file as transactions but in *separate logical
// table groups* so the record table can be read standalone.
// ===========================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tetl {

class Database;

struct IntegrityFinding {
    std::int64_t id{0};              // rowid within its report
    std::int64_t reportId{0};
    std::string  category;           // payload_hash_mismatch | chain_link_mismatch |
                                     // malformed_record | decryption_failed |
                                     // checkpoint_mismatch | truncated_log
    std::int64_t seq{0};             // chain position (0 when unclear)
    std::string  txnId;              // may be empty on unparseable rows
    std::string  detailHuman;        // explanation for humans
    std::string  storedHash;
    std::string  calculatedHash;
    std::int64_t previousSeq{0};
};

struct IntegrityReport {
    std::int64_t id{0};
    std::string  startedAtIso;
    std::string  completedAtIso;
    std::string  status;             // valid | invalid
    std::int64_t recordsChecked{0};
    std::int64_t validRecords{0};
    std::int64_t failedRecords{0};
    std::int64_t malformedRecords{0};
    std::int64_t brokenLinks{0};
    std::string  chainEndHash;       // hash at the end of the walk ("" if empty)
    std::int64_t chainEndSeq{0};
    std::string  checkpointStatus;   // no_checkpoint | ok | mismatch | truncation
    std::string  durationMs;         // string to avoid JSON int float issues
    std::vector<IntegrityFinding> findings;
};

struct Alert {
    std::int64_t id{0};
    std::string  fingerprint;        // stable dedup key
    std::string  category;
    std::string  txnId;
    std::int64_t seq{0};
    std::string  message;
    std::string  firstSeenIso;
    std::string  lastSeenIso;
    std::string  status;             // open | resolved
    std::string  resolvedAtIso;
    std::string  resolutionNote;
    std::int64_t timesSeen{0};
};

struct AuditEvent {
    std::int64_t id{0};
    std::string  occurredAtIso;
    std::string  category;           // verification | checkpoint | migration | alert | transaction | system
    std::string  message;
    std::string  details;            // JSON, small
};

struct TrustedCheckpoint {
    std::int64_t lastSeq{0};
    std::string  lastHash;
    std::string  createdAtIso;
    std::string  logDigest;          // digest over the truncated log up to lastSeq
};

class AuditRepository {
public:
    explicit AuditRepository(Database& db) : m_db(&db) {}

    static void initializeSchema(Database& db);

    // ---- audit events -------------------------------------------------------
    void addAuditEvent(const std::string& category, const std::string& message,
                       const std::string& detailsJson);
    std::vector<AuditEvent> recentAuditEvents(std::int64_t limit) const;

    // ---- reports and findings (written under one transaction) ---------------
    std::int64_t saveReport(IntegrityReport& report);

    void addFinding(std::int64_t reportId, const IntegrityFinding& f);

    std::optional<IntegrityReport> latestReport() const;
    std::optional<IntegrityReport> report(std::int64_t id) const;
    std::vector<IntegrityReport> reportSummaries(std::int64_t limit) const;

    // ---- alerts -------------------------------------------------------------
    // Fingerprint dedup: same finding seen again => bump lastSeen/timesSeen.
    void recordFindingsAsAlerts(const std::vector<IntegrityFinding>& findings,
                                const std::string& seenAtIso,
                                std::int64_t reportId);
    std::vector<Alert> alerts(const std::string& statusFilter, std::int64_t limit) const;
    std::optional<Alert> alert(std::int64_t id) const;
    std::int64_t openAlertCount() const;

    // MARK alert resolved: explicit, auditable, never automatic.
    bool resolveAlert(std::int64_t id, const std::string& note,
                      const std::string& resolvedAtIso);

    // ---- checkpoints --------------------------------------------------------
    void saveCheckpointLocal(const TrustedCheckpoint& cp);
    std::optional<TrustedCheckpoint> latestCheckpointLocal() const;

private:
    Database* m_db;
};

inline std::string findingFingerprint(const std::string& category,
                                      std::int64_t seq,
                                      const std::string& txnId) {
    if (txnId.empty()) return category + ":" + std::to_string(seq);
    return category + ":" + txnId + ":" + std::to_string(seq);
}

} // namespace tetl

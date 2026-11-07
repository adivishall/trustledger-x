// TETL — repositories/AuditRepository.cpp
#include "repositories/AuditRepository.h"

#include "repositories/Database.h"
#include "util/Time.h"

namespace tetl {

void AuditRepository::initializeSchema(Database& db) {
    db.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS audit_events (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            occurred_at TEXT    NOT NULL,
            category    TEXT    NOT NULL,
            message     TEXT    NOT NULL,
            details     TEXT    NOT NULL DEFAULT ''
        );
        CREATE INDEX IF NOT EXISTS idx_audit_occurred ON audit_events(occurred_at);

        CREATE TABLE IF NOT EXISTS integrity_reports (
            id                 INTEGER PRIMARY KEY AUTOINCREMENT,
            started_at         TEXT    NOT NULL,
            completed_at       TEXT    NOT NULL,
            status             TEXT    NOT NULL CHECK (status IN ('valid','invalid')),
            records_checked    INTEGER NOT NULL DEFAULT 0,
            valid_records      INTEGER NOT NULL DEFAULT 0,
            failed_records     INTEGER NOT NULL DEFAULT 0,
            malformed_records  INTEGER NOT NULL DEFAULT 0,
            broken_links       INTEGER NOT NULL DEFAULT 0,
            chain_end_hash     TEXT    NOT NULL DEFAULT '',
            chain_end_seq      INTEGER NOT NULL DEFAULT 0,
            checkpoint_status  TEXT    NOT NULL DEFAULT 'no_checkpoint',
            duration_ms        TEXT    NOT NULL DEFAULT '0'
        );

        CREATE TABLE IF NOT EXISTS integrity_findings (
            id              INTEGER PRIMARY KEY AUTOINCREMENT,
            report_id       INTEGER NOT NULL REFERENCES integrity_reports(id) ON DELETE CASCADE,
            category        TEXT    NOT NULL,
            seq             INTEGER NOT NULL DEFAULT 0,
            txn_id          TEXT    NOT NULL DEFAULT '',
            detail_human    TEXT    NOT NULL,
            stored_hash     TEXT    NOT NULL DEFAULT '',
            calculated_hash TEXT    NOT NULL DEFAULT '',
            previous_seq    INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_findings_report ON integrity_findings(report_id);

        CREATE TABLE IF NOT EXISTS alerts (
            id             INTEGER PRIMARY KEY AUTOINCREMENT,
            fingerprint    TEXT    NOT NULL UNIQUE,
            category       TEXT    NOT NULL,
            txn_id         TEXT    NOT NULL DEFAULT '',
            seq            INTEGER NOT NULL DEFAULT 0,
            message        TEXT    NOT NULL,
            first_seen     TEXT    NOT NULL,
            last_seen      TEXT    NOT NULL,
            status         TEXT    NOT NULL DEFAULT 'open' CHECK (status IN ('open','resolved')),
            resolved_at    TEXT    NOT NULL DEFAULT '',
            resolution_note TEXT   NOT NULL DEFAULT '',
            times_seen     INTEGER NOT NULL DEFAULT 1
        );
        CREATE INDEX IF NOT EXISTS idx_alerts_status ON alerts(status);

        CREATE TABLE IF NOT EXISTS trusted_checkpoints (
            last_seq      INTEGER NOT NULL,
            last_hash     TEXT    NOT NULL,
            created_at    TEXT    NOT NULL,
            log_digest    TEXT    NOT NULL
        );
    )SQL");
}

// ---------------------------------------------------------------------------
// audit events
// ---------------------------------------------------------------------------
void AuditRepository::addAuditEvent(const std::string& category,
                                    const std::string& message,
                                    const std::string& detailsJson) {
    Database::Statement st = m_db->statement(
        "INSERT INTO audit_events (occurred_at, category, message, details) "
        "VALUES (?1, ?2, ?3, ?4)");
    st.bind(1, tetl::timestampIso8601());
    st.bind(2, category);
    st.bind(3, message);
    st.bind(4, detailsJson);
    st.step();
}

std::vector<AuditEvent> AuditRepository::recentAuditEvents(std::int64_t limit) const {
    Database::Statement st = m_db->statement(
        "SELECT id, occurred_at, category, message, details FROM audit_events "
        "ORDER BY id DESC LIMIT ?1");
    st.bind(1, limit);
    std::vector<AuditEvent> out;
    while (st.stepRow()) {
        AuditEvent e;
        e.id = st.columnInt(0);
        e.occurredAtIso = st.columnText(1);
        e.category = st.columnText(2);
        e.message = st.columnText(3);
        e.details = st.columnText(4);
        out.push_back(std::move(e));
    }
    return out;
}

// ---------------------------------------------------------------------------
// reports + findings
// ---------------------------------------------------------------------------
std::int64_t AuditRepository::saveReport(IntegrityReport& report) {
    Database::Statement st = m_db->statement(
        "INSERT INTO integrity_reports "
        "(started_at, completed_at, status, records_checked, valid_records, "
        " failed_records, malformed_records, broken_links, chain_end_hash, "
        " chain_end_seq, checkpoint_status, duration_ms) "
        "VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)");
    st.bind(1, report.startedAtIso);
    st.bind(2, report.completedAtIso);
    st.bind(3, report.status);
    st.bind(4, report.recordsChecked);
    st.bind(5, report.validRecords);
    st.bind(6, report.failedRecords);
    st.bind(7, report.malformedRecords);
    st.bind(8, report.brokenLinks);
    st.bind(9, report.chainEndHash);
    st.bind(10, report.chainEndSeq);
    st.bind(11, report.checkpointStatus);
    st.bind(12, report.durationMs);
    st.step();
    report.id = m_db->lastInsertRowid();
    return report.id;
}

void AuditRepository::addFinding(std::int64_t reportId, const IntegrityFinding& f) {
    Database::Statement st = m_db->statement(
        "INSERT INTO integrity_findings "
        "(report_id, category, seq, txn_id, detail_human, stored_hash, "
        " calculated_hash, previous_seq) VALUES (?1,?2,?3,?4,?5,?6,?7,?8)");
    st.bind(1, reportId);
    st.bind(2, f.category);
    st.bind(3, f.seq);
    st.bind(4, f.txnId);
    st.bind(5, f.detailHuman);
    st.bind(6, f.storedHash);
    st.bind(7, f.calculatedHash);
    st.bind(8, f.previousSeq);
    st.step();
}

static IntegrityReport reportRow(Database::Statement& st) {
    IntegrityReport r;
    r.id = st.columnInt(0);
    r.startedAtIso = st.columnText(1);
    r.completedAtIso = st.columnText(2);
    r.status = st.columnText(3);
    r.recordsChecked = st.columnInt(4);
    r.validRecords = st.columnInt(5);
    r.failedRecords = st.columnInt(6);
    r.malformedRecords = st.columnInt(7);
    r.brokenLinks = st.columnInt(8);
    r.chainEndHash = st.columnText(9);
    r.chainEndSeq = st.columnInt(10);
    r.checkpointStatus = st.columnText(11);
    r.durationMs = st.columnText(12);
    return r;
}

static void loadFindings(Database& db, IntegrityReport& r) {
    Database::Statement st = db.statement(
        "SELECT id, report_id, category, seq, txn_id, detail_human, "
        "stored_hash, calculated_hash, previous_seq "
        "FROM integrity_findings WHERE report_id = ?1 ORDER BY seq ASC, id ASC");
    st.bind(1, r.id);
    r.findings.clear();
    while (st.stepRow()) {
        IntegrityFinding f;
        f.id = st.columnInt(0);
        f.reportId = st.columnInt(1);
        f.category = st.columnText(2);
        f.seq = st.columnInt(3);
        f.txnId = st.columnText(4);
        f.detailHuman = st.columnText(5);
        f.storedHash = st.columnText(6);
        f.calculatedHash = st.columnText(7);
        f.previousSeq = st.columnInt(8);
        r.findings.push_back(std::move(f));
    }
}

std::optional<IntegrityReport> AuditRepository::report(std::int64_t id) const {
    Database::Statement st = m_db->statement(
        "SELECT id, started_at, completed_at, status, records_checked, "
        "valid_records, failed_records, malformed_records, broken_links, "
        "chain_end_hash, chain_end_seq, checkpoint_status, duration_ms "
        "FROM integrity_reports WHERE id = ?1");
    st.bind(1, id);
    if (!st.stepRow()) return std::nullopt;
    IntegrityReport r = reportRow(st);
    loadFindings(*m_db, r);
    return r;
}

std::optional<IntegrityReport> AuditRepository::latestReport() const {
    static const char* kReportColumns =
        "id, started_at, completed_at, status, records_checked, valid_records, "
        "failed_records, malformed_records, broken_links, chain_end_hash, "
        "chain_end_seq, checkpoint_status, duration_ms";
    Database::Statement st = m_db->statement(
        std::string("SELECT ") + kReportColumns + " FROM integrity_reports "
        "ORDER BY id DESC LIMIT 1");
    if (!st.stepRow()) return std::nullopt;
    IntegrityReport r = reportRow(st);
    loadFindings(*m_db, r);
    return r;
}

std::vector<IntegrityReport> AuditRepository::reportSummaries(std::int64_t limit) const {
    static const char* kReportColumns =
        "id, started_at, completed_at, status, records_checked, valid_records, "
        "failed_records, malformed_records, broken_links, chain_end_hash, "
        "chain_end_seq, checkpoint_status, duration_ms";
    Database::Statement st = m_db->statement(
        std::string("SELECT ") + kReportColumns + " FROM integrity_reports "
        "ORDER BY id DESC LIMIT ?1");
    st.bind(1, limit);
    std::vector<IntegrityReport> out;
    while (st.stepRow()) out.push_back(reportRow(st));
    return out;
}

// ---------------------------------------------------------------------------
// alerts
// ---------------------------------------------------------------------------
void AuditRepository::recordFindingsAsAlerts(const std::vector<IntegrityFinding>& findings,
                                             const std::string& seenAtIso,
                                             std::int64_t reportId) {
    (void)reportId;
    for (const IntegrityFinding& f : findings) {
        const std::string fp = findingFingerprint(f.category, f.seq, f.txnId);
        Database::Statement existing = m_db->statement(
            "SELECT id, times_seen FROM alerts WHERE fingerprint = ?1");
        existing.bind(1, fp);
        if (existing.stepRow()) {
            const std::int64_t id = existing.columnInt(0);
            Database::Statement upd = m_db->statement(
                "UPDATE alerts SET last_seen = ?2, times_seen = times_seen + 1 "
                "WHERE id = ?1");
            upd.bind(1, id);
            upd.bind(2, seenAtIso);
            upd.step();
        } else {
            Database::Statement ins = m_db->statement(
                "INSERT INTO alerts "
                "(fingerprint, category, txn_id, seq, message, first_seen, last_seen) "
                "VALUES (?1,?2,?3,?4,?5,?6,?6)");
            ins.bind(1, fp);
            ins.bind(2, f.category);
            ins.bind(3, f.txnId);
            ins.bind(4, f.seq);
            ins.bind(5, f.detailHuman);
            ins.bind(6, seenAtIso);
            ins.step();
        }
    }
}

std::vector<Alert> AuditRepository::alerts(const std::string& statusFilter,
                                           std::int64_t limit) const {
    std::string sql =
        "SELECT id, fingerprint, category, txn_id, seq, message, first_seen, "
        "last_seen, status, resolved_at, resolution_note, times_seen "
        "FROM alerts";
    bool filter = (statusFilter == "open" || statusFilter == "resolved");
    if (filter) {
        sql += " WHERE status = ?";
    }
    sql += " ORDER BY id DESC LIMIT ?";
    Database::Statement st = m_db->statement(sql);
    if (filter) {
        st.bind(1, statusFilter);
    }
    st.bind(filter ? 2 : 1, limit);
    std::vector<Alert> out;
    while (st.stepRow()) {
        Alert a;
        a.id = st.columnInt(0);
        a.fingerprint = st.columnText(1);
        a.category = st.columnText(2);
        a.txnId = st.columnText(3);
        a.seq = st.columnInt(4);
        a.message = st.columnText(5);
        a.firstSeenIso = st.columnText(6);
        a.lastSeenIso = st.columnText(7);
        a.status = st.columnText(8);
        a.resolvedAtIso = st.columnText(9);
        a.resolutionNote = st.columnText(10);
        a.timesSeen = st.columnInt(11);
        out.push_back(std::move(a));
    }
    return out;
}

std::optional<Alert> AuditRepository::alert(std::int64_t id) const {
    Database::Statement st = m_db->statement(
        "SELECT id, fingerprint, category, txn_id, seq, message, first_seen, "
        "last_seen, status, resolved_at, resolution_note, times_seen "
        "FROM alerts WHERE id = ?1");
    st.bind(1, id);
    if (!st.stepRow()) return std::nullopt;
    Alert a;
    a.id = st.columnInt(0);
    a.fingerprint = st.columnText(1);
    a.category = st.columnText(2);
    a.txnId = st.columnText(3);
    a.seq = st.columnInt(4);
    a.message = st.columnText(5);
    a.firstSeenIso = st.columnText(6);
    a.lastSeenIso = st.columnText(7);
    a.status = st.columnText(8);
    a.resolvedAtIso = st.columnText(9);
    a.resolutionNote = st.columnText(10);
    a.timesSeen = st.columnInt(11);
    return a;
}

std::int64_t AuditRepository::openAlertCount() const {
    Database::Statement st = m_db->statement(
        "SELECT COUNT(*) FROM alerts WHERE status = 'open'");
    st.stepRow();
    return st.columnInt(0);
}

bool AuditRepository::resolveAlert(std::int64_t id, const std::string& note,
                                   const std::string& resolvedAtIso) {
    Database::Statement st = m_db->statement(
        "UPDATE alerts SET status = 'resolved', resolved_at = ?3, resolution_note = ?2 "
        "WHERE id = ?1 AND status = 'open'");
    st.bind(1, id);
    st.bind(2, note);
    st.bind(3, resolvedAtIso);
    st.step();
    return m_db->changes() != 0;
}

// ---------------------------------------------------------------------------
// checkpoints (DB copy — the trusted file is handled by IntegrityService)
// ---------------------------------------------------------------------------
void AuditRepository::saveCheckpointLocal(const TrustedCheckpoint& cp) {
    Database::Statement del = m_db->statement("DELETE FROM trusted_checkpoints");
    del.step();
    Database::Statement st = m_db->statement(
        "INSERT INTO trusted_checkpoints (last_seq, last_hash, created_at, log_digest) "
        "VALUES (?1,?2,?3,?4)");
    st.bind(1, cp.lastSeq);
    st.bind(2, cp.lastHash);
    st.bind(3, cp.createdAtIso);
    st.bind(4, cp.logDigest);
    st.step();
}

std::optional<TrustedCheckpoint> AuditRepository::latestCheckpointLocal() const {
    Database::Statement st = m_db->statement(
        "SELECT last_seq, last_hash, created_at, log_digest FROM trusted_checkpoints");
    if (!st.stepRow()) return std::nullopt;
    TrustedCheckpoint cp;
    cp.lastSeq = st.columnInt(0);
    cp.lastHash = st.columnText(1);
    cp.createdAtIso = st.columnText(2);
    cp.logDigest = st.columnText(3);
    return cp;
}

} // namespace tetl

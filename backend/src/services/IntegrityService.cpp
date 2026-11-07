// TETL — services/IntegrityService.cpp
#include "services/IntegrityService.h"

#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "services/HashManager.h"
#include "util/Hex.h"
#include "util/Json.h"
#include "util/Time.h"

#include <openssl/hmac.h>
#include <openssl/sha.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace tetl {

namespace {

constexpr const char* kCheckpointFileName = "checkpoint.trusted";

std::string checkpointFilePath(const std::string& dataDir) {
    return dataDir + "/" + kCheckpointFileName;
}

std::string hmacMessagePayload(const TrustedCheckpoint& cp) {
    std::ostringstream ss;
    ss << "TETL-CP-v1|" << cp.lastSeq << "|" << cp.lastHash << "|"
       << cp.createdAtIso << "|" << cp.logDigest;
    return ss.str();
}

std::string computeCheckpointHmac(const TrustedCheckpoint& cp,
                                  const std::string& keyHex) {
    const std::string key = fromHex(keyHex);
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int mdLen = 0;
    const std::string msg = hmacMessagePayload(cp);
    HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
         reinterpret_cast<const unsigned char*>(msg.data()), msg.size(),
         md, &mdLen);
    return toHex(md, mdLen);
}

std::string digestPrefixLog(Database& db, std::int64_t uptoSeq) {
    // Digest over the *shape* of the log prefix: every seq 1..uptoSeq and its
    // stored payload hash, so both deletions and rewrites inside the prefix
    // are caught.
    Database::Statement st = db.statement(
        "SELECT seq, hash FROM transactions WHERE seq <= ?1 ORDER BY seq ASC");
    st.bind(1, uptoSeq);
    std::ostringstream acc;
    acc << "TETL-LOGDIG-v1|" << uptoSeq;
    while (st.stepRow()) {
        acc << "|" << st.columnInt(0) << ":" << st.columnText(1);
    }
    // SHA-256 via HashManager for symmetry.
    HashManager h;
    return h.generateHash(acc.str());
}

} // namespace

IntegrityService::IntegrityService(Database& db, TransactionRepository& txns,
                                   const HashManager& hasher,
                                   const EncryptionManager& crypto,
                                   const std::string& dataDir)
    : m_db(&db), m_txns(&txns), m_hasher(&hasher), m_crypto(&crypto),
      m_dataDir(dataDir) {}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
IntegrityReport IntegrityService::runVerification(const std::string& requestedBy) {
    const std::int64_t startedMs = nowMillis();
    IntegrityReport report;
    report.startedAtIso = timestampIso8601();

    AuditRepository audit(*m_db);

    // Walk the whole chain ---------- --------------------------------------
    Database::Statement st = m_db->statement(
        "SELECT seq, txn_id, type, amount_paise, enc_nonce, enc_tag, enc_data, "
        "previous_hash, hash, created_at FROM transactions ORDER BY seq ASC");

    std::string expectedPrev = HashManager::genesisHash();
    bool anyBreak = false;
    std::int64_t lastSeq = 0;
    std::string lastHash = expectedPrev;

    while (st.stepRow()) {
        ChainRecord rec;
        rec.seq = st.columnInt(0);
        rec.txnId = st.columnText(1);
        std::string rawType = st.columnText(2);
        transactionTypeFromName(rawType, rec.type);
        rec.amount.paise = st.columnInt(3);
        rec.encNonce = st.columnBlob(4);
        rec.encTag = st.columnBlob(5);
        rec.encData = st.columnBlob(6);
        rec.previousHash = st.columnText(7);
        rec.hash = st.columnText(8);
        rec.createdAtIso = st.columnText(9);

        report.recordsChecked++;
        lastSeq = rec.seq;
        lastHash = rec.hash;

        bool recordOk = true;

        // 1. Well-formedness of stored hashes.
        if (!HashManager::isWellFormedHash(rec.previousHash) ||
            !HashManager::isWellFormedHash(rec.hash)) {
            IntegrityFinding f;
            f.reportId = report.id;
            f.category = "malformed_record";
            f.seq = rec.seq;
            f.txnId = rec.txnId;
            f.detailHuman = "Stored hash fields are malformed (not 64 hex chars).";
            report.findings.push_back(f);
            report.malformedRecords++;
            anyBreak = true;
            recordOk = false;
        } else {
            // 2. Hash over the payload (canonical stored representation).
            const std::string calculated = calculateRecordHash(rec, *m_hasher);
            if (calculated != rec.hash) {
                IntegrityFinding f;
                f.reportId = report.id;
                f.category = "payload_hash_mismatch";
                f.seq = rec.seq;
                f.txnId = rec.txnId;
                f.storedHash = rec.hash;
                f.calculatedHash = calculated;
                f.detailHuman = "Record payload does not match its stored hash — the "
                                "record (amount, id, type, encrypted fields or timestamp) was modified.";
                report.findings.push_back(f);
                report.failedRecords++;
                anyBreak = true;
                recordOk = false;
            }

            // 3. Chain link.
            if (rec.previousHash != expectedPrev) {
                IntegrityFinding f;
                f.reportId = report.id;
                f.category = "chain_link_mismatch";
                f.seq = rec.seq;
                f.txnId = rec.txnId;
                f.storedHash = rec.previousHash;
                f.calculatedHash = expectedPrev;
                f.previousSeq = rec.seq > 0 ? rec.seq - 1 : 0;
                f.detailHuman = "Record's previous-hash does not equal its predecessor's hash — "
                                "records were reordered, inserted or deleted.";
                report.findings.push_back(f);
                report.brokenLinks++;
                anyBreak = true;
                recordOk = false;
            }
        }

        // 4. Ciphertext must still authenticate (auth-tag integrity of the
        // encrypted payload; requires the key) — checked only when the record
        // so far looked intact, to avoid duplicating findings.
        if (recordOk) {
            try {
                Ciphertext c{rec.encNonce, rec.encTag, rec.encData};
                m_crypto->decrypt(c);
                report.validRecords++;
            } catch (const std::exception& e) {
                IntegrityFinding f;
                f.reportId = report.id;
                f.category = "decryption_failed";
                f.seq = rec.seq;
                f.txnId = rec.txnId;
                f.detailHuman = std::string("Encrypted fields failed authentication: ") + e.what() +
                                " (ciphertext or tag modified, or wrong key).";
                report.findings.push_back(f);
                report.failedRecords++;
                anyBreak = true;
            }
        } else {
            // Record already has a hash/chain finding; do not double-count it
            // in validRecords.
        }

        // continue the chain from the stored hash (re-sync even after a break)
        expectedPrev = rec.hash;
    }

    (void)m_txns;
    report.chainEndSeq = lastSeq;
    report.chainEndHash = lastHash;

    // Checkpoint comparison (the *trusted file*, independent of the DB).
    const CheckpointComparison cmp = compareCheckpoint();
    report.checkpointStatus = cmp.status;
    if (cmp.status == "truncated" || cmp.status == "mismatch") {
        IntegrityFinding f;
        f.reportId = report.id;
        f.category = cmp.status == "truncated" ? "truncated_log" : "checkpoint_mismatch";
        f.seq = cmp.checkpointLastSeq;
        f.detailHuman = cmp.detailHuman;
        report.findings.push_back(f);
        anyBreak = true;
    }

    report.completedAtIso = timestampIso8601();
    report.status = anyBreak ? "invalid" : "valid";
    report.durationMs = std::to_string(nowMillis() - startedMs);

    // Persist under one SQLite transaction: report + findings + alerts.
    Database::TransactionGuard guard(*m_db);
    audit.saveReport(report);
    for (IntegrityFinding& f : report.findings) {
        f.reportId = report.id;
        audit.addFinding(report.id, f);
    }
    audit.recordFindingsAsAlerts(report.findings, report.completedAtIso, report.id);
    json::Value details = json::Value::object();
    details.set("report_id", json::Value(report.id));
    details.set("checked", json::Value(report.recordsChecked));
    details.set("findings", json::Value(static_cast<std::int64_t>(report.findings.size())));
    details.set("checkpoint", json::Value(report.checkpointStatus));
    details.set("requested_by", json::Value(requestedBy));
    audit.addAuditEvent("verification",
                        report.status == "valid" ? "verification passed" : "verification FAILED",
                        details.serialize());
    guard.commit();
    return report;
}

std::optional<IntegrityReport> IntegrityService::latestReport() const {
    return AuditRepository(*m_db).latestReport();
}

std::vector<IntegrityReport> IntegrityService::reportSummaries(std::int64_t limit) const {
    return AuditRepository(*m_db).reportSummaries(limit);
}

std::optional<IntegrityReport> IntegrityService::reportById(std::int64_t id) const {
    return AuditRepository(*m_db).report(id);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void IntegrityService::createCheckpoint(const std::string& byActor) {
    TransactionRepository txns(*m_db);
    const auto latest = txns.latest();
    const std::int64_t lastSeq = latest ? latest->seq : 0;
    const std::string lastHash = latest ? latest->hash : HashManager::genesisHash();

    TrustedCheckpoint cp;
    cp.lastSeq = lastSeq;
    cp.lastHash = lastHash;
    cp.createdAtIso = timestampIso8601();
    cp.logDigest = digestPrefixLog(*m_db, lastSeq);

    // 1. DB copy (informational; NOT the protection).
    AuditRepository(*m_db).saveCheckpointLocal(cp);

    // 2. Trusted file with HMAC when a key is configured.
    TrustedCheckpointFile file;
    file.state = cp;
    const char* keyHex = std::getenv("TETL_CHECKPOINT_HMAC_KEY");
    if (keyHex && *keyHex) {
        file.hmacHex = computeCheckpointHmac(cp, keyHex);
        file.hasHmac = true;
    }
    std::ofstream out(checkpointFilePath(m_dataDir), std::ios::trunc);
    if (!out) {
        throw std::runtime_error("unable to write checkpoint file " +
                                 checkpointFilePath(m_dataDir));
    }
    out << "version=1\n"
        << "last_seq=" << cp.lastSeq << "\n"
        << "last_hash=" << cp.lastHash << "\n"
        << "created_at=" << cp.createdAtIso << "\n"
        << "log_digest=" << cp.logDigest << "\n"
        << "hmac=" << (file.hasHmac ? file.hmacHex : "(none)") << "\n";
    out.close();
    if (!out) {
        throw std::runtime_error("checkpoint file write failed (closing stream)");
    }

    json::Value d = json::Value::object();
    d.set("last_seq", json::Value(lastSeq));
    d.set("hmac", json::Value(file.hasHmac));
    AuditRepository(*m_db).addAuditEvent("checkpoint",
                                         "trusted checkpoint created for seq " + std::to_string(lastSeq) + " by " + byActor,
                                         d.serialize());
}

IntegrityService::CheckpointComparison IntegrityService::compareCheckpoint() const {
    CheckpointComparison cmp;
    cmp.status = "no_checkpoint";

    std::ifstream in(checkpointFilePath(m_dataDir));
    if (!in) {
        cmp.detailHuman = "No trusted checkpoint file exists; rollback/truncation "
                          "detection relies on the DB copy only (weaker). Run the CLI "
                          "command `tetl checkpoint create` to establish one.";
        return cmp;
    }

    TrustedCheckpoint cp;
    std::string line;
    std::string hmacLine, expectedHmac;
    bool hasHmac = false;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1);
        if (k == "last_seq") cp.lastSeq = std::stoll(v);
        else if (k == "last_hash") cp.lastHash = v;
        else if (k == "created_at") cp.createdAtIso = v;
        else if (k == "log_digest") cp.logDigest = v;
        else if (k == "hmac") { hmacLine = v; hasHmac = hmacLine != "(none)"; }
    }

    // Signature check first: an attacker who can rewrite the log usually can
    // also rewrite this file, but cannot forge the HMAC without the key.
    const char* keyHex = std::getenv("TETL_CHECKPOINT_HMAC_KEY");
    if (keyHex && *keyHex) {
        try {
            if (!hasHmac) {
                cmp.status = "mismatch";
                cmp.detailHuman = "Checkpoint file exists but has no valid signature "
                                  "although an HMAC key is configured — untrusted.";
                return cmp;
            }
            expectedHmac = computeCheckpointHmac(cp, keyHex);
            if (expectedHmac != hmacLine) {
                cmp.status = "mismatch";
                cmp.checkpointLastSeq = cp.lastSeq;
                cmp.checkpointLastHash = cp.lastHash;
                cmp.detailHuman = "Checkpoint signature (HMAC) does not match its payloads — "
                                  "the trusted checkpoint was tampered with or the key changed.";
                return cmp;
            }
        } catch (const std::exception&) {
            cmp.status = "mismatch";
            cmp.detailHuman = "Checkpoint HMAC key is invalid hex; unable to verify.";
            return cmp;
        }
    }

    // Now compare against the live chain.
    Database::Statement headSt = m_db->statement(
        "SELECT seq, hash, previous_hash FROM transactions ORDER BY seq DESC LIMIT 1");
    if (!headSt.stepRow()) {
        cmp.status = "truncated";
        cmp.checkpointLastSeq = cp.lastSeq;
        cmp.checkpointLastHash = cp.lastHash;
        cmp.detailHuman = "The transaction log is EMPTY but a trusted checkpoint exists at seq " +
                          std::to_string(cp.lastSeq) + " — the log was truncated/rolled back.";
        return cmp;
    }

    // First, check if the hash at the checkpointed seq still matches.
    // This must be done before the truncation check below, because an attacker
    // who rewrites the chain at the checkpointed position should be detected
    // as a "mismatch" even if records were also deleted.
    const std::string hashAtCp = [&]() -> std::string {
        Database::Statement s = m_db->statement(
            "SELECT hash FROM transactions WHERE seq = ?1");
        s.bind(1, cp.lastSeq);
        if (s.stepRow()) return s.columnText(0);
        return "";
    }();
    if (hashAtCp != cp.lastHash) {
        cmp.status = "mismatch";
        cmp.checkpointLastSeq = cp.lastSeq;
        cmp.checkpointLastHash = cp.lastHash;
        cmp.detailHuman = "Record at checkpointed seq " + std::to_string(cp.lastSeq) +
                          " no longer matches the trusted checkpoint hash — the chain was rewritten.";
        return cmp;
    }

    const std::int64_t headSeq = headSt.columnInt(0);

    if (headSeq < cp.lastSeq) {
        // Records were deleted after the checkpoint.
        // Distinguish: if the record at cp.lastSeq still exists and its hash
        // was modified, that's a "mismatch"; if it no longer exists, that's
        // a "truncated" log.
        if (!hashAtCp.empty() && hashAtCp != cp.lastHash) {
            cmp.status = "mismatch";
            cmp.checkpointLastSeq = cp.lastSeq;
            cmp.checkpointLastHash = cp.lastHash;
            cmp.detailHuman = "Record at checkpointed seq " + std::to_string(cp.lastSeq) +
                              " no longer matches the trusted checkpoint hash — the chain was rewritten.";
            return cmp;
        }
        // Either hashAtCp is empty (record deleted) or hash matches -> truncated.
        cmp.status = "truncated";
        cmp.checkpointLastSeq = cp.lastSeq;
        cmp.checkpointLastHash = cp.lastHash;
        cmp.detailHuman = "Log ends at seq " + std::to_string(headSeq) +
                          " but the trusted checkpoint covers seq " +
                          std::to_string(cp.lastSeq) + " — newer records were deleted (rollback).";
        return cmp;
    }
    if (headSeq > cp.lastSeq) {
        // Prefix digest for deeper rewrites inside the checkpointed range.
        const std::string digestNow = digestPrefixLog(*m_db, cp.lastSeq);
        if (digestNow != cp.logDigest) {
            cmp.status = "mismatch";
            cmp.detailHuman = "The prefix 1.." + std::to_string(cp.lastSeq) +
                              " does not match the checkpointed digest — records inside the "
                              "verified range were rewritten.";
            return cmp;
        }
    }

    cmp.status = "ok";
    cmp.checkpointLastSeq = cp.lastSeq;
    cmp.checkpointLastHash = cp.lastHash;
    cmp.detailHuman = headSeq > cp.lastSeq
        ? ("Chain matches the trusted checkpoint up to seq " + std::to_string(cp.lastSeq) +
           " (" + std::to_string(headSeq - cp.lastSeq) + " newer record(s) not yet checkpointed).")
        : ("Chain matches the trusted checkpoint at seq " + std::to_string(cp.lastSeq) + ".");
    return cmp;
}

bool IntegrityService::trustedCheckpointExists() const noexcept {
    std::ifstream in(checkpointFilePath(m_dataDir));
    return bool(in);
}

// Full read of the trusted file for diagnostics/tools (signature checks are
// done inside compareCheckpoint before any decision trusts it).
TrustedCheckpointFile IntegrityService::loadTrustedCheckpoint() const {
    TrustedCheckpointFile f;
    std::ifstream in(checkpointFilePath(m_dataDir));
    if (!in) {
        throw std::runtime_error("trusted checkpoint file does not exist");
    }
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1);
        if (k == "last_seq") f.state.lastSeq = std::stoll(v);
        else if (k == "last_hash") f.state.lastHash = v;
        else if (k == "created_at") f.state.createdAtIso = v;
        else if (k == "log_digest") f.state.logDigest = v;
        else if (k == "hmac") { f.hmacHex = v; f.hasHmac = v != "(none)"; }
    }
    return f;
}

} // namespace tetl

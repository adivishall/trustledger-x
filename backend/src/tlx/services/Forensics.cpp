// TrustLedger X — services/Forensics.cpp
#include "tlx/services/Forensics.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/crypto/Merkle.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <algorithm>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <sstream>

namespace tlx {

namespace fs = std::filesystem;
using tetl::json::Value;

const std::vector<AttackDescriptor>& ForensicLab::catalog() {
    static const std::vector<AttackDescriptor> list = {
        {"amount_modification", "Change a transaction amount",
         "Edits amount_minor of a completed transfer directly in the transactions table.",
         "ledger_row_modified (digest committed in the chain differs from the row)"},
        {"encrypted_payload_modification", "Modify encrypted memo ciphertext",
         "Flips bytes inside the AES-256-GCM sealed memo of a transaction.",
         "encrypted_field_tampered (GCM authentication fails) + ledger_row_modified"},
        {"record_deletion", "Delete a historical chain record",
         "Deletes one event from the middle of the hash chain.",
         "sequence_gap + chain_link_broken + witness_divergence"},
        {"timestamp_change", "Back-date an event",
         "Moves an event's timestamp back by one day.", "event_hash_mismatch"},
        {"reordering", "Reorder two events", "Swaps the sequence numbers of two adjacent events.",
         "event_hash_mismatch + chain_link_broken"},
        {"prev_hash_modification", "Modify a previous-record hash", "Overwrites one event's prev_hash link.",
         "chain_link_broken + event_hash_mismatch"},
        {"hash_rewrite", "Rewrite history consistently",
         "Changes an old event's amount and RECOMPUTES every later hash so the local chain is internally valid.",
         "witness_divergence + checkpoint_root_mismatch (local chain checks alone cannot see this)"},
        {"snapshot_rollback", "Restore an older database snapshot",
         "Copies the database, performs more activity that a witness checkpoints, then restores the old copy.",
         "rollback_detected (witness has signed a larger tree)"},
        {"checkpoint_modification", "Tamper with a stored checkpoint",
         "Changes the Merkle root of a locally stored checkpoint.", "checkpoint_signature_invalid"},
        {"compromised_host", "Fully compromised ledger host",
         "Attacker controls the database AND generates a new signing key: rewrites history consistently and re-signs "
         "local checkpoints with a forged witness key.",
         "checkpoint_key_untrusted + witness_divergence (only the independent witness reveals it)"},
    };
    return list;
}

ForensicLab::ForensicLab(Platform& live, std::string sandboxRoot)
    : m_live(live), m_sandboxRoot(std::move(sandboxRoot)), m_incidents(live.store()) {}

namespace {

void exec(Store& s, const std::string& sql) { s.db().exec(sql); }

// An attacker with file access is not stopped by application triggers.
void dropGuards(Store& s) {
    exec(s, "DROP TRIGGER IF EXISTS trg_tlx_chain_no_update; DROP TRIGGER IF EXISTS trg_tlx_chain_no_delete;"
            "DROP TRIGGER IF EXISTS trg_tlx_journal_no_update; DROP TRIGGER IF EXISTS trg_tlx_journal_no_delete;");
}

// Rewrites the chain from `fromSeq` so every hash is internally consistent
// again — what a capable attacker would do after editing an event.
void recomputeChainFrom(Store& s, std::int64_t fromSeq) {
    ChainRepository chain(s);
    const auto events = chain.range(1, std::numeric_limits<std::int64_t>::max());
    std::string prev = ChainEvent::genesisHash();
    for (ChainEvent e : events) {
        if (e.seq >= fromSeq) {
            e.prevHash = prev;
            e.payloadHash = ChainEvent::computePayloadHash(e.payload);
            e.hash = ChainEvent::computeHash(e);
            auto st = s.db().statement("UPDATE tlx_chain SET prev_hash=?2, payload_hash=?3, hash=?4 WHERE seq=?1");
            st.bind(1, e.seq);
            st.bind(2, e.prevHash);
            st.bind(3, e.payloadHash);
            st.bind(4, e.hash);
            st.step();
        }
        prev = e.hash;
    }
}

struct SandboxScenario {
    std::string transferId;          // a completed transfer inside the witnessed range
    std::string transferAccount;
    std::int64_t witnessedSize{0};
    std::int64_t middleSeq{0};
    std::int64_t checkpointAtMs{0};
    std::vector<TimelineEntry> timeline;
};

// Builds realistic activity through the REAL engine (not raw SQL), then
// obtains a witness checkpoint, then adds unwitnessed activity.
SandboxScenario seed(Platform& p) {
    SandboxScenario sc;
    const Clock& clock = p.clock();
    sc.timeline.push_back({clock.nowMillis(), "Sandbox created", "Isolated database, keys and witness created."});
    const std::string actor = "sandbox-operator";
    auto open = [&](const std::string& name) {
        return p.accounts().open(name, Currency::INR, AccountKind::Customer, actor).id();
    };
    const std::string a = open("Sandbox Alice");
    const std::string b = open("Sandbox Bob");
    const std::string c = open("Sandbox Carol");
    auto run = [&](const std::string& kind, const char* amount, const std::string& from, const std::string& to,
                   const std::string& memo) {
        TransactionSpec s;
        s.kind = kind;
        s.amount = Money::parse(amount, Currency::INR);
        s.sourceAccountId = from;
        s.destinationAccountId = to;
        s.memo = memo;
        return p.engine().submit(s, actor).txn;
    };
    run("credit", "25000", "", a, "Salary");
    run("credit", "12000", "", b, "Refund from supplier");
    auto t1 = run("transfer", "4200.50", a, b, "Rent share");
    run("transfer", "1500", b, c, "Dinner");
    run("debit", "800", c, "", "ATM withdrawal");
    sc.transferId = t1->id();
    sc.transferAccount = a;
    const auto cps = p.witnesses().checkpointNow(clock.nowMillis());
    sc.witnessedSize = cps.front().treeSize;
    sc.checkpointAtMs = clock.nowMillis();
    sc.middleSeq = std::max<std::int64_t>(2, sc.witnessedSize / 2);
    sc.timeline.push_back({sc.checkpointAtMs, "Witness checkpoint",
                           "Witness signed the first " + std::to_string(sc.witnessedSize) + " events."});
    run("transfer", "300", c, a, "Shared cab");
    run("credit", "999", "", c, "Cashback");
    sc.timeline.push_back({clock.nowMillis(), "Post-checkpoint activity", "Two more transactions recorded (not yet witnessed)."});
    return sc;
}

} // namespace

Incident ForensicLab::simulate(const std::string& attackType, const std::string& actorId) {
    const auto& cat = catalog();
    const auto desc = std::find_if(cat.begin(), cat.end(), [&](const AttackDescriptor& d) { return d.id == attackType; });
    if (desc == cat.end()) throw ValidationException("Unknown attack type '" + attackType + "'.");

    const std::string sandboxId = randomId("SBX", 5);
    const std::string dir = m_sandboxRoot + "/" + sandboxId;
    PlatformConfig cfg;
    cfg.dataDir = dir;
    cfg.sandbox = true;
    cfg.startScheduler = false;
    cfg.threads = 2;
    cfg.autoCheckpointEvery = 0;
    cfg.orgName = "Forensic sandbox";

    VerificationRun run;
    std::vector<TimelineEntry> timeline;
    std::string reproduction;
    {
        auto sandbox = std::make_unique<Platform>(cfg);
        SandboxScenario sc = seed(*sandbox);
        timeline = sc.timeline;
        Store& s = sandbox->store();
        const std::int64_t attackAt = sandbox->clock().nowMillis();
        std::string what;

        if (attackType == "amount_modification") {
            auto st = s.db().statement("UPDATE tlx_transactions SET amount_minor = amount_minor * 10 WHERE id = ?1");
            st.bind(1, sc.transferId);
            st.step();
            what = "amount of " + sc.transferId + " multiplied by 10";
        } else if (attackType == "encrypted_payload_modification") {
            auto st = s.db().statement("SELECT memo_sealed FROM tlx_transactions WHERE id = ?1");
            st.bind(1, sc.transferId);
            st.stepRow();
            std::string sealed = st.columnText(0);
            const std::size_t pos = sealed.rfind(':') + 1;
            sealed[pos] = sealed[pos] == 'a' ? 'b' : 'a';
            auto up = s.db().statement("UPDATE tlx_transactions SET memo_sealed = ?2 WHERE id = ?1");
            up.bind(1, sc.transferId);
            up.bind(2, sealed);
            up.step();
            what = "ciphertext of the memo of " + sc.transferId + " altered";
        } else if (attackType == "record_deletion") {
            dropGuards(s);
            exec(s, "DELETE FROM tlx_chain WHERE seq = " + std::to_string(sc.middleSeq));
            what = "chain event #" + std::to_string(sc.middleSeq) + " deleted";
        } else if (attackType == "timestamp_change") {
            dropGuards(s);
            exec(s, "UPDATE tlx_chain SET created_at = created_at - 86400000 WHERE seq = " + std::to_string(sc.middleSeq));
            what = "timestamp of event #" + std::to_string(sc.middleSeq) + " moved back 24h";
        } else if (attackType == "reordering") {
            dropGuards(s);
            const std::string a = std::to_string(sc.middleSeq), b = std::to_string(sc.middleSeq + 1);
            exec(s, "UPDATE tlx_chain SET seq = -1 WHERE seq = " + a + "; UPDATE tlx_chain SET seq = " + a +
                        " WHERE seq = " + b + "; UPDATE tlx_chain SET seq = " + b + " WHERE seq = -1;");
            what = "events #" + a + " and #" + b + " swapped";
        } else if (attackType == "prev_hash_modification") {
            dropGuards(s);
            exec(s, "UPDATE tlx_chain SET prev_hash = '" + crypto::sha256Hex("forged") + "' WHERE seq = " +
                        std::to_string(sc.middleSeq));
            what = "prev_hash of event #" + std::to_string(sc.middleSeq) + " overwritten";
        } else if (attackType == "hash_rewrite" || attackType == "compromised_host") {
            dropGuards(s);
            // Edit the amount inside the completion event of the transfer AND
            // the table row, then recompute every hash after it.
            ChainRepository chain(s);
            std::int64_t target = 0;
            for (const ChainEvent& e : chain.forSubject(sc.transferId)) if (e.type == "txn.completed") target = e.seq;
            auto ev = chain.bySeq(target);
            Value payload = tetl::json::parse(ev->payload);
            payload.set("amountMinor", Value(static_cast<std::int64_t>(42050)));
            auto up = s.db().statement("UPDATE tlx_chain SET payload = ?2 WHERE seq = ?1");
            up.bind(1, target);
            up.bind(2, payload.serialize());
            up.step();
            recomputeChainFrom(s, target);
            what = "completion event #" + std::to_string(target) + " rewritten and all later hashes recomputed";
            if (attackType == "compromised_host") {
                // Forge a "witness" key and re-sign every local checkpoint over the forged history.
                const auto forgedKey = crypto::Ed25519KeyPair::generate();
                const auto hashes = chain.hashesUpTo(chain.head()->seq);
                CheckpointRepository cps(s);
                for (Checkpoint cp : cps.recent(100)) {
                    const crypto::MerkleTree tree(std::vector<std::string>(hashes.begin(), hashes.begin() + cp.treeSize));
                    cp.merkleRoot = tree.rootHex();
                    cp.headHash = hashes[static_cast<std::size_t>(cp.treeSize - 1)];
                    cp.witnessPublicKey = forgedKey.publicKeyHex();
                    cp.signature = forgedKey.signHex(cp.signingMessage());
                    cp.checkpointHash = cp.computeCheckpointHash();
                    auto st = s.db().statement(
                        "UPDATE tlx_checkpoints SET merkle_root=?2, head_hash=?3, witness_public_key=?4, signature=?5, "
                        "checkpoint_hash=?6 WHERE id=?1");
                    st.bind(1, cp.id);
                    st.bind(2, cp.merkleRoot);
                    st.bind(3, cp.headHash);
                    st.bind(4, cp.witnessPublicKey);
                    st.bind(5, cp.signature);
                    st.bind(6, cp.checkpointHash);
                    st.step();
                }
                what += "; local checkpoints re-signed with an attacker-generated key";
            }
        } else if (attackType == "snapshot_rollback") {
            exec(s, "PRAGMA wal_checkpoint(TRUNCATE)");
            const std::string db = dir + "/trustledger.sqlite";
            fs::copy_file(db, dir + "/snapshot.sqlite", fs::copy_options::overwrite_existing);
            // More activity, witnessed.
            TransactionSpec spec;
            spec.kind = "credit";
            spec.amount = Money::parse("5000", Currency::INR);
            spec.destinationAccountId = sc.transferAccount;
            sandbox->engine().submit(spec, "sandbox-operator");
            const auto cps = sandbox->witnesses().checkpointNow(sandbox->clock().nowMillis());
            timeline.push_back({sandbox->clock().nowMillis(), "Second witness checkpoint",
                                "Witness signed " + std::to_string(cps.front().treeSize) + " events."});
            sandbox.reset();   // close the database
            fs::remove(db + "-wal");
            fs::remove(db + "-shm");
            fs::copy_file(dir + "/snapshot.sqlite", db, fs::copy_options::overwrite_existing);
            sandbox = std::make_unique<Platform>(cfg);   // "server restarted on the old snapshot"
            what = "database replaced with the snapshot taken before the second checkpoint";
        } else if (attackType == "checkpoint_modification") {
            exec(s, "UPDATE tlx_checkpoints SET merkle_root = '" + crypto::sha256Hex("forged-root") + "'");
            what = "Merkle root of the stored checkpoint replaced";
        }
        timeline.push_back({attackAt, "Tampering applied (simulation)", what});
        run = sandbox->integrity().dryRun("full", actorId);
        timeline.push_back({sandbox->clock().nowMillis(), "Full verification completed",
                            std::to_string(run.findings.size()) + " finding(s); status " + run.status + "."});
        reproduction = "Sandbox " + sandboxId + " at " + dir + ": seeded 3 accounts and 7 transactions via the engine, "
                       "witness checkpoint after event #" + std::to_string(sc.witnessedSize) + ", then: " + what +
                       ". Re-run with: tlx forensic simulate " + attackType;
    }
    Incident inc = buildIncident(run, attackType, true, timeline, reproduction);
    inc.title = desc->title + " (sandbox simulation)";
    m_incidents.put(inc, inc.detectedAtMs);
    return inc;
}

std::optional<Incident> ForensicLab::investigateLive(const std::string& actorId) {
    const VerificationRun run = m_live.integrity().run("full", actorId);
    if (run.status == "valid") return std::nullopt;
    std::vector<TimelineEntry> timeline;
    if (auto cp = CheckpointRepository(m_live.store()).latest()) {
        timeline.push_back({cp->createdAtMs, "Last witnessed checkpoint", "Covers " + std::to_string(cp->treeSize) + " events."});
    }
    timeline.push_back({run.completedAtMs, "Live verification", run.id + " reported " +
                                                                  std::to_string(run.findings.size()) + " finding(s)."});
    Incident inc = buildIncident(run, "live_detection", false, timeline,
                                 "Re-run full verification (" + run.id + ") on the live ledger.");
    inc.title = "Integrity violation detected in the live ledger";
    m_incidents.put(inc, inc.detectedAtMs);
    return inc;
}

Incident ForensicLab::buildIncident(const VerificationRun& run, const std::string& attackType, bool sandbox,
                                    const std::vector<TimelineEntry>& timeline, const std::string& reproduction) const {
    Incident inc;
    inc.id = randomId("INC", 5);
    inc.sandbox = sandbox;
    inc.attackType = attackType;
    inc.status = "open";
    inc.detectedAtMs = run.completedAtMs;
    inc.findings = run.findings;
    inc.integrityStatus = run.status;
    inc.witnessStatus = run.witnessStatus;
    inc.checkpointTreeSize = run.checkpointTreeSize;
    inc.rollbackSuspected = run.rollbackSuspected;
    inc.verificationRunId = sandbox ? "" : run.id;
    inc.timeline = timeline;
    inc.reproduction = reproduction;

    std::set<std::string> txns;
    std::map<std::string, int> categories;
    for (const Finding& f : run.findings) {
        if (f.severity == "info") continue;
        ++categories[f.category];
        if (f.subjectId.rfind("TXN-", 0) == 0) txns.insert(f.subjectId);
        if (f.category == "balance_mismatch") {
            inc.accountImpact.push_back(f.subjectId + ": journal implies " + f.expected + ", stored " + f.actual);
        }
        if (f.category == "ledger_row_modified" || f.category == "journal_mismatch") {
            inc.accountImpact.push_back(f.subjectId + ": signed record no longer matches the table row");
        }
    }
    inc.affectedTransactions.assign(txns.begin(), txns.end());

    // Evidence strength: how independent is the anchor that contradicts the data?
    const bool witnessContradiction = categories.count("witness_divergence") || categories.count("rollback_detected");
    const bool signatureContradiction = categories.count("checkpoint_signature_invalid") ||
                                        categories.count("checkpoint_key_untrusted") ||
                                        categories.count("encrypted_field_tampered");
    const bool chainContradiction = categories.count("event_hash_mismatch") || categories.count("chain_link_broken") ||
                                    categories.count("sequence_gap") || categories.count("payload_modified") ||
                                    categories.count("ledger_row_modified") || categories.count("sequence_reordered") ||
                                    categories.count("checkpoint_root_mismatch");
    if (witnessContradiction) {
        inc.evidenceStrength = "strong";
        inc.evidenceRationale = "A witness signature contradicts the current ledger; legitimate operation never produces "
                                "this disagreement. The finding is only as independent as the witness: one whose key "
                                "and log live on the same machine as the ledger cannot stop an attacker who controls "
                                "that machine.";
    } else if (signatureContradiction) {
        inc.evidenceStrength = "strong";
        inc.evidenceRationale = "A cryptographic signature or authentication tag fails verification.";
    } else if (chainContradiction) {
        inc.evidenceStrength = "moderate";
        inc.evidenceRationale = "Internal hash-chain inconsistency. Proves modification of local records, but an "
                                "attacker who controls the host could have rewritten them consistently (see "
                                "hash_rewrite), so absence of such findings would not prove integrity on its own.";
    } else if (!categories.empty()) {
        inc.evidenceStrength = "weak";
        inc.evidenceRationale = "Only reconciliation or advisory findings; investigate further before concluding.";
    } else {
        inc.evidenceStrength = "none";
        inc.evidenceRationale = "Verification found no integrity violation for this scenario.";
    }

    std::ostringstream summary;
    if (categories.empty()) {
        summary << "No integrity violation was detected.";
    } else {
        summary << "Detected: ";
        bool first = true;
        for (const auto& [cat, n] : categories) {
            summary << (first ? "" : ", ") << cat << " x" << n;
            first = false;
        }
        summary << ". Witness status: " << run.witnessStatus << "."
                << (run.rollbackSuspected ? " Rollback or history replacement suspected." : "");
    }
    inc.summary = summary.str();
    return inc;
}

PagedResult<Incident> ForensicLab::incidents(PageRequest page, const std::string& status, const std::string& scope) const {
    return m_incidents.list(page, status, scope);
}

std::optional<Incident> ForensicLab::incident(const std::string& id) const { return m_incidents.get(id); }

Incident ForensicLab::close(const std::string& id, const std::string& actorId, const std::string& note) {
    auto inc = m_incidents.get(id);
    if (!inc) throw NotFoundException("Incident not found.");
    if (inc->status == "closed") throw StateTransitionException("Incident is already closed.");
    if (note.size() < 5) throw ValidationException("A closing note is required.");
    inc->status = "closed";
    inc->closedBy = actorId;
    inc->closingNote = note;
    inc->timeline.push_back({m_live.clock().nowMillis(), "Closed", note});
    m_incidents.put(*inc, m_live.clock().nowMillis());
    return *inc;
}

std::string ForensicLab::markdownReport(const std::string& id) const {
    const auto inc = m_incidents.get(id);
    if (!inc) throw NotFoundException("Incident not found.");
    std::ostringstream md;
    md << "# Forensic Report " << inc->id << "\n\n"
       << "**" << inc->title << "**  \n"
       << "Scope: " << (inc->sandbox ? "isolated sandbox simulation" : "live ledger") << "  \n"
       << "Scenario: `" << inc->attackType << "`  \n"
       << "Detected: " << isoFromMillis(inc->detectedAtMs) << "  \n"
       << "Integrity status: " << inc->integrityStatus << " · Witness status: " << inc->witnessStatus
       << " · Rollback suspected: " << (inc->rollbackSuspected ? "yes" : "no") << "  \n"
       << "Evidence strength: **" << inc->evidenceStrength << "** — " << inc->evidenceRationale << "\n\n"
       << "## Summary\n\n" << inc->summary << "\n\n## Timeline\n\n";
    for (const auto& t : inc->timeline) md << "- " << isoFromMillis(t.atMs) << " — **" << t.label << "**: " << t.detail << "\n";
    md << "\n## Affected transactions\n\n";
    if (inc->affectedTransactions.empty()) md << "_None identified from the findings._\n";
    for (const auto& t : inc->affectedTransactions) md << "- `" << t << "`\n";
    md << "\n## Account impact\n\n";
    if (inc->accountImpact.empty()) md << "_No balance discrepancy._\n";
    for (const auto& a : inc->accountImpact) md << "- " << a << "\n";
    md << "\n## Findings\n\n| Category | Severity | Seq | Subject | Expected | Actual | Detail |\n|---|---|---|---|---|---|---|\n";
    for (const auto& f : inc->findings) {
        md << "| " << f.category << " | " << f.severity << " | " << f.seq << " | " << f.subjectId << " | `"
           << f.expected.substr(0, 24) << "` | `" << f.actual.substr(0, 24) << "` | " << f.detail << " |\n";
    }
    md << "\n## Reproduction\n\n" << inc->reproduction << "\n\n"
       << "## Limitations\n\nThis report identifies WHAT changed and HOW it was detected. It does not identify who made "
          "the change. Detection of rollback and consistent rewrites depends on at least one witness that the "
          "attacker does not control.\n";
    return md.str();
}

} // namespace tlx

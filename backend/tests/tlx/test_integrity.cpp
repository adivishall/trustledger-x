// TrustLedger X — M3 tests: witnesses, verification strategies, forensics,
// evidence packages, backups, imports and concurrent access.
#include "TestHarness.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Merkle.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/BackupService.h"
#include "tlx/services/EvidenceService.h"
#include "tlx/services/Forensics.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <fstream>
#include <map>
#include <set>
#include <thread>

using namespace tlx;

namespace {
PlatformConfig testConfig(const std::string& tag) {
    PlatformConfig c;
    c.dataDir = tlxtest::tempDir(tag).string();
    c.startScheduler = false;
    c.autoCheckpointEvery = 0;
    c.threads = 4;
    return c;
}

struct Users {
    User op, ap1, ap2;
    std::string tokAp1, tokAp2;
};

Users makeUsers(Platform& p) {
    const char* pw = "test-password-123";
    Users u{p.auth().createUser("operator", "Operator", {Role::Operator}, pw),
            p.auth().createUser("approver1", "Approver One", {Role::Approver}, pw),
            p.auth().createUser("approver2", "Approver Two", {Role::Approver}, pw), "", ""};
    u.tokAp1 = p.auth().login("approver1", pw).token;
    u.tokAp2 = p.auth().login("approver2", pw).token;
    return u;
}

std::string open(Platform& p, const std::string& name, const std::string& actor) {
    return p.accounts().open(name, Currency::INR, AccountKind::Customer, actor).id();
}

std::unique_ptr<FinancialTransaction> run(Platform& p, const std::string& kind, const char* amount, const std::string& from,
                                          const std::string& to, const std::string& actor) {
    TransactionSpec s;
    s.kind = kind;
    s.amount = Money::parse(amount, Currency::INR);
    s.sourceAccountId = from;
    s.destinationAccountId = to;
    s.memo = "test memo";
    return p.engine().submit(s, actor).txn;
}

bool hasCategory(const std::vector<Finding>& fs, const std::string& c) {
    for (const auto& f : fs) if (f.category == c) return true;
    return false;
}
} // namespace

TLX_TEST(witness_refuses_rollback_fork_and_rewritten_history) {
    const auto dir = tlxtest::tempDir("witness");
    DirectoryWitness w("w1", (dir / "w1").string());
    std::vector<std::string> leaves;
    for (int i = 0; i < 12; ++i) leaves.push_back(crypto::sha256Hex("e" + std::to_string(i)));
    const crypto::MerkleTree tree(leaves);
    CheckpointRequest r1{8, leaves[7], tree.rootHex(8), 1000, {}};
    const Checkpoint c1 = w.cosign(r1);
    CHECK(c1.signatureValid());
    CheckpointRequest r2{12, leaves[11], tree.rootHex(12), 2000, tree.consistencyProof(8, 12)};
    const Checkpoint c2 = w.cosign(r2);
    CHECK_EQ(c2.previousCheckpointHash, c1.checkpointHash);   // checkpoints are chained
    CHECK_THROWS_AS(w.cosign(CheckpointRequest{10, leaves[9], tree.rootHex(10), 3000, {}}), IntegrityException);  // rollback
    CheckpointRequest fork{12, leaves[11], crypto::sha256Hex("other"), 3000, {}};
    CHECK_THROWS_AS(w.cosign(fork), IntegrityException);                                                          // fork
    auto rewritten = leaves;
    rewritten[2] = crypto::sha256Hex("rewritten");
    rewritten.push_back(crypto::sha256Hex("e12"));
    const crypto::MerkleTree bad(rewritten);
    CHECK_THROWS_AS(w.cosign(CheckpointRequest{13, rewritten[12], bad.rootHex(), 4000, bad.consistencyProof(12, 13)}),
                    IntegrityException);                                                                           // rewrite
    CHECK_EQ(w.history().size(), std::size_t{2});
    DirectoryWitness reopened("w1", (dir / "w1").string());                                                       // key persisted
    CHECK_EQ(reopened.publicKeyHex(), w.publicKeyHex());
}

TLX_TEST(parallel_chain_verification_matches_sequential) {
    std::vector<ChainEvent> events;
    std::string prev = ChainEvent::genesisHash();
    for (int i = 1; i <= 6000; ++i) {
        ChainEvent e;
        e.seq = i;
        e.eventId = "E" + std::to_string(i);
        e.type = "test";
        e.subjectId = "S";
        e.payload = "{\"i\":" + std::to_string(i) + "}";
        e.payloadHash = ChainEvent::computePayloadHash(e.payload);
        e.prevHash = prev;
        e.createdAtMs = i;
        e.hash = ChainEvent::computeHash(e);
        prev = e.hash;
        events.push_back(e);
    }
    ThreadPool pool(4);
    std::int64_t threads = 0;
    CHECK(verifyChainEvents(events, 1, ChainEvent::genesisHash(), &pool, threads).empty());
    CHECK(threads > 1);
    events[3100].payload = "{\"i\":999999}";                  // payload edit
    events[1500].createdAtMs += 1;                             // metadata edit
    events.erase(events.begin() + 4500);                       // deletion (seq gap)
    std::int64_t t2 = 0, t3 = 0;
    const auto parallel = verifyChainEvents(events, 1, ChainEvent::genesisHash(), &pool, t2);
    const auto sequential = verifyChainEvents(events, 1, ChainEvent::genesisHash(), nullptr, t3);
    CHECK_EQ(t3, 1);
    CHECK(hasCategory(parallel, "payload_modified"));
    CHECK(hasCategory(parallel, "event_hash_mismatch"));
    CHECK(hasCategory(parallel, "sequence_gap"));
    CHECK_EQ(parallel.size(), sequential.size());               // same answer either way
}

TLX_TEST(full_and_incremental_verification_on_clean_ledger) {
    Platform p(testConfig("verify"));
    const auto u = makeUsers(p);
    const auto a = open(p, "Alice", u.op.id());
    const auto b = open(p, "Bob", u.op.id());
    run(p, "credit", "1000", "", a, u.op.id());
    run(p, "transfer", "250", a, b, u.op.id());
    auto full = p.integrity().run("full", "test");
    CHECK_EQ(full.status, std::string("valid"));
    CHECK_EQ(full.witnessStatus, std::string("no_witness_checkpoint"));
    p.witnesses().checkpointNow(p.clock().nowMillis());
    run(p, "debit", "100", b, "", u.op.id());
    auto inc = p.integrity().run("incremental", "test");
    CHECK_EQ(inc.status, std::string("valid"));
    CHECK(inc.fromSeq > 1);                                     // only post-checkpoint events re-hashed
    CHECK(inc.eventsChecked < full.eventsChecked + 2);
    full = p.integrity().run("full", "test");
    CHECK_EQ(full.status, std::string("valid"));
    CHECK_EQ(full.witnessStatus, std::string("consistent"));
    CHECK(p.integrity().history(PageRequest{1, 10}).total >= 3);
    CHECK_EQ(p.reconciliation().reconcile(0).status, std::string("balanced"));
}

TLX_TEST(forensic_simulations_detect_every_attack_in_sandbox) {
    Platform live(testConfig("forensics"));
    const auto liveChainBefore = ChainRepository(live.store()).count();
    std::map<std::string, std::vector<std::string>> expected = {
        {"amount_modification", {"ledger_row_modified"}},
        {"encrypted_payload_modification", {"encrypted_field_tampered", "ledger_row_modified"}},
        {"record_deletion", {"sequence_gap", "witness_divergence"}},
        {"timestamp_change", {"event_hash_mismatch"}},
        {"reordering", {"event_hash_mismatch", "chain_link_broken"}},
        {"prev_hash_modification", {"chain_link_broken"}},
        {"hash_rewrite", {"witness_divergence", "checkpoint_root_mismatch"}},
        {"snapshot_rollback", {"rollback_detected"}},
        {"checkpoint_modification", {"checkpoint_signature_invalid"}},
        {"compromised_host", {"checkpoint_key_untrusted", "witness_divergence"}},
    };
    CHECK_EQ(ForensicLab::catalog().size(), expected.size());
    for (const auto& [attack, categories] : expected) {
        const Incident inc = live.forensics().simulate(attack, "auditor");
        bool all = true;
        for (const auto& c : categories) {
            if (!hasCategory(inc.findings, c)) {
                all = false;
                std::cout << "    missing " << c << " for " << attack << ": " << inc.summary << "\n";
            }
        }
        CHECK(all);
        CHECK(inc.sandbox);
        CHECK_EQ(inc.integrityStatus, std::string("invalid"));
        CHECK(inc.timeline.size() >= 4);
        CHECK(!inc.reproduction.empty());
        if (attack == "hash_rewrite") {
            // The consistent rewrite is INVISIBLE to local chain checks; only the
            // independent witness reveals it.
            CHECK(!hasCategory(inc.findings, "event_hash_mismatch"));
            CHECK(!hasCategory(inc.findings, "chain_link_broken"));
            CHECK_EQ(inc.evidenceStrength, std::string("strong"));
        }
        if (attack == "snapshot_rollback") CHECK(inc.rollbackSuspected);
        if (attack == "amount_modification") CHECK(!inc.affectedTransactions.empty());
    }
    // The live ledger was never touched by the simulations.
    CHECK_EQ(ChainRepository(live.store()).count(), liveChainBefore);
    CHECK_EQ(live.integrity().run("full", "test").status, std::string("valid"));
    CHECK_EQ(live.forensics().incidents(PageRequest{1, 50}, "open", "sandbox").total, 10);
    const auto anyId = live.forensics().incidents(PageRequest{1, 1}, "", "").items.front().id;
    CHECK(live.forensics().markdownReport(anyId).find("## Timeline") != std::string::npos);
    CHECK_EQ(live.forensics().close(anyId, "auditor", "Simulation reviewed").status, std::string("closed"));
}

TLX_TEST(live_tampering_is_investigated_without_modifying_data) {
    Platform p(testConfig("live-tamper"));
    const auto u = makeUsers(p);
    const auto a = open(p, "Alice", u.op.id());
    auto t = run(p, "credit", "1000", "", a, u.op.id());
    CHECK(!p.forensics().investigateLive("auditor").has_value());   // clean -> no incident
    p.store().db().exec("UPDATE tlx_accounts SET balance_minor = balance_minor + 500000 WHERE id = '" + a + "'");
    const auto inc = p.forensics().investigateLive("auditor");
    CHECK(inc.has_value());
    CHECK(!inc->sandbox);
    CHECK(hasCategory(inc->findings, "balance_mismatch"));
    CHECK(hasCategory(inc->findings, "ledger_unbalanced"));
    CHECK(!inc->accountImpact.empty());
}

TLX_TEST(evidence_package_independent_verification) {
    Platform p(testConfig("evidence"));
    const auto u = makeUsers(p);
    const auto treasury = open(p, "Treasury", u.op.id());
    const auto vendor = open(p, "Vendor", u.op.id());
    run(p, "credit", "40000", "", treasury, u.op.id());
    run(p, "credit", "40000", "", treasury, u.op.id());
    auto big = run(p, "transfer", "60000", treasury, vendor, u.op.id());
    auto signer = [&](const std::string& tok) {
        return [&p, tok](const std::string& m, std::string& pub) { return p.auth().sign(tok, m, pub); };
    };
    p.engine().decide(big->id(), u.ap1, ApprovalDecision::Approve, "", signer(u.tokAp1));
    p.engine().decide(big->id(), u.ap2, ApprovalDecision::Approve, "", signer(u.tokAp2));
    p.engine().execute(big->id(), u.op.id());
    run(p, "debit", "10", vendor, "", u.op.id());               // more events after it

    const std::string pkg = p.evidence().exportPackage(big->id(), "auditor");
    CHECK(pkg.find("test memo") == std::string::npos);           // memo not disclosed
    const auto anchors = p.evidence().defaultAnchors();
    const auto ok = EvidenceVerifier::verify(pkg, anchors);
    for (const auto& c : ok.checks) if (!c.passed) std::cout << "    check failed: " << c.name << " " << c.detail << "\n";
    CHECK_EQ(ok.status, std::string("VERIFIED"));
    CHECK_EQ(EvidenceVerifier::verify(pkg, {}).status, std::string("VERIFIED_UNPINNED"));
    EvidenceTrustAnchors wrong;
    wrong.witnessKeys.insert(crypto::Ed25519KeyPair::generate().publicKeyHex());
    wrong.organizationKeys = anchors.organizationKeys;
    CHECK_EQ(EvidenceVerifier::verify(pkg, wrong).status, std::string("FAILED"));

    // Tampering with the package is detected even though it stays valid JSON.
    auto tampered = pkg;
    const auto pos = tampered.find("\"amountMinor\":6000000");
    CHECK(pos != std::string::npos);
    tampered.replace(pos, 21, "\"amountMinor\":6000001");
    CHECK_EQ(EvidenceVerifier::verify(tampered, anchors).status, std::string("FAILED"));
    tetl::json::Value doc = tetl::json::parse(pkg);
    doc.set("approvals", tetl::json::Value::array());           // "missing evidence"
    const auto missing = EvidenceVerifier::verify(doc.serialize(), anchors);
    CHECK_EQ(missing.status, std::string("FAILED"));
    bool quorumFailed = false;
    for (const auto& c : missing.checks) if (c.name == "approval_quorum" && !c.passed) quorumFailed = true;
    CHECK(quorumFailed);
    CHECK_EQ(EvidenceVerifier::verify("{not json", anchors).status, std::string("FAILED"));
    // Evidence-package strategy + parallel batch verification.
    const auto vr = p.integrity().runWith(EvidencePackageVerification(pkg, anchors), "auditor");
    CHECK_EQ(vr.status, std::string("valid"));
    const auto batch = p.evidence().verifyBatch({pkg, tampered, pkg}, anchors, p.pool());
    CHECK(batch[0].passed() && !batch[1].passed() && batch[2].passed());
    const auto file = p.evidence().exportToFile(big->id(), "auditor", p.config().dataDir + "/exports");
    CHECK(std::filesystem::exists(file));
    CHECK_THROWS_AS(p.evidence().exportPackage("TXN-missing", "auditor"), NotFoundException);
}

TLX_TEST(encrypted_backups_and_csv_imports) {
    Platform p(testConfig("backup"));
    const auto u = makeUsers(p);
    const auto a = open(p, "Alice", u.op.id());
    const auto b = open(p, "Bob", u.op.id());
    run(p, "credit", "500", "", a, u.op.id());
    const auto info = p.backups().createBackup();
    CHECK(info.chainHeadSeq > 0);
    CHECK_EQ(p.backups().verifyBackup(info.path).plaintextSha256, info.plaintextSha256);
    const std::string restored = p.config().dataDir + "/restored.sqlite";
    p.backups().restoreTo(info.path, restored);
    CHECK(std::filesystem::exists(restored));
    CHECK_THROWS_AS(p.backups().restoreTo(info.path, restored), ValidationException);   // never overwrite
    // Corrupt one byte of ciphertext -> rejected.
    {
        std::fstream f(info.path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(-5, std::ios::end);
        f.put('X');
    }
    CHECK_THROWS_AS(p.backups().verifyBackup(info.path), CryptographicException);
    // CSV import.
    const std::string good = "type,amount,currency,source,destination,memo,idempotencyKey\n"
                             "credit,100.00,INR,," + a + ",\"Opening, with comma\",r1\n"
                             "transfer,50,INR," + a + "," + b + ",split,r2\n";
    const std::string bad = good + "transfer,1.234,INR," + a + "," + b + ",bad precision,r3\nteleport,1,INR,,,x,r4\n";
    const auto rejected = p.backups().importCsv(bad, u.op.id(), "all_or_nothing");
    CHECK(!rejected.committed);
    CHECK_EQ(rejected.rejected, std::size_t{2});
    CHECK_EQ(rejected.imported, std::size_t{0});
    const auto partial = p.backups().importCsv(bad, u.op.id(), "best_effort");
    CHECK_EQ(partial.imported, std::size_t{2});
    CHECK_EQ(partial.rejected, std::size_t{2});
    const auto again = p.backups().importCsv(good, u.op.id(), "all_or_nothing");
    CHECK_EQ(again.results[0].message, std::string("already imported (idempotent)"));
    CHECK_EQ(AccountRepository(p.store()).find(b)->balance().minorUnits(), 5000);
    const auto report = p.backups().writeAuditReport("auditor");
    CHECK(std::filesystem::exists(report));
}

TLX_TEST(concurrent_requests_preserve_financial_invariants) {
    Platform p(testConfig("concurrency"));
    const auto u = makeUsers(p);
    std::vector<std::string> accts;
    for (int i = 0; i < 4; ++i) accts.push_back(open(p, "Acct" + std::to_string(i), u.op.id()));
    for (const auto& a : accts) run(p, "credit", "1000", "", a, u.op.id());
    std::atomic<int> completed{0}, failed{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 25; ++i) {
                const auto& from = accts[(t + i) % 4];
                const auto& to = accts[(t + i + 1) % 4];
                std::lock_guard<std::mutex> lock(p.mutex());   // same contract as the HTTP layer
                auto r = run(p, "transfer", "90", from, to, u.op.id());
                (r->state() == TransactionState::Completed ? completed : failed).fetch_add(1);
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK_EQ(completed.load() + failed.load(), 200);
    std::int64_t total = 0;
    for (const auto& a : accts) total += AccountRepository(p.store()).find(a)->balance().minorUnits();
    CHECK_EQ(total, 4 * 100000);                                  // money neither created nor destroyed
    CHECK_EQ(p.reconciliation().reconcile(0).status, std::string("balanced"));
    CHECK_EQ(p.integrity().run("full", "test").status, std::string("valid"));
}

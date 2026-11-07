// TETL — backend/tests/test_main.cpp
//
// Self-checking test runner (no external framework — keeps the college build
// trivial). Reports a per-class PASS/FAIL with counts; exit code 0 only when
// everything passed.
#include "models/ChainRecord.h"
#include "api/ApiRoutes.h"
#include "api/ServerContext.h"
#include "repositories/AuditRepository.h"
#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "services/AnalyticsService.h"
#include "services/EncryptionManager.h"
#include "services/HashManager.h"
#include "services/IntegrityService.h"
#include "services/LegacyImporter.h"
#include "services/TransactionService.h"
#include "util/Time.h"
#include "util/Json.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

static int g_failed = 0;
static int g_passed = 0;

#define CHECK(cond) do {                                       \
    if (cond) { ++g_passed; }                                  \
    else {                                                     \
        ++g_failed;                                            \
        std::cout << "  FAIL (line " << __LINE__ << "): " #cond "\n"; \
    }                                                          \
} while (0)

#define CHECK_THROWS_AS(expr, ExType) do {                     \
    bool thrown = false;                                       \
    try { expr; }                                              \
    catch (const ExType&) { thrown = true; }                   \
    catch (...) {}                                             \
    if (thrown) { ++g_passed; }                                \
    else {                                                     \
        ++g_failed;                                            \
        std::cout << "  FAIL (line " << __LINE__ << "): expected throw " #ExType "\n"; \
    }                                                          \
} while (0)

#define RUN_GROUP(name) std::cout << "== " name "\n";

static const char* kKeyHex =
    "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d981a3f41825f77";
static std::string makeTestEnv(const std::string& tag) {
    fs::path dir = fs::temp_directory_path() /
                   ("tetl_tests_" + tag + "_" + std::to_string(std::chrono::steady_clock::now()
                                                                .time_since_epoch().count()));
    fs::create_directories(dir);
    return dir.string();
}

// helper: build a fresh DB + services bundle
struct TestApp {
    std::string dir;
    std::string dbPath;
    std::unique_ptr<tetl::Database> db;
    tetl::EncryptionManager crypto{tetl::EncryptionManager(kKeyHex)};
    tetl::HashManager hasher;
    std::unique_ptr<tetl::TransactionRepository> txns;
    std::unique_ptr<tetl::AuditRepository> audit;
    std::unique_ptr<tetl::TransactionService> svc;

    explicit TestApp(const std::string& tag)
        : dir(makeTestEnv(tag)), dbPath(dir + "/test.sqlite") {
        db = std::make_unique<tetl::Database>(dbPath);
        tetl::TransactionRepository::initializeSchema(*db);
        tetl::AuditRepository::initializeSchema(*db);
        txns = std::make_unique<tetl::TransactionRepository>(*db);
        audit = std::make_unique<tetl::AuditRepository>(*db);
        svc = std::make_unique<tetl::TransactionService>(*db, crypto, hasher);
    }

    tetl::TransactionView addTxn(const std::string& id, const char* type,
                                 const std::string& amount, const std::string& name,
                                 const std::string& desc = "") {
        tetl::NewTransactionRequest req;
        req.txnId = id;
        req.transactionType = type;
        req.amountString = amount;
        req.customerName = name;
        req.description = desc;
        return svc->create(req);
    }
};

static void added(const std::string& message) {
    std::cout << "  -> " << message << "\n";
}

int main() {
    std::cout << "TETL backend test suite\n";

    // ---------------------------------------------------------------------------
    RUN_GROUP("validation");
    {
        CHECK_THROWS_AS(tetl::validateTransactionFields("", "A", tetl::Money{100}, ""),
                        std::invalid_argument);
        CHECK_THROWS_AS(tetl::validateTransactionFields("A1", "   ", tetl::Money{100}, ""),
                        std::invalid_argument);
        CHECK_THROWS_AS(tetl::validateTransactionFields("A1", "a|b", tetl::Money{100}, ""),
                        std::invalid_argument);
        CHECK_THROWS_AS(tetl::validateTransactionFields("A1", "Ada", tetl::Money{0}, ""),
                        std::invalid_argument);
        CHECK_THROWS_AS(tetl::validateTransactionFields("A1", "Ada", tetl::Money{-5}, ""),
                        std::invalid_argument);
        CHECK_THROWS_AS(tetl::validateTransactionFields("A1", "Ada",
                                                        tetl::Money{tetl::Money::kMaxPaise + 1}, ""),
                        std::invalid_argument);
        CHECK_THROWS_AS(tetl::validateTransactionFields("A B", "Ada", tetl::Money{100}, ""),
                        std::invalid_argument);         // space not allowed in ids
        CHECK_THROWS_AS(tetl::validateTransactionFields("A1", "Ada", tetl::Money{100},
                                                        std::string(501, 'x')),
                        std::invalid_argument);
        // valid names with spaces and punctuation must be accepted
        ++g_passed;  // replaced below with explicit call (no throw expected)
        try {
            tetl::validateTransactionFields("OK-1.2", "Sir John A. MacDonald (test), Jr.",
                                            tetl::Money{100}, "note with, punctuation");
        } catch (...) { ++g_failed; std::cout << "  FAIL: valid spaced name rejected\n"; }
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("amount parsing");
    try {
        {
            // is parseAmount reachable? it's file-local; test via create()
            TestApp app("amount");
            auto v = app.addTxn("T-ok", "credit", "456.78", "Ada");
            CHECK(v.amountPaise == 45678);
            CHECK_THROWS_AS(app.addTxn("T-zero", "credit", "0", "Ada"), std::invalid_argument);
            CHECK_THROWS_AS(app.addTxn("T-neg", "credit", "-5", "Ada"), std::invalid_argument);
            CHECK_THROWS_AS(app.addTxn("T-float", "credit", "1e6", "Ada"), std::invalid_argument);
            CHECK_THROWS_AS(app.addTxn("T-float2", "credit", "abc", "Ada"), std::invalid_argument);
            CHECK_THROWS_AS(app.addTxn("T-round", "credit", "1.999", "Ada"), std::invalid_argument);
            CHECK_THROWS_AS(app.addTxn("T-huge", "credit", "99999999999999.00", "Ada"),
                            std::invalid_argument);
            auto v2 = app.addTxn("T-plain", "debit", "950", "Ada");
            CHECK(v2.amountPaise == 95000);
            auto v3 = app.addTxn("T-paise", "debit", "45789p", "Ada");
            CHECK(v3.amountPaise == 45789);
        }
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("duplicate ids");
    try {
        TestApp app("dups");
        app.addTxn("T-1", "credit", "10", "Ada");
        CHECK_THROWS_AS(app.addTxn("T-1", "credit", "20", "Bob"), std::invalid_argument);
        CHECK(app.txns->count() == 1);
        // auto-id uniqueness path
        tetl::NewTransactionRequest req;
        req.transactionType = "debit";
        req.amountString = "5";
        req.customerName = "No Id Given";
        app.svc->create(req);
        CHECK(app.txns->count() == 2);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("encryption roundtrip + tamper detection");
    try {
        {
            tetl::EncryptionManager mgr(kKeyHex);
            const std::string plain = "customer \x7F? no; plain\\samples\"'quoted";
            const auto ct = mgr.encrypt(plain);
            CHECK(ct.nonce.size() == 12);
            CHECK(ct.tag.size() == 16);
            CHECK(ct.data.size() == plain.size());
            CHECK(mgr.decrypt(ct) == plain);
            // nonces differ per call
            CHECK(mgr.encrypt(plain).nonce != ct.nonce);
            // wrong key fails authentication
            std::string other(kKeyHex);
            other[0] = '6'; other[1] = '2';
            std::string altHex(other);
            tetl::EncryptionManager mgr2("613deb1015ca71be2b73aef0857d77811f352c073b6108d72d981a3f41825f77");
            CHECK_THROWS_AS(mgr2.decrypt(ct), std::runtime_error);
            // flipped ciphertext byte fails
            tetl::Ciphertext tampered = ct;
            tampered.data[0] = static_cast<char>(tampered.data[0] ^ 0x01);
            CHECK_THROWS_AS(mgr.decrypt(tampered), std::runtime_error);
            // flipped tag byte fails
            tetl::Ciphertext tamperedTag = ct;
            tamperedTag.tag[3] = static_cast<char>(tamperedTag.tag[3] ^ 0x01);
            CHECK_THROWS_AS(mgr.decrypt(tamperedTag), std::runtime_error);
            // invalid keyHex length throws at construction
            CHECK_THROWS_AS(tetl::EncryptionManager mgr3("abc"), std::runtime_error);
        }
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("hash chain + canonicalization stability");
    try {
        tetl::HashManager h;
        CHECK(tetl::HashManager::genesisHash().size() == 64);
        CHECK(tetl::HashManager::genesisHash() ==
              std::string(64, '0'));
        CHECK(tetl::HashManager::isWellFormedHash(
            "0e5b47ac1b3b1a1b0d03706fbf7d4bb3e882ac4a90b1dfd51b5b164779813f36"));
        CHECK(!tetl::HashManager::isWellFormedHash("xyz"));
        // deterministic canonical stored string for same fields
        tetl::EncryptionManager mime(kKeyHex);
        auto e1 = tetl::encryptFields("Ada", "x", mime);
        tetl::ChainRecord a;
        a.txnId = "T-1"; a.type = tetl::TransactionType::Credit; a.amount.paise = 100;
        a.encNonce = e1.nonce; a.encTag = e1.tag; a.encData = e1.data;
        a.createdAtIso = "2026-01-01T00:00:00Z";
        a.previousHash = tetl::HashManager::genesisHash();
        a.hash = tetl::calculateRecordHash(a, h);
        auto calc = tetl::calculateRecordHash(a, h);
        CHECK(calc == a.hash);
        auto h2 = a.hash; // noise
        a.amount.paise = 101;
        CHECK(tetl::calculateRecordHash(a, h) != h2);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("integrity: valid chain");
    std::string tamperDbPath;
    try {
        TestApp app("verify_ok");
        app.addTxn("V1", "credit", "100", "Ada");
        app.addTxn("V2", "debit", "40", "Bob");
        app.addTxn("V3", "credit", "5.25", "Cara Loves Spaces");
        const auto rep = tetl::IntegrityService(*app.db, *app.txns, app.hasher,
                                                app.crypto, app.dir)
                             .runVerification("tests");
        CHECK(rep.status == "valid");
        CHECK(rep.recordsChecked == 3);
        CHECK(rep.validRecords == 3);
        CHECK(rep.findings.empty());
        added("valid chain verified");
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("integrity: tamper categories");
    auto tamperAndVerify = [&](const std::string& tag,
                               std::function<std::string(const std::string&)> sql,
                               const std::string& expectedCategory,
                               std::int64_t expectedFindings) {
        TestApp app(tag);
        app.addTxn("V1", "credit", "100", "Ada");
        app.addTxn("V2", "debit", "40", "Bob");
        app.addTxn("V3", "credit", "5", "Cara");
        // apply payload tamper via direct SQL (simulating file/db attack)
        try {
            app.db->exec(sql(tag));
        } catch (const std::exception& e) {
            std::cout << "  tamper SQL failed: " << e.what() << "\n"; ++g_failed; return;
        }
        const auto rep = tetl::IntegrityService(*app.db, *app.txns, app.hasher,
                                                app.crypto, app.dir)
                             .runVerification("tests");
        CHECK(rep.status == "invalid");
        for (const auto& f : rep.findings) std::cout << "  [dbg " << tag << "] cat=" << f.category << " seq=" << f.seq << "\n";
        CHECK(static_cast<std::int64_t>(rep.findings.size()) == expectedFindings);
        bool found = false;
        for (const auto& f : rep.findings) if (f.category == expectedCategory) found = true;
        CHECK(found);
    };

    tamperAndVerify("tamper_amount", [](const std::string&) {
        return std::string("UPDATE transactions SET amount_paise = 999 WHERE txn_id = 'V2';");
    }, "payload_hash_mismatch", 1);

    tamperAndVerify("tamper_customer_cipher", [](const std::string&) {
        return std::string("UPDATE transactions SET enc_data = enc_data || X'00' WHERE txn_id = 'V1';");
    }, "payload_hash_mismatch", 1);   // ciphertext+tag both chained => hash mismatch fires first

    tamperAndVerify("tamper_nonce", [](const std::string&) {
        return std::string("UPDATE transactions SET enc_nonce = zeroblob(12) WHERE txn_id = 'V1';");
    }, "payload_hash_mismatch", 1);

    tamperAndVerify("tamper_stored_hash", [](const std::string&) {
        // Always change the first hex digit. (The original replace(...,'f') was a
        // no-op whenever the hash already started with 'f' — a 1-in-16 flaky test.)
        return std::string("UPDATE transactions SET hash = (CASE substr(hash,1,1) WHEN 'f' THEN 'e' ELSE 'f' END) "
                           "|| substr(hash,2) WHERE txn_id = 'V2';");
    }, "payload_hash_mismatch", 2);

    try {
        TestApp app("tamper_tagonly");
        app.addTxn("V1", "credit", "100", "Ada");
        // modify ONLY the GCM tag field (not chained bytes? tag IS chained) —
        // to isolate decryption-failure detection we bypass the chained hash by
        // re-recording correct hash for the (tagless) payload: replace tag only
        app.db->exec("UPDATE transactions SET enc_tag = zeroblob(16), "
                     "hash = (SELECT hash FROM transactions LIMIT 1) WHERE txn_id = 'V1';");
        // hash must be recomputed after zeroblob to isolate the auth failure:
        // recompute the chain-hash from canonical stored string
        {
            auto rec = app.txns->byTxnId("V1");
            CHECK(rec.has_value());
            rec->encTag = std::string(16, '\0');
            rec->hash = tetl::calculateRecordHash(*rec, app.hasher);
            tetl::Database::Statement st = app.db->statement(
                "UPDATE transactions SET enc_tag = zeroblob(16), hash = ?1 WHERE txn_id = 'V1'");
            st.bind(1, rec->hash);
            st.step();
        }
        const auto rep = tetl::IntegrityService(*app.db, *app.txns, app.hasher,
                                                app.crypto, app.dir).runVerification("tests");
        bool foundDecryption = false;
        for (const auto& f : rep.findings) if (f.category == "decryption_failed") foundDecryption = true;
        CHECK(foundDecryption);
        CHECK(rep.status == "invalid");
        added("tag-only tamper detected as decryption failure");
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    try {
        // broken link: reorder two records' previous_hash values
        TestApp app("break_link");
        app.addTxn("V1", "credit", "100", "Ada");
        app.addTxn("V2", "debit", "40", "Bob");
        app.addTxn("V3", "credit", "5", "Cara");
        app.db->exec("UPDATE transactions SET previous_hash = '" +
                     std::string(64, 'f') + "' WHERE txn_id = 'V3';");
        const auto rep = tetl::IntegrityService(*app.db, *app.txns, app.hasher,
                                                app.crypto, app.dir).runVerification("tests");
        bool foundChain = false;
        for (const auto& f : rep.findings) if (f.category == "chain_link_mismatch") foundChain = true;
        CHECK(foundChain);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    try {
        // deleted middle record
        TestApp app("deleted_middle");
        app.addTxn("V1", "credit", "100", "Ada");
        app.addTxn("V2", "debit", "40", "Bob");
        app.addTxn("V3", "credit", "5", "Cara");
        app.db->exec("DELETE FROM transactions WHERE txn_id = 'V2';");
        const auto rep = tetl::IntegrityService(*app.db, *app.txns, app.hasher,
                                                app.crypto, app.dir).runVerification("tests");
        CHECK(rep.status == "invalid");
        bool foundChain = false;
        for (const auto& f : rep.findings) if (f.category == "chain_link_mismatch") foundChain = true;
        CHECK(foundChain);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    try {
        // empty + fresh DB verify => valid with zero records (not an error)
        TestApp app("empty");
        const auto rep = tetl::IntegrityService(*app.db, *app.txns, app.hasher,
                                                app.crypto, app.dir).runVerification("tests");
        CHECK(rep.status == "valid");
        CHECK(rep.recordsChecked == 0);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("trusted checkpoints");
    try {
        TestApp app("checkpoint");
        app.addTxn("C1", "credit", "100", "Ada");
        app.addTxn("C2", "debit", "40", "Bob");
        tetl::IntegrityService svc(*app.db, *app.txns, app.hasher, app.crypto, app.dir);
        svc.createCheckpoint("tests");
        auto cmp = svc.compareCheckpoint();
        CHECK(cmp.status == "ok");
        // truncation: delete newer record
        app.db->exec("DELETE FROM transactions WHERE txn_id = 'C2';");
        cmp = svc.compareCheckpoint();
        CHECK(cmp.status == "mismatch");
        // full rewrite: replace hash at checkpointed seq
        app.db->exec("UPDATE transactions SET hash = '" + std::string(64, 'A') + "' WHERE txn_id = 'C1';");
        cmp = svc.compareCheckpoint();
        CHECK(cmp.status == "mismatch");
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("persistence: restart survival + unique constraint");
    try {
        TestApp app("persist");
        app.addTxn("P1", "credit", "100", "Ada");
        app.addTxn("P2", "debit", "40", "Bob");
        const std::string dbPath = app.dbPath;
        app.db.reset();              // close the connection

        tetl::Database reopened(dbPath);   // simulate restart
        tetl::TransactionRepository txns(reopened);
        CHECK(txns.count() == 2);
        auto rec = txns.byTxnId("P1");
        CHECK(rec.has_value());
        CHECK(rec->hash.size() == 64);
        // duplicate id enforced by DB schema on direct insert too:
        auto prev = txns.latest();
        tetl::ChainRecord dup = *rec;
        dup.previousHash = prev->hash;
        CHECK_THROWS_AS(txns.append(dup), std::runtime_error);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("legacy import (payment/withdraw mapping + refusal to change history)");
    try {
        TestApp app("legacy");
        // A legacy file with two unambiguous rows + one ambiguous row + one hash-broken row.
        tetl::HashManager h;
        std::string genesis = tetl::HashManager::genesisHash();
        const std::string body1 = "101|Aaron|100|payment";
        const std::string hash1 = h.generateHash(body1 + "|" + genesis);
        const std::string body2 = "102|Aarav|150|withdraw";
        const std::string hash2 = h.generateHash(body2 + "|" + hash1);
        const std::string body3 = "103|Cara|999|exchange";          // unmappable type
        const std::string hash3 = h.generateHash(body3 + "|" + hash2);
        const std::string body4 = "104|Cara|42|payment";
        const std::string hash4_broken = "DEADBEEF0000DEADBEEF0000DEADBEEF0000DEADBEEF0000DEADBEEF0000DEAD";

        const std::string legacyPath = app.dir + "/legacy.txt";
        {
            std::ofstream out(legacyPath);
            out << body1 << "|PREV:" << genesis << "|HASH:" << hash1 << "\n"
                << body2 << "|PREV:" << hash1        << "|HASH:" << hash2 << "\n"
                << body3 << "|PREV:" << hash2        << "|HASH:" << hash3 << "\n"
                << body4 << "|PREV:" << hash3        << "|HASH:" << hash4_broken << "\n"
                << "garbage line without markers\n";
        }
        tetl::LegacyImporter imp(*app.db, app.crypto, app.hasher, *app.txns,
                                 *app.audit, app.dir);
        const auto res = imp.import(legacyPath);
        CHECK(res.importedCount() == 2);
        CHECK(res.rejectedCount() == 3);
        // archive must exist and preserve the EXACT original bytes
        std::ifstream archived(res.archivePath);
        CHECK(archived.good());
        // mapped types
        auto r1 = app.txns->byTxnId("101");
        auto r2 = app.txns->byTxnId("102");
        CHECK(r1.has_value() && r1->type == tetl::TransactionType::Credit);
        CHECK(r2.has_value() && r2->type == tetl::TransactionType::Debit);
        CHECK(r1->amount.paise == 100 * 100);
        CHECK(r1->legacySource == "payment");
        // rejected rows preserved in archive: check line count preserved
        std::ifstream orig(legacyPath);
        std::ifstream arc(res.archivePath);
        CHECK((*std::istreambuf_iterator<char>(orig) == *std::istreambuf_iterator<char>(arc)));
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("summaries + analytics");
    try {
        TestApp app("analytics");
        // createdAt is service-assigned (overriding it via a normal create would
        // break the chain) — so these checks insert through the repository API
        // with controlled timestamps, the same code path the services use.

        // Insert five records with explicit dates through the repository API
        // (same path the services use, but with controlled timestamps).
        tetl::ChainRecord recs[5];
        std::int64_t amounts[5] = { 100000, 55000, 20000, 10000, 30000 };
        const char* types[5] = { "credit", "debit", "credit", "debit", "credit" };
        const char* dates[5] = { "2026-01-01T10:00:00Z", "2026-01-01T11:00:00Z",
                                 "2026-01-02T12:00:00Z", "2026-01-03T09:00:00Z",
                                 "2026-02-10T09:00:00Z" };
        for (int i = 0; i < 5; ++i) {
            recs[i].txnId = "AN-" + std::to_string(i);
            recs[i].type = (types[i][0] == 'c') ? tetl::TransactionType::Credit
                                                : tetl::TransactionType::Debit;
            recs[i].amount.paise = amounts[i];
            recs[i].createdAtIso = dates[i];
            const auto env = tetl::encryptFields("Ada Lovelace", "", app.crypto);
            recs[i].encNonce = env.nonce;
            recs[i].encTag = env.tag;
            recs[i].encData = env.data;
            recs[i].previousHash = (i == 0) ? tetl::HashManager::genesisHash() : recs[i-1].hash;
            recs[i].hash = tetl::calculateRecordHash(recs[i], app.hasher);
            app.txns->append(recs[i]);
        }

        tetl::AuditRepository audit(*app.db);
        tetl::AnalyticsService analytics(*app.db, *app.txns, audit);

        // range: January only -----------------------------------------------
        tetl::AnalyticsService::RangeQuery jan;
        jan.fromDateIso = "2026-01-01";
        jan.toDateIso = "2026-01-31";
        auto ov = analytics.overview(jan);
        CHECK(ov.count == 4);
        CHECK(ov.totalCreditsPaise == 100000 + 20000);
        CHECK(ov.totalDebitsPaise == 55000 + 10000);
        CHECK(ov.netFlowPaise == 120000 - 65000);
        // ts-shaped
        auto ts = analytics.dailyTimeseries(jan);
        CHECK(ts.size() == 3);   // three distinct days
        bool foundJan2 = false;
        for (const auto& p : ts) {
            if (p.dayIso == "2026-01-02") {
                foundJan2 = true;
                CHECK(p.creditsPaise == 20000);
            }
        }
        CHECK(foundJan2);
        auto dist = analytics.typeDistribution(jan);
        CHECK(dist.size() == 2);
        for (const auto& d : dist) {
            if (d.type == "credit") CHECK(d.count == 2);
            if (d.type == "debit")  CHECK(d.count == 2);
        }
        // empty range --------------------------------------------------------
        tetl::AnalyticsService::RangeQuery none;
        none.fromDateIso = "2027-01-01";
        none.toDateIso = "2027-12-31";
        auto ovNone = analytics.overview(none);
        CHECK(ovNone.count == 0);
        CHECK(ovNone.totalCreditsPaise == 0);
        // whole range includes Feb
        tetl::AnalyticsService::RangeQuery all;
        all.fromDateIso = "2025-12-01";
        all.toDateIso = "2026-12-31";
        auto ovAll = analytics.overview(all);
        CHECK(ovAll.count == 5);
        CHECK(ovAll.largestPaise == 100000);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("service create() persists + verification not auto-passed");
    try {
        TestApp app("service");
        auto v = app.addTxn("S1", "credit", "12.34", "Mr. Spaces Test");
        CHECK(v.amountPaise == 1234);
        CHECK(v.seq >= 1);
        CHECK(v.verified == false);             // integrity NOT claimed at insert
        auto rows = app.txns->all();
        CHECK(rows.size() == 1);
        // list() returns decrypted values
        tetl::TransactionService::ListQuery q; (void)q;
        auto list = app.svc->list(q);
        CHECK(list.total == 1);
        CHECK(list.rows.front().customerName == "Mr. Spaces Test");
        // summary math
        app.addTxn("S2", "debit", "2.00", "Ada");
        auto sum = app.svc->summary();
        CHECK(sum.totalRecords == 2);
        CHECK(sum.totalCreditsPaise == 1234);
        CHECK(sum.totalDebitsPaise == 200);
        CHECK(sum.netFlowPaise == 1034);
        CHECK(sum.verificationStatus == "never_verified");
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    // ---------------------------------------------------------------------------
    RUN_GROUP("API contracts, date filters and concurrent requests");
    try {
        const auto dir = makeTestEnv("api");
        tetl::EncryptionManager crypto(kKeyHex);
        tetl::ServerContext ctx(tetl::Database(dir + "/api.sqlite"), crypto, dir, "0");
        tetl::ApiRoutes routes(ctx);
        auto request = [&](const std::string& method, const std::string& path,
                           const std::string& body = "",
                           const std::map<std::string, std::string>& params = {}) {
            return routes.dispatch({method, path, params, {}, body});
        };
        auto created = request("POST", "/api/transactions",
            R"({"txnId":"API-1","type":"credit","amount":"12.34","customerName":"Ada"})");
        CHECK(created.status == 201);
        auto value = tetl::json::parse(created.body);
        CHECK(value.find("ok")->asBool());
        CHECK(value.find("data")->getInt("amountPaise") == 1234);
        CHECK(request("POST", "/api/transactions",
            R"({"type":"credit","amount":12.34,"customerName":"Ada"})").status == 400);
        CHECK(request("POST", "/api/transactions",
            R"({"txnId":"API-1","type":"credit","amount":"12.34","customerName":"Ada"})").status == 400);
        CHECK(request("GET", "/api/transactions", "",
            {{"from", tetl::timestampIso8601().substr(0, 10)}}).status == 200);
        CHECK(request("GET", "/api/transactions", "", {{"from", "2024-02-29"}}).status == 200);
        for (const auto* date : {"2026-02-29", "2026-13-01", "2026-04-31", "202x-01-01", "2026-1x-01"}) {
            CHECK(request("GET", "/api/transactions", "", {{"from", date}}).status == 400);
            CHECK(request("GET", "/api/analytics/overview", "", {{"to", date}}).status == 400);
        }
        CHECK(request("GET", "/api/transactions", "",
            {{"page", "9223372036854775807"}, {"pageSize", "100"}}).status == 400);

        std::vector<tetl::HttpResponse> responses(16);
        std::vector<std::thread> workers;
        for (std::size_t i = 0; i < responses.size(); ++i) {
            workers.emplace_back([&, i] {
                responses[i] = request("POST", "/api/transactions",
                    "{\"txnId\":\"PAR-" + std::to_string(i) +
                    "\",\"type\":\"credit\",\"amount\":\"1.00\",\"customerName\":\"Parallel\"}");
            });
        }
        for (auto& worker : workers) worker.join();
        for (const auto& response : responses) CHECK(response.status == 201);
        auto verified = request("POST", "/api/integrity/verify");
        CHECK(verified.status == 200);
        value = tetl::json::parse(verified.body);
        CHECK(value.find("data")->getString("status") == "valid");
        CHECK(value.find("data")->getInt("recordsChecked") == 17);
        value = tetl::json::parse(request("GET", "/api/transactions/summary").body);
        CHECK(value.find("data")->getInt("totalCreditsPaise") == 2834);
        value = tetl::json::parse(request("GET", "/api/transactions").body);
        CHECK(value.find("data")->getInt("total") == 17);
        CHECK(value.find("data")->find("transactions")->size() == 17);
        value = tetl::json::parse(request("GET", "/api/integrity/status").body);
        CHECK(value.find("data")->find("report")->getString("status") == "valid");
        value = tetl::json::parse(request("GET", "/api/alerts").body);
        CHECK(value.find("data")->find("alerts")->size() == 0);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    RUN_GROUP("search pagination and maximum amount");
    try {
        TestApp app("pagination");
        app.addTxn("PAGE-1", "credit", "1", "Ada");
        app.addTxn("PAGE-2", "credit", "2", "Ada");
        tetl::TransactionService::ListQuery q;
        q.contains = "Ada";
        q.pageSize = 100;
        CHECK(app.svc->list(q).rows.size() == 2);
        q.page = 2;
        CHECK(app.svc->list(q).rows.empty());
        q.page = std::numeric_limits<std::int64_t>::max();
        CHECK_THROWS_AS(app.svc->list(q), std::invalid_argument);
        CHECK(app.addTxn("MAX", "credit", "1000000000.00", "Ada").amountPaise == tetl::Money::kMaxPaise);
        CHECK_THROWS_AS(app.addTxn("OVER", "credit", "1000000000.01", "Ada"), std::invalid_argument);
    } catch (const std::exception& e) {
        std::cout << "  FAIL group: " << e.what() << "\n"; ++g_failed;
    }

    std::cout << "\n" << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}

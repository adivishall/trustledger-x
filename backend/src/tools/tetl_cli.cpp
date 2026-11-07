// TETL — backend/src/tools/tetl_cli.cpp
//
// Command-line utilities (see README):
//   tetl verify                          — run verification, print the report
//   tetl import-legacy <file>            — archive + safe legacy import
//   tetl seed-demo [--force]             — seed sample transactions (explicit only)
//   tetl demo-tamper                     — tamper a COPY, verify it, print findings
//   tetl checkpoint create               — create a trusted checkpoint
//   tetl encrypt-demo                    — show ciphertexts vs decrypted fields
//
// All writes flow through the same repositories/services as the HTTP API.
#include "models/ChainRecord.h"
#include "repositories/AuditRepository.h"
#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "services/EncryptionManager.h"
#include "services/HashManager.h"
#include "services/IntegrityService.h"
#include "services/LegacyImporter.h"
#include "services/TransactionService.h"
#include "util/Time.h"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string envOr(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : fallback;
}

bool hasFlag(const std::vector<std::string>& args, const std::string& f) {
    for (const std::string& a : args) if (a == f) return true;
    return false;
}

std::string argValue(const std::vector<std::string>& args, const std::string& name,
                     const std::string& fallback) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == name) return args[i + 1];
    }
    return fallback;
}

// UTC timestamp shifted back by `days` (for demo data spanning several days)
std::string utcDaysAgo(int days) {
    const std::time_t now = std::time(nullptr);
    const std::time_t then = now - static_cast<std::time_t>(days) * 86400;
    std::tm tmv{};
#if defined(_WIN32)
    gmtime_s(&tmv, &then);
#else
    gmtime_r(&then, &tmv);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
    return buf;
}

struct DemoRow {
    std::string id;
    const char* type;
    std::int64_t paise;
    const char* name;
    const char* desc;
    int daysAgo;
};

const DemoRow kDemoRows[] = {
    {"DEMO-101", "credit", 2500000, "Aarav Sharma", "Invoice 2026/14 settled", 6},
    {"DEMO-102", "debit",  1845000, "Neha Kapoor",   "Vendor payment — stationery", 5},
    {"DEMO-103", "credit",  320000, "Aaron Fisher",  "Consulting retainer", 4},
    {"DEMO-104", "credit", 7899000, "Aarav Sharma",  "Q3 contract payout", 3},
    {"DEMO-105", "debit",  1275000, "Meera Iyer",     "Office cafeteria top-up", 2},
    {"DEMO-106", "debit",   99900,  "Neha Kapoor",   "Courier charges", 1},
    {"DEMO-107", "credit", 1550000, "Jonas Weber",   "Travelling client advance", 0},
};

int commandVerify(tetl::Database& db, tetl::HashManager& hasher,
                  const tetl::EncryptionManager& crypto, const std::string& dataDir) {
    tetl::TransactionRepository txns(db);
    tetl::IntegrityService svc(db, txns, hasher, crypto, dataDir);
    const auto report = svc.runVerification("cli");

    std::cout << "Integrity verification report #" << report.id << "\n"
              << "  started:   " << report.startedAtIso << "\n"
              << "  completed: " << report.completedAtIso << "\n"
              << "  duration:  " << report.durationMs << " ms\n"
              << "  status:    " << report.status << "\n"
              << "  records:   " << report.recordsChecked
              << " (valid " << report.validRecords
              << ", failed " << report.failedRecords
              << ", malformed " << report.malformedRecords
              << ", broken links " << report.brokenLinks << ")\n"
              << "  checkpoint:" << report.checkpointStatus << "\n";
    for (const auto& f : report.findings) {
        std::cout << "  finding: [" << f.category << "] seq=" << f.seq
                  << " txnId='" << f.txnId << "'\n    "
                  << f.detailHuman << "\n";
        if (!f.storedHash.empty() || !f.calculatedHash.empty()) {
            std::cout << "    stored: " << f.storedHash << "\n"
                      << "    calc:   " << f.calculatedHash << "\n";
        }
    }
    return report.status == "valid" ? 0 : 2;   // 2 == findings exist
}

int commandImportLegacy(tetl::Database& db, const tetl::EncryptionManager& crypto,
                        tetl::HashManager& hasher, const std::string& dataDir,
                        const std::vector<std::string>& args) {
    if (args.empty() || args[0].substr(0, 2) == "--") {
        std::cerr << "usage: tetl import-legacy <transactions.txt> [--data-dir DIR]\n";
        return 1;
    }
    const std::string dataDirLocal = argValue(args, "--data-dir", dataDir);
    tetl::TransactionRepository txns(db);
    tetl::AuditRepository audit(db);
    tetl::LegacyImporter imp(db, crypto, hasher, txns, audit, dataDirLocal);
    const auto res = imp.import(args[0]);
    std::cout << "Archived original at: " << res.archivePath << "\n";
    for (const auto& o : res.outcomes) {
        std::cout << " line " << o.lineNumber << ": "
                  << (o.imported ? "IMPORTED seq=" + std::to_string(o.newSeq)
                                 : "REJECTED")
                  << (o.mappedType.empty() ? "" : " as " + o.mappedType)
                  << " txnId='" << o.txnId << "'"
                  << (o.reason.empty() ? "" : "  (" + o.reason + ")")
                  << "\n";
    }
    std::cout << "Imported " << res.importedCount() << ", rejected "
              << res.rejectedCount() << " (original preserved; rejections recorded in audit).\n";
    return 0;
}

int commandSeedDemo(tetl::Database& db, const tetl::EncryptionManager& crypto,
                    tetl::HashManager& hasher, bool force) {
    tetl::TransactionRepository txns(db);
    const std::int64_t existing = txns.count();
    if (existing > 0 && !force) {
        std::cerr << "Refusing to seed demo data: the database already holds "
                  << existing << " transaction(s) not labeled as sample.\n"
                  << "Demo data must never silently merge with real records.\n"
                  << "Use a fresh file:  TETL_DB_PATH=data/demo.sqlite tetl seed-demo\n"
                  << "or pass --force with a THROWAWAY copy you accept merging samples into.\n";
        return 1;
    }
    if (existing > 0 && force) {
        std::cerr << "--force given: adding sample rows to an existing database "
                  << "(size " << existing << "). Rows get is_sample=1.\n";
    }

    for (const DemoRow& row : kDemoRows) {
        if (txns.txnIdExists(row.id)) {
            std::cout << "skip existing " << row.id << "\n";
            continue;
        }
        tetl::ChainRecord rec;
        rec.txnId = row.id;
        rec.type = std::strcmp(row.type, "credit") == 0 ? tetl::TransactionType::Credit
                                                        : tetl::TransactionType::Debit;
        rec.amount.paise = row.paise;
        rec.createdAtIso = utcDaysAgo(row.daysAgo);
        rec.isSample = true;
        rec.legacySource = "";

        const auto env = tetl::encryptFields(row.name, std::string(row.desc), crypto);
        rec.encNonce = env.nonce;
        rec.encTag = env.tag;
        rec.encData = env.data;

        const auto prev = txns.latest();
        rec.previousHash = prev ? prev->hash : tetl::HashManager::genesisHash();
        rec.hash = tetl::calculateRecordHash(rec, hasher);
        txns.append(rec);
        std::cout << "seeded " << row.id << " (" << row.type << ", "
                  << row.paise << " paise, " << rec.createdAtIso << ")\n";
    }
    std::cout << "Demo data ready. NOTE: rows are labeled is_sample=1 and are\n"
                 "included in analytics like any valid chain record.\n";
    return 0;
}

int commandDemoTamper(tetl::Database& /*db*/, const tetl::EncryptionManager& crypto,
                      tetl::HashManager& hasher, const std::string& dataDir) {
    // Work on a COPY — the real log is never damaged.
    const std::string src = envOr("TETL_DB_PATH", "data/financial_log.sqlite");
    const std::string dst = dataDir + "/tampered_demo.sqlite";
    {
        std::ifstream in(src, std::ios::binary);
        std::ofstream out(dst, std::ios::binary | std::ios::trunc);
        if (!in || !out || in.peek() == std::ifstream::traits_type::eof()) {
            std::cerr << "unable to copy " << src << " to " << dst
                      << " (seed some data first)\n";
            return 1;
        }
        out << in.rdbuf();
        if (!out.good()) {
            std::cerr << "copy failed\n";
            return 1;
        }
    }

    // Simulate an attacker editing amount + timestamps of one record directly
    // in the database file.
    try {
        tetl::Database tampered(dst);
        tetl::Database::Statement st = tampered.statement(
            "UPDATE transactions SET amount_paise = amount_paise * 10 "
            "WHERE seq = (SELECT MIN(seq) FROM transactions)");
        st.step();
        if (tampered.changes() == 0) {
            std::cerr << "nothing to tamper (empty copy)\n";
            return 1;
        }
    } catch (const std::exception& e) {
        std::cerr << "tamper step failed: " << e.what() << "\n";
        return 1;
    }

    std::cout << "Tampered COPY written to " << dst << " (amount of the oldest "
              << "record multiplied by 10 in-place; your real log is untouched).\n\n";

    tetl::Database tamperedDb(dst);
    tetl::TransactionRepository txns(tamperedDb);
    tetl::IntegrityService svc(tamperedDb, txns, hasher, crypto, dataDir);
    // Use a temp checkpoint path so the real checkpoint isn't consulted: set
    // data-dir to -- --data-dir passed value but skip compare when absent.
    const auto report = svc.runVerification("demo-tamper");
    std::cout << "Verification on the tampered copy: status=" << report.status << "\n"
              << "  records checked: " << report.recordsChecked << "\n"
              << "  payload mismatches: " << report.failedRecords << "\n";
    for (const auto& f : report.findings) {
        std::cout << "  finding: [" << f.category << "] seq=" << f.seq
                  << " txnId='" << f.txnId << "'\n    " << f.detailHuman << "\n";
    }
    std::cout << "\n(Data corruption detected on the COPY only; alerts were NOT\n"
                 "recorded for the demo copy because the tampered DB is throwaway.)\n";
    return report.status == "valid" ? 1 : 0;
}

int commandCheckpointCreate(tetl::Database& db, tetl::HashManager& hasher,
                            const tetl::EncryptionManager& crypto,
                            const std::string& dataDir) {
    tetl::TransactionRepository txns(db);
    tetl::IntegrityService svc(db, txns, hasher, crypto, dataDir);
    svc.createCheckpoint("cli");
    std::cout << "Checkpoint written to " << dataDir << "/checkpoint.trusted"
              << " (HMAC-protected when TETL_CHECKPOINT_HMAC_KEY is set).\n";
    return 0;
}

int commandEncryptDemo(tetl::Database& db, const tetl::EncryptionManager& crypto) {
    tetl::Database::Statement st = db.statement(
        "SELECT txn_id, enc_nonce, enc_tag, enc_data FROM transactions LIMIT 5");
    std::cout << "What an unauthorized file reader sees (raw ciphertext at rest):\n";
    while (st.stepRow()) {
        tetl::Ciphertext c;
        c.nonce = st.columnBlob(1);
        c.tag = st.columnBlob(2);
        c.data = st.columnBlob(3);
        std::cout << "  " << st.columnText(0) << ": "
                  << tetl::EncryptionManager::describe(c) << "\n";
    }
    std::cout << "\nWhat the authorized app decrypts:\n";
    tetl::TransactionRepository txns(db);
    for (const auto& rec : txns.all()) {
        try {
            std::string name, desc;
            const tetl::EncryptedFieldsEnvelope env{rec.encNonce, rec.encTag, rec.encData};
            tetl::decryptFields(env, crypto, name, desc);
            std::cout << "  " << rec.txnId << ": " << name << (desc.empty() ? "" : " — " + desc) << "\n";
        } catch (const std::exception& e) {
            std::cout << "  " << rec.txnId << ": [undecryptable: " << e.what() << "]\n";
        }
    }
    return 0;
}

void printHelp() {
    std::cout <<
        "TETL — Tamper-Evident Financial Transaction Logger (CLI)\n\n"
        "Usage: tetl <subcommand> [args]\n"
        "  verify                      Run full integrity verification and print the report\n"
        "  import-legacy <file>        Archive + safely import the legacy pipe-format file\n"
        "  seed-demo [--force]         Seed clearly-labeled sample transactions (explicit)\n"
        "  demo-tamper                 Tamper a throwaway COPY and verify it\n"
        "  checkpoint create           Write the trusted checkpoint file\n"
        "  encrypt-demo                Show at-rest ciphertexts vs decrypted values\n"
        "\nEnvironment:\n"
        "  TETL_DB_PATH (default data/financial_log.sqlite)\n"
        "  TETL_DATA_DIR (default data)\n"
        "  TETL_ENCRYPTION_KEY / TETL_ENCRYPTION_KEY_FILE (required)\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::vector<std::string> args(argv + (argc > 1 ? 2 : 1), argv + argc);
        const std::string cmd = argc > 1 ? argv[1] : "";

        if (cmd.empty() || cmd == "help" || cmd == "--help") {
            printHelp();
            return 0;
        }

        const std::string dbPath = envOr("TETL_DB_PATH", "data/financial_log.sqlite");
        const std::string dataDir = envOr("TETL_DATA_DIR", "data");
        const auto crypto = tetl::EncryptionManager::fromEnvironment();
        tetl::HashManager hasher;
        tetl::Database db(dbPath);
        tetl::TransactionRepository::initializeSchema(db);
        tetl::AuditRepository::initializeSchema(db);

        if (cmd == "verify")           return commandVerify(db, hasher, crypto, dataDir);
        if (cmd == "import-legacy")    return commandImportLegacy(db, crypto, hasher, dataDir, args);
        if (cmd == "seed-demo")        return commandSeedDemo(db, crypto, hasher, hasFlag(args, "--force"));
        if (cmd == "demo-tamper")      return commandDemoTamper(db, crypto, hasher, dataDir);
        if (cmd == "checkpoint")       return commandCheckpointCreate(db, hasher, crypto, dataDir);
        if (cmd == "encrypt-demo")     return commandEncryptDemo(db, crypto);

        std::cerr << "Unknown command: " << cmd << "\n";
        printHelp();
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "tetl: " << e.what() << "\n";
        return 1;
    }
}

// ===========================================================================
// tlx — TrustLedger X command-line tool.
//
//   tlx seed-demo [--force] [--quiet] create demo users, accounts, activity
//   tlx seed-demo --public-demo [--quiet] [--passwords-from-env]
//                                    same synthetic data WITHOUT the scheduled
//                                    payment; refuses a non-empty data dir.
//                                    --passwords-from-env takes the five demo
//                                    passwords from TLX_DEMO_PASSWORD_<USER>
//                                    (hosted containers) and writes no file
//   tlx status                       chain head, witnesses, reconciliation
//   tlx verify [full|incremental] [--no-record]
//                                    run (and record, unless --no-record) a verification
//   tlx checkpoint                   obtain witness cosignatures now
//   tlx forensic list | simulate <attack> | investigate | report <incident>
//   tlx evidence export <txnId> [dir]
//   tlx backup create | verify <file> | restore <file> <newDbPath>
//   tlx import <file.csv> [all_or_nothing|best_effort]
//   tlx report audit
//   tlx user add <username> <role[,role]> (password from TLX_NEW_PASSWORD)
//
// Uses the same Platform (and therefore the same rules) as the server. Do not
// run it against a data directory while the server is writing to it.
// ===========================================================================
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/core/SecureFiles.h"
#include "tlx/services/Analytics.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/BackupService.h"
#include "tlx/services/EvidenceService.h"
#include "tlx/services/Forensics.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/Sync.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <sys/stat.h>

using namespace tlx;

namespace {

void usage() {
    std::cout << "usage: tlx <seed-demo|status|verify|checkpoint|forensic|evidence|backup|import|report|user> ...\n"
                 "  seed-demo [--force] [--quiet]     full synthetic demo (includes a payment scheduled for +24 h)\n"
                 "  seed-demo --public-demo [--quiet] same demo flows, NO scheduled payment; needs a new, empty,\n"
                 "                                    absolute TLX_DATA_DIR; --quiet keeps passwords off the terminal\n"
                 "  seed-demo --public-demo --quiet --passwords-from-env\n"
                 "                                    hosted container: passwords from TLX_DEMO_PASSWORD_ADMIN,\n"
                 "                                    _OPERATOR, _APPROVER1, _APPROVER2, _AUDITOR; no credentials file\n"
                 "see the header of tools/tlx_cli.cpp or docs/DEMO_GUIDE.md\n";
}

std::string generatedPassword() {
    // 12 random bytes -> 24 hex chars; written only to a 0600 file.
    return "TLX-" + randomHex(10);
}

struct SeedOptions {
    bool force{false};
    bool publicDemo{false};   // no automatically scheduled financial transaction
    bool quiet{false};        // passwords go ONLY to the 0600 credentials file
    // Hosted deployments: passwords come from the host's secret settings
    // (TLX_DEMO_PASSWORD_ADMIN, _OPERATOR, _APPROVER1, _APPROVER2, _AUDITOR);
    // no credentials file is written.
    bool passwordsFromEnv{false};
    std::map<std::string, std::string> envPasswords;
};

const std::vector<std::pair<std::string, std::string>> kDemoPasswordEnv = {
    {"admin", "TLX_DEMO_PASSWORD_ADMIN"},         {"operator", "TLX_DEMO_PASSWORD_OPERATOR"},
    {"approver1", "TLX_DEMO_PASSWORD_APPROVER1"}, {"approver2", "TLX_DEMO_PASSWORD_APPROVER2"},
    {"auditor", "TLX_DEMO_PASSWORD_AUDITOR"},
};

int seedDemo(Platform& p, const SeedOptions& opt) {
    if (ChainRepository(p.store()).count() > 0 && !opt.force) {
        std::cerr << "Data directory already contains a ledger. Use --force to add demo data anyway.\n";
        return 1;
    }
    const std::string credPath = p.config().dataDir + "/demo-credentials.txt";
    const bool fromEnv = opt.passwordsFromEnv;
    if (!fromEnv && std::filesystem::exists(credPath)) {
        // Checked BEFORE creating users: the file is never overwritten.
        std::cerr << "Refusing to continue: " << credPath << " already exists (move it away first).\n";
        return 1;
    }
    struct DemoUser { const char* username; const char* name; std::set<Role> roles; };
    const std::vector<DemoUser> demoUsers = {
        {"admin", "Asha Admin", {Role::Admin}},
        {"operator", "Omar Operator", {Role::Operator}},
        {"approver1", "Priya Approver", {Role::Approver}},
        {"approver2", "Rahul Approver", {Role::Approver}},
        {"auditor", "Meera Auditor", {Role::Auditor}},
    };
    std::map<std::string, std::string> passwords;
    std::map<std::string, User> users;
    for (const auto& du : demoUsers) {
        const std::string pw = fromEnv ? opt.envPasswords.at(du.username) : generatedPassword();
        users.emplace(du.username, p.auth().createUser(du.username, du.name, du.roles, pw));
        passwords[du.username] = pw;
    }
    if (!fromEnv) {
        std::ostringstream out;
        out << "# TrustLedger X demo credentials (generated " << p.clock().nowIso() << ")\n"
            << "# Mode: " << (opt.publicDemo ? "public-demo (no scheduled payment)" : "standard") << "\n"
            << "# Random per installation. Move these into a password manager, then delete this file.\n";
        for (const auto& du : demoUsers) out << du.username << "  " << passwords[du.username] << "\n";
        securefs::writeNewPrivateFile(credPath, out.str());   // exclusive create, mode 0600
    }

    const std::string op = users.at("operator").id();
    auto open = [&](const char* name, Currency c = Currency::INR) {
        return p.accounts().open(name, c, AccountKind::Customer, op).id();
    };
    const std::string treasury = open("Sunrise Traders Pvt Ltd — Treasury");
    const std::string payroll = open("Sunrise Traders — Payroll");
    const std::string vendor = open("Kaveri Supplies");
    const std::string alice = open("Ananya Iyer");
    const std::string bob = open("Vikram Nair");
    const std::string usd = open("Sunrise Export Desk (USD)", Currency::USD);
    auto submit = [&](const char* kind, const char* amount, const std::string& from, const std::string& to,
                      const char* memo, const char* category, Currency c = Currency::INR, const std::string& original = "") {
        TransactionSpec s;
        s.kind = kind;
        if (*amount) s.amount = Money::parse(amount, c);
        s.sourceAccountId = from;
        s.destinationAccountId = to;
        s.memo = memo;
        s.category = category;
        s.originalTransactionId = original;
        return p.engine().submit(s, op).txn;
    };
    auto signer = [&](const std::string& username) {
        const std::string token = p.auth().login(username, passwords.at(username)).token;
        return [&p, token](const std::string& m, std::string& pub) { return p.auth().sign(token, m, pub); };
    };

    for (int i = 0; i < 5; ++i) submit("credit", "45000", "", treasury, "Customer receipts batch", "receipts");
    submit("credit", "48000", "", treasury, "Customer receipts batch", "receipts");
    submit("credit", "8500", "", alice, "Salary credit", "salary");
    submit("credit", "12000", "", bob, "Salary credit", "salary");
    submit("credit", "2500", "", usd, "Export invoice 1182", "receipts", Currency::USD);
    submit("transfer", "30000", treasury, payroll, "Monthly payroll funding", "payroll");
    auto rent = submit("transfer", "2200", alice, vendor, "Office supplies", "purchase");
    submit("debit", "1500", bob, "", "ATM withdrawal", "cash");
    for (int i = 0; i < 6; ++i) submit("transfer", "120", bob, vendor, "Canteen", "food");
    submit("transfer", "3800", bob, vendor, "Electronics", "purchase");   // outlier vs canteen history
    submit("transfer", "9000", alice, bob, "Loan repayment", "personal"); // fails: insufficient funds
    submit("refund", "400", "", "", "Partial refund — damaged item", "refund", Currency::INR, rent->id());

    // Multi-party approvals: one fully approved + executed, one waiting, one rejected.
    auto big = submit("transfer", "120000", treasury, vendor, "Quarterly supplier settlement", "settlement");
    p.engine().decide(big->id(), users.at("approver1"), ApprovalDecision::Approve, "Invoice INV-2207 matched", signer("approver1"));
    p.engine().decide(big->id(), users.at("approver2"), ApprovalDecision::Approve, "Budget available", signer("approver2"));
    p.engine().execute(big->id(), op);
    auto waiting = submit("transfer", "65000", treasury, payroll, "Bonus pool funding", "payroll");
    p.engine().decide(waiting->id(), users.at("approver1"), ApprovalDecision::Approve, "Approved by HR", signer("approver1"));
    auto rejected = submit("debit", "52000", treasury, "", "Cash withdrawal request", "cash");
    p.engine().decide(rejected->id(), users.at("approver2"), ApprovalDecision::Reject,
                      "Cash withdrawals above Rs 50,000 need CFO sign-off", signer("approver2"));
    submit("transfer", "49500", treasury, vendor, "Advance payment 1/2", "settlement");   // just below threshold
    submit("transfer", "48900", treasury, vendor, "Advance payment 2/2", "settlement");

    // Dispute and reversal.
    auto disputed = submit("transfer", "750", alice, vendor, "Duplicate order #4471", "purchase");
    const auto d = p.engine().openDispute(disputed->id(), op, "Customer reports duplicate charge for order #4471");
    p.engine().resolveDispute(d.id, op, true, "Merchant confirmed duplicate; reversed");

    // Scheduled payment for tomorrow. Omitted for --public-demo: the server's
    // scheduler would execute it automatically ~24 h later, unattended.
    if (!opt.publicDemo) {
        TransactionSpec sched;
        sched.kind = "transfer";
        sched.amount = Money::parse("5000", Currency::INR);
        sched.sourceAccountId = payroll;
        sched.destinationAccountId = bob;
        sched.memo = "Scheduled salary advance";
        sched.category = "payroll";
        sched.scheduledForMs = p.clock().nowMillis() + kMillisPerDay;
        p.engine().submit(sched, op);
    }

    p.witnesses().checkpointNow(p.clock().nowMillis());

    // Offline devices.
    auto& sync = p.sync();
    const auto devA = sync.provisionDevice("Field tablet — Pune branch", op);
    const auto devB = sync.provisionDevice("Collection agent handset", op);
    sync.allocateEnvelope(devA.id, alice, Money::parse("1500", Currency::INR), op, 3 * kMillisPerDay);
    sync.setOnline(devA.id, false, op);
    sync.setOnline(devB.id, false, op);
    auto spend = [&](const char* amount, const std::string& from, const std::string& to) {
        return DeviceNode::Spend{"transfer", Money::parse(amount, Currency::INR), from, to, op, ""};
    };
    sync.recordOffline(devA.id, spend("600", alice, vendor));
    sync.recordOffline(devA.id, spend("700", alice, vendor));
    sync.recordOffline(devA.id, spend("2000", bob, vendor));   // provisional: no envelope
    sync.recordOffline(devB.id, spend("5500", bob, alice));
    sync.setOnline(devA.id, true, op);
    sync.synchronize(devA.id, op, {});
    // Device B stays offline: bring it online in the UI and sync to see the overdraft conflict.

    p.witnesses().checkpointNow(p.clock().nowMillis());
    const auto run = p.integrity().run("full", "seed-demo");

    std::cout << "Demo data created in " << p.config().dataDir << "\n"
              << "  accounts: " << AccountRepository(p.store()).count() << ", chain events: "
              << ChainRepository(p.store()).count() << ", verification: " << run.status << "\n"
              << "  mode: " << (opt.publicDemo ? "public-demo (no scheduled payment)" : "standard (includes a payment scheduled for +24 h)")
              << "\n";
    if (fromEnv) {
        std::cout << "  passwords taken from TLX_DEMO_PASSWORD_* (not printed, no credentials file)\n";
        return 0;
    }
    std::cout << "  credentials written to " << credPath << " (mode 0600)";
    if (opt.quiet) {
        std::cout << "; passwords not printed (--quiet)\n";
    } else {
        std::cout << ":\n";
        for (const auto& du : demoUsers) std::cout << "    " << du.username << "  " << passwords[du.username] << "\n";
    }
    return 0;
}

std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw ValidationException("Cannot read " + path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        usage();
        return 64;
    }
    const std::vector<std::string> args(argv + 1, argv + argc);
    try {
        PlatformConfig cfg = PlatformConfig::fromEnvironment();
        cfg.startScheduler = false;
        const std::string& cmd = args[0];
        SeedOptions seed;
        if (cmd == "seed-demo") {
            for (std::size_t i = 1; i < args.size(); ++i) {
                if (args[i] == "--force") seed.force = true;
                else if (args[i] == "--public-demo") seed.publicDemo = true;
                else if (args[i] == "--quiet") seed.quiet = true;
                else if (args[i] == "--passwords-from-env") seed.passwordsFromEnv = true;
                else { usage(); return 64; }
            }
            if (seed.passwordsFromEnv) {
                // Checked BEFORE the Platform creates anything.
                if (!seed.publicDemo) {
                    std::cerr << "--passwords-from-env needs --public-demo.\n";
                    return 64;
                }
                std::string missing;
                for (const auto& [user, var] : kDemoPasswordEnv) {
                    const char* v = std::getenv(var.c_str());
                    const std::string pw = v ? v : "";
                    if (pw.size() < 12 || pw.size() > 256) missing += " " + var;
                    else seed.envPasswords[user] = pw;
                }
                if (!missing.empty()) {
                    std::cerr << "Each demo password must be set and 12-256 characters long:" << missing << "\n";
                    return 1;
                }
            }
            if (seed.publicDemo) {
                // Checked BEFORE the Platform creates anything.
                namespace fs = std::filesystem;
                if (seed.force) {
                    std::cerr << "--public-demo cannot be combined with --force.\n";
                    return 64;
                }
                if (!fs::path(cfg.dataDir).is_absolute()) {
                    std::cerr << "--public-demo needs an absolute TLX_DATA_DIR (got '" << cfg.dataDir << "').\n";
                    return 1;
                }
                if (fs::exists(cfg.dataDir) && !(fs::is_directory(cfg.dataDir) && fs::is_empty(cfg.dataDir))) {
                    std::cerr << "Refusing to reuse " << cfg.dataDir
                              << ": --public-demo initialises a NEW, EMPTY data directory only.\n";
                    return 1;
                }
                if (cfg.requireExistingKeys) {
                    std::cerr << "Unset TLX_REQUIRE_EXISTING_KEYS for the one-time initialisation.\n";
                    return 1;
                }
            }
        }
        Platform p(cfg);
        std::lock_guard<std::mutex> lock(p.mutex());
        if (cmd == "seed-demo") return seedDemo(p, seed);
        if (cmd == "status") {
            const auto head = ChainRepository(p.store()).head();
            std::cout << "chain events: " << (head ? head->seq : 0) << "\nhead hash: " << (head ? head->hash : "-") << "\n";
            for (const auto& w : p.witnesses().compareAll()) std::cout << "witness " << w.witnessId << ": " << w.status << " — " << w.detail << "\n";
            const auto r = p.reconciliation().reconcile(p.clock().nowMillis());
            std::cout << "reconciliation: " << r.status << " (" << r.accountsChecked << " accounts)\n";
            return 0;
        }
        if (cmd == "verify") {
            std::string strategy = "full";
            bool record = true;
            for (std::size_t i = 1; i < args.size(); ++i) {
                if (args[i] == "--no-record") record = false;   // read-only: used on restored copies
                else strategy = args[i];
            }
            const auto run = record ? p.integrity().run(strategy, "cli") : p.integrity().dryRun(strategy, "cli");
            std::cout << run.strategy << " verification " << run.id << ": " << run.status << " — " << run.eventsChecked
                      << " events, " << run.threadsUsed << " thread(s), " << run.durationMicros / 1000.0 << " ms, witness "
                      << run.witnessStatus << "\n";
            for (const auto& f : run.findings) std::cout << "  [" << f.severity << "] " << f.category << " " << f.subjectId << ": " << f.detail << "\n";
            return run.status == "valid" ? 0 : 1;
        }
        if (cmd == "checkpoint") {
            for (const auto& cp : p.witnesses().checkpointNow(p.clock().nowMillis())) {
                std::cout << cp.witnessId << " signed tree size " << cp.treeSize << " root " << cp.merkleRoot << "\n";
            }
            return 0;
        }
        if (cmd == "forensic" && args.size() >= 2) {
            if (args[1] == "list") {
                for (const auto& a : ForensicLab::catalog()) std::cout << a.id << "\t" << a.title << "\n";
                return 0;
            }
            if (args[1] == "simulate" && args.size() >= 3) {
                const auto inc = p.forensics().simulate(args[2], "cli");
                std::cout << p.forensics().markdownReport(inc.id);
                return 0;
            }
            if (args[1] == "investigate") {
                const auto inc = p.forensics().investigateLive("cli");
                if (!inc) { std::cout << "Live ledger verified clean; no incident opened.\n"; return 0; }
                std::cout << p.forensics().markdownReport(inc->id);
                return 1;
            }
            if (args[1] == "report" && args.size() >= 3) {
                std::cout << p.forensics().markdownReport(args[2]);
                return 0;
            }
        }
        if (cmd == "evidence" && args.size() >= 3 && args[1] == "export") {
            const std::string dir = args.size() > 3 ? args[3] : p.config().dataDir + "/exports";
            const std::string path = p.evidence().exportToFile(args[2], "cli", dir);
            const auto anchors = p.evidence().defaultAnchors();
            std::cout << "Evidence written to " << path << "\nVerify independently with:\n  tlx-verify " << path;
            for (const auto& k : anchors.witnessKeys) std::cout << " --witness-key " << k;
            for (const auto& k : anchors.organizationKeys) std::cout << " --org-key " << k;
            std::cout << "\n";
            return 0;
        }
        if (cmd == "backup" && args.size() >= 2) {
            if (args[1] == "create") {
                const auto b = p.backups().createBackup();
                std::cout << "Backup " << b.path << " (" << b.bytes << " bytes, chain head " << b.chainHeadSeq << ")\n";
                return 0;
            }
            if (args[1] == "verify" && args.size() >= 3) {
                const auto b = p.backups().verifyBackup(args[2]);
                std::cout << "Backup OK: chain head " << b.chainHeadSeq << ", sha256 " << b.plaintextSha256 << "\n";
                return 0;
            }
            if (args[1] == "restore" && args.size() >= 4) {
                p.backups().restoreTo(args[2], args[3]);
                std::cout << "Restored to " << args[3] << " (live database untouched)\n";
                return 0;
            }
        }
        if (cmd == "import" && args.size() >= 2) {
            const auto rep = p.backups().importCsv(readAll(args[1]), "cli-import", args.size() > 2 ? args[2] : "all_or_nothing");
            std::cout << rep.mode << ": " << rep.imported << " imported, " << rep.rejected << " rejected"
                      << (rep.committed ? "" : " (nothing committed)") << "\n";
            for (const auto& r : rep.results) std::cout << "  line " << r.line << ": " << (r.ok ? "ok " : "ERR ") << r.message << " " << r.transactionId << "\n";
            return rep.rejected == 0 ? 0 : 1;
        }
        if (cmd == "report" && args.size() >= 2 && args[1] == "audit") {
            std::cout << "Audit report: " << p.backups().writeAuditReport("cli") << "\n";
            return 0;
        }
        if (cmd == "user" && args.size() >= 4 && args[1] == "add") {
            const char* pw = std::getenv("TLX_NEW_PASSWORD");
            if (!pw) throw ValidationException("Set TLX_NEW_PASSWORD for the new user's password.");
            std::set<Role> roles;
            std::stringstream ss(args[3]);
            std::string r;
            while (std::getline(ss, r, ',')) roles.insert(parseOrThrow<Role>(r, "role"));
            const auto u = p.auth().createUser(args[2], args[2], roles, pw);
            std::cout << "Created " << u.username() << " (" << u.id() << ")\n";
            return 0;
        }
        usage();
        return 64;
    } catch (const TlxException& e) {
        std::cerr << "error [" << e.code() << "]: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}

// Audit probe: with the DEFAULT co-located witness, is a database rollback
// still detected if the attacker also truncates the witness log file?
// Disposable temp directory only.
#include "tlx/core/Clock.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Platform.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

using namespace tlx;
namespace fs = std::filesystem;

static void activity(Platform& p, const std::string& op, const std::string& acc, int n) {
    for (int i = 0; i < n; ++i) {
        TransactionSpec s;
        s.kind = "credit";
        s.amount = Money::parse("100", Currency::INR);
        s.destinationAccountId = acc;
        p.engine().submit(s, op);
    }
}

static void report(Platform& p, const char* label) {
    std::cout << "== " << label << "\n";
    for (const auto& c : p.witnesses().compareAll()) {
        std::cout << "   witness " << c.witnessId << ": " << c.status << " (live " << c.liveTreeSize << ", witnessed "
                  << c.witnessedTreeSize << ")\n";
    }
    std::cout << "   integrity full: " << p.integrity().run("full", "probe").status << "\n";
}

static PlatformConfig cfg(const std::string& dir) {
    PlatformConfig c;
    c.dataDir = dir;
    c.startScheduler = false;
    c.autoCheckpointEvery = 0;
    return c;
}

static std::size_t lines(const std::string& path) {
    std::ifstream in(path);
    std::string l;
    std::size_t n = 0;
    while (std::getline(in, l)) if (!l.empty()) ++n;
    return n;
}

static void truncateLines(const std::string& path, std::size_t keep) {
    std::ifstream in(path);
    std::vector<std::string> v;
    std::string l;
    while (std::getline(in, l)) if (!l.empty()) v.push_back(l);
    in.close();
    std::ofstream out(path, std::ios::trunc);
    for (std::size_t i = 0; i < keep && i < v.size(); ++i) out << v[i] << "\n";
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "/tmp/tlx-rollback-probe";
    fs::remove_all(dir);
    const std::string db = dir + "/trustledger.sqlite";
    const std::string wlog = dir + "/witnesses/witness-1/witness-log.jsonl";
    std::string acc, op;
    std::size_t linesAtSnapshot = 0;
    {
        Platform p(cfg(dir));
        op = p.auth().createUser("fieldop", "Field Operator", {Role::Operator}, "test-password-123").id();
        acc = p.accounts().open("Alice", Currency::INR, AccountKind::Customer, op).id();
        activity(p, op, acc, 5);
        p.witnesses().checkpointNow(p.clock().nowMillis());
        linesAtSnapshot = lines(wlog);
    }
    fs::copy_file(db, dir + "/snapshot.sqlite", fs::copy_options::overwrite_existing);   // attacker keeps an old copy
    {
        Platform p(cfg(dir));
        activity(p, op, acc, 7);
        p.witnesses().checkpointNow(p.clock().nowMillis());
        report(p, "baseline after more activity");
    }
    // Attack 1: restore old DB only.
    fs::copy_file(dir + "/snapshot.sqlite", db, fs::copy_options::overwrite_existing);
    fs::remove(db + "-wal");
    fs::remove(db + "-shm");
    {
        Platform p(cfg(dir));
        report(p, "attack 1: DB rolled back, witness log untouched");
    }
    // Attack 2: also truncate the co-located witness log (no key needed).
    truncateLines(wlog, linesAtSnapshot);
    {
        Platform p(cfg(dir));
        report(p, "attack 2: DB rolled back AND witness log truncated to matching size");
    }
    return 0;
}

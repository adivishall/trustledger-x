// TrustLedger X — tests/tlx/test_hosting.cpp
//
// Regression tests for the macOS hosting remediation:
//   * restrictive permissions of newly created runtime state (0700 / 0600),
//     independent of the process umask; existing directories left alone;
//   * keys are never overwritten;
//   * TLX_REQUIRE_EXISTING_KEYS fail-closed startup (missing / malformed
//     keys, witness state, device state, database, data directory);
//   * login rate limiting (per name, global, concurrency, memory bound,
//     expiry) and the API's HTTP 429 behaviour, without blocking other API
//     requests while passwords are verified;
//   * `tlx seed-demo --public-demo` creates no scheduled payment, keeps
//     passwords off the terminal with --quiet, and never reuses a directory.
// Everything runs in fresh temporary directories with synthetic data.
#include "Fixtures.h"
#include "TestHarness.h"
#include "TestProcess.h"

#include "tlx/api/TlxApi.h"
#include "tlx/core/Clock.h"
#include "tlx/core/SecureFiles.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/services/LoginRateLimiter.h"
#include "tlx/services/Platform.h"
#include "tlx/services/Sync.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/services/BackupService.h"
#include "tlx/services/EvidenceService.h"
#include "tlx/storage/Store.h"
#include "util/Json.h"

#include <sys/stat.h>

#include <fstream>
#include <iterator>
#include <set>
#include <thread>

namespace fs = std::filesystem;
using namespace tlx;
using namespace tlxtest;
using tetl::json::Value;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

int mode(const fs::path& p) { return securefs::permissionBits(p); }

struct UmaskScope {
    mode_t old;
    explicit UmaskScope(mode_t m) : old(::umask(m)) {}
    ~UmaskScope() { ::umask(old); }
};

// Builds a fully initialised data directory: users, an account with a
// transaction, a witness checkpoint and a provisioned device.
void initialiseDataDir(const fs::path& dir) {
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    c.autoCheckpointEvery = 0;
    Platform p(c);
    std::lock_guard<std::mutex> lock(p.mutex());
    const User op = p.auth().createUser("operator", "Operator", {Role::Operator}, kPassword);
    const std::string acct = p.accounts().open("Synthetic Holder", Currency::INR, AccountKind::Customer, op.id()).id();
    TransactionSpec s;
    s.kind = "credit";
    s.amount = Money::parse("1000", Currency::INR);
    s.destinationAccountId = acct;
    s.memo = "synthetic";
    p.engine().submit(s, op.id());
    p.witnesses().checkpointNow(p.clock().nowMillis());
    p.sync().provisionDevice("Synthetic handset", op.id());
}

std::set<std::string> listFiles(const fs::path& root) {
    std::set<std::string> out;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        const std::string rel = fs::relative(e.path(), root).string();
        if (rel.size() > 4 && (rel.compare(rel.size() - 4, 4, "-wal") == 0 || rel.compare(rel.size() - 4, 4, "-shm") == 0)) continue;
        out.insert(rel);
    }
    return out;
}

fs::path copyOf(const fs::path& src, const std::string& tag) {
    const fs::path dst = tempDir(tag) / "data";
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
    return dst;
}

// Constructs a fail-closed Platform; returns the error text ("" = started).
std::string startFailClosed(const fs::path& dir) {
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    c.autoCheckpointEvery = 0;
    c.requireExistingKeys = true;
    try {
        Platform p(c);
        return "";
    } catch (const std::exception& e) {
        return std::string(e.what()).empty() ? "error" : e.what();
    }
}

} // namespace

// ===========================================================================
// Permissions
// ===========================================================================
TLX_TEST(hosting_new_runtime_state_is_private_regardless_of_umask) {
    UmaskScope permissive(022);   // what a plain shell gives you
    const fs::path base = tempDir("perm");
    const fs::path dir = base / "TrustLedgerX" / "production-demo";   // parents do not exist yet
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    c.autoCheckpointEvery = 0;
    {
        Platform p(c);
        std::lock_guard<std::mutex> lock(p.mutex());
        const User op = p.auth().createUser("operator", "Operator", {Role::Operator}, kPassword);
        const std::string acct = p.accounts().open("Synthetic", Currency::INR, AccountKind::Customer, op.id()).id();
        TransactionSpec s;
        s.kind = "credit";
        s.amount = Money::parse("10", Currency::INR);
        s.destinationAccountId = acct;
        const auto txn = p.engine().submit(s, op.id()).txn;
        p.witnesses().checkpointNow(p.clock().nowMillis());
        const auto dev = p.sync().provisionDevice("Synthetic handset", op.id());
        const auto backup = p.backups().createBackup();
        const std::string report = p.backups().writeAuditReport("test");
        const std::string evidence = p.evidence().exportToFile(txn->id(), "test", (dir / "exports").string());

        CHECK_EQ(mode(base / "TrustLedgerX"), 0700);
        CHECK_EQ(mode(dir), 0700);
        CHECK_EQ(mode(dir / "keys"), 0700);
        CHECK_EQ(mode(dir / "keys" / "pii.key"), 0600);
        CHECK_EQ(mode(dir / "keys" / "org.key"), 0600);
        CHECK_EQ(mode(dir / "keys" / "backup.key"), 0600);
        CHECK_EQ(mode(dir / "trustledger.sqlite"), 0600);
        if (fs::exists(dir / "trustledger.sqlite-wal")) CHECK_EQ(mode(dir / "trustledger.sqlite-wal"), 0600);
        if (fs::exists(dir / "trustledger.sqlite-shm")) CHECK_EQ(mode(dir / "trustledger.sqlite-shm"), 0600);
        CHECK_EQ(mode(dir / "witnesses"), 0700);
        CHECK_EQ(mode(dir / "witnesses" / "witness-1"), 0700);
        CHECK_EQ(mode(dir / "witnesses" / "witness-1" / "witness.key"), 0600);
        CHECK_EQ(mode(dir / "witnesses" / "witness-1" / "witness.pub"), 0600);
        CHECK_EQ(mode(dir / "witnesses" / "witness-1" / "witness-log.jsonl"), 0600);
        CHECK_EQ(mode(dir / "devices"), 0700);
        CHECK_EQ(mode(dir / "devices" / (dev.id + ".key")), 0600);
        CHECK_EQ(mode(dir / "devices" / (dev.id + ".sqlite")), 0600);
        CHECK_EQ(mode(dir / "backups"), 0700);
        CHECK_EQ(mode(backup.path), 0600);
        CHECK_EQ(mode(dir / "reports"), 0700);
        CHECK_EQ(mode(report), 0600);
        CHECK_EQ(mode(dir / "exports"), 0700);
        CHECK_EQ(mode(evidence), 0600);
        // No plaintext snapshot or temp file is left behind.
        for (const auto& e : fs::directory_iterator(dir / "backups")) CHECK(e.path().extension() == ".tlxbak");
    }
}

TLX_TEST(hosting_existing_directories_are_not_chmodded) {
    UmaskScope permissive(022);
    const fs::path dir = tempDir("permexisting") / "data";
    fs::create_directories(dir);
    ::chmod(dir.c_str(), 0755);   // an existing development folder
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    { Platform p(c); }
    CHECK_EQ(mode(dir), 0755);                 // left exactly as it was
    CHECK_EQ(mode(dir / "keys"), 0700);        // newly created inside it
    CHECK_EQ(mode(dir / "keys" / "pii.key"), 0600);
}

TLX_TEST(hosting_keys_are_never_overwritten) {
    const fs::path dir = tempDir("nooverwrite");
    const fs::path key = dir / "org.key";
    const auto kp = crypto::Ed25519KeyPair::generate();
    kp.saveToFile(key.string());
    const std::string before = slurp(key);
    bool threw = false;
    try {
        crypto::Ed25519KeyPair::generate().saveToFile(key.string());
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(slurp(key) == before);
    threw = false;
    try {
        securefs::writeNewPrivateFile(key, "replacement\n");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(slurp(key) == before);
    // A malformed key is rejected by name, without echoing its content.
    const fs::path bad = dir / "bad.key";
    std::ofstream(bad) << "not-a-key-SYNTHETIC\n";
    try {
        crypto::Ed25519KeyPair::loadFromFile(bad.string());
        CHECK(false);
    } catch (const std::exception& e) {
        CHECK(std::string(e.what()).find("malformed") != std::string::npos);
        CHECK(std::string(e.what()).find("SYNTHETIC") == std::string::npos);
    }
}

// ===========================================================================
// TLX_REQUIRE_EXISTING_KEYS fail-closed startup
// ===========================================================================
TLX_TEST(hosting_fail_closed_accepts_a_complete_directory_and_creates_nothing) {
    const fs::path src = tempDir("fcsrc") / "data";
    initialiseDataDir(src);
    const fs::path dir = copyOf(src, "fcok");
    const auto before = listFiles(dir);
    const std::string keyBefore = slurp(dir / "keys" / "org.key");
    CHECK_EQ(startFailClosed(dir), std::string(""));
    CHECK(listFiles(dir) == before);
    CHECK(slurp(dir / "keys" / "org.key") == keyBefore);
}

TLX_TEST(hosting_fail_closed_refuses_missing_or_malformed_state) {
    const fs::path src = tempDir("fcsrc2") / "data";
    initialiseDataDir(src);
    std::string deviceId;
    for (const auto& e : fs::directory_iterator(src / "devices")) {
        if (e.path().extension() == ".key") deviceId = e.path().stem().string();
    }
    CHECK(!deviceId.empty());

    struct Case {
        const char* name;
        std::function<void(const fs::path&)> damage;
        std::string missing;        // must NOT be recreated
        const char* expectInError;
    };
    const std::vector<Case> cases = {
        {"pii.key missing", [](const fs::path& d) { fs::remove(d / "keys" / "pii.key"); }, "keys/pii.key", "keys/pii.key"},
        {"org.key missing", [](const fs::path& d) { fs::remove(d / "keys" / "org.key"); }, "keys/org.key", "keys/org.key"},
        {"backup.key missing", [](const fs::path& d) { fs::remove(d / "keys" / "backup.key"); }, "keys/backup.key", "keys/backup.key"},
        {"witness.key missing", [](const fs::path& d) { fs::remove(d / "witnesses" / "witness-1" / "witness.key"); },
         "witnesses/witness-1/witness.key", "witness.key"},
        {"witness dir missing", [](const fs::path& d) { fs::remove_all(d / "witnesses"); }, "witnesses", "witness"},
        {"witness log missing", [](const fs::path& d) { fs::remove(d / "witnesses" / "witness-1" / "witness-log.jsonl"); },
         "witnesses/witness-1/witness-log.jsonl", "witness-log.jsonl"},
        {"device key missing", [&](const fs::path& d) { fs::remove(d / "devices" / (deviceId + ".key")); },
         "devices/" + deviceId + ".key", "key missing"},
        {"device log missing", [&](const fs::path& d) { fs::remove(d / "devices" / (deviceId + ".sqlite")); },
         "devices/" + deviceId + ".sqlite", "log database missing"},
        {"database missing", [](const fs::path& d) { fs::remove(d / "trustledger.sqlite"); }, "trustledger.sqlite", "trustledger.sqlite"},
        {"pii.key malformed", [](const fs::path& d) {
             fs::remove(d / "keys" / "pii.key");
             std::ofstream(d / "keys" / "pii.key") << "zz\n";
         }, "", "malformed"},
        {"org.key malformed", [](const fs::path& d) {
             fs::remove(d / "keys" / "org.key");
             std::ofstream(d / "keys" / "org.key") << std::string(64, 'g') << "\n";
         }, "", "malformed"},
    };
    for (const auto& tc : cases) {
        const fs::path dir = copyOf(src, "fccase");
        tc.damage(dir);
        const auto before = listFiles(dir);
        const std::string err = startFailClosed(dir);
        CHECK(!err.empty());
        CHECK(err.find(tc.expectInError) != std::string::npos);
        CHECK(listFiles(dir) == before);                                   // nothing generated
        if (!tc.missing.empty()) CHECK(!fs::exists(dir / tc.missing));
        if (err.empty() || err.find(tc.expectInError) == std::string::npos || listFiles(dir) != before) {
            std::cout << "    case: " << tc.name << " -> " << err << "\n";
        }
    }
    // A missing data directory is reported, not created.
    const fs::path absent = tempDir("fcabsent") / "nowhere";
    CHECK(!startFailClosed(absent).empty());
    CHECK(!fs::exists(absent));
}

TLX_TEST(hosting_default_mode_still_initialises_a_fresh_directory) {
    // Development default is unchanged: a fresh directory gets new keys.
    const fs::path dir = tempDir("devdefault") / "data";
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    { Platform p(c); }
    CHECK(fs::exists(dir / "keys" / "pii.key"));
    CHECK(fs::exists(dir / "keys" / "org.key"));
    CHECK(fs::exists(dir / "keys" / "backup.key"));
    CHECK(fs::exists(dir / "witnesses" / "witness-1" / "witness.key"));
}

// ===========================================================================
// Login rate limiting
// ===========================================================================
TLX_TEST(login_limiter_locks_a_name_temporarily_and_doubles) {
    LoginRateLimitPolicy pol;
    pol.maxFailures = 5;
    pol.baseLockoutMs = 60'000;
    pol.maxLockoutMs = 15 * 60'000;
    pol.globalBurst = 1000;
    pol.globalPerMinute = 1000;
    LoginRateLimiter l(pol);
    std::int64_t t = 1'000'000;
    for (int i = 0; i < 5; ++i) {
        CHECK(l.tryBegin("alice", t).allowed);
        l.recordFailure("alice", t);
    }
    auto d = l.tryBegin("alice", t);
    CHECK(!d.allowed);
    CHECK_EQ(std::string(d.reason), std::string("account"));
    CHECK_EQ(d.retryAfterMs, std::int64_t{60'000});
    CHECK(!l.tryBegin("  ALICE ", t + 1).allowed);    // normalised: same name
    CHECK(l.tryBegin("bob", t).allowed);              // other names unaffected
    l.recordSuccess("bob", t);
    t += 60'001;                                      // lock expires: never permanent
    for (int i = 0; i < 5; ++i) {
        CHECK(l.tryBegin("alice", t).allowed);
        l.recordFailure("alice", t);
    }
    d = l.tryBegin("alice", t);
    CHECK(!d.allowed);
    CHECK_EQ(d.retryAfterMs, std::int64_t{120'000});  // second lockout doubles
    t += 120'001;
    CHECK(l.tryBegin("alice", t).allowed);
    l.recordSuccess("alice", t);                      // success clears the record
    for (int i = 0; i < 4; ++i) {
        CHECK(l.tryBegin("alice", t).allowed);
        l.recordFailure("alice", t);
    }
    CHECK(l.tryBegin("alice", t).allowed);            // only 4 failures since the success
    l.recordFailure("alice", t);
    // Failures spread wider than the window never lock.
    LoginRateLimiter slow(pol);
    std::int64_t u = 0;
    for (int i = 0; i < 20; ++i) {
        CHECK(slow.tryBegin("carol", u).allowed);
        slow.recordFailure("carol", u);
        u += pol.failureWindowMs / 4 + 1;
    }
}

TLX_TEST(login_limiter_counts_concurrent_attempts_and_caps_verifications) {
    LoginRateLimitPolicy pol;
    pol.maxFailures = 2;
    pol.globalBurst = 1000;
    pol.globalPerMinute = 1000;
    pol.maxConcurrentVerifications = 3;
    LoginRateLimiter l(pol);
    CHECK(l.tryBegin("dave", 0).allowed);
    CHECK(l.tryBegin("dave", 0).allowed);
    auto d = l.tryBegin("dave", 0);                   // 2 in flight == budget
    CHECK(!d.allowed);
    CHECK_EQ(std::string(d.reason), std::string("account"));
    CHECK(l.tryBegin("erin", 0).allowed);             // 3rd verification overall
    d = l.tryBegin("frank", 0);
    CHECK(!d.allowed);
    CHECK_EQ(std::string(d.reason), std::string("concurrency"));
    l.recordFailure("erin", 1);
    CHECK(l.tryBegin("frank", 1).allowed);
}

TLX_TEST(login_limiter_global_bucket_and_bounded_memory) {
    LoginRateLimitPolicy pol;
    pol.globalBurst = 3;
    pol.globalPerMinute = 60;   // one per second
    LoginRateLimiter g(pol);
    for (int i = 0; i < 3; ++i) {
        CHECK(g.tryBegin("user" + std::to_string(i), 0).allowed);
        g.recordFailure("user" + std::to_string(i), 0);
    }
    auto d = g.tryBegin("another", 0);
    CHECK(!d.allowed);
    CHECK_EQ(std::string(d.reason), std::string("global"));
    CHECK(d.retryAfterMs >= 1000);
    CHECK(g.tryBegin("another", 1'000).allowed);

    LoginRateLimitPolicy mem;
    mem.maxTrackedNames = 100;
    mem.globalBurst = 1e9;
    mem.globalPerMinute = 1e9;
    LoginRateLimiter m(mem);
    for (int i = 0; i < 5000; ++i) {
        const std::string name = "spray-" + std::to_string(i) + std::string(300, 'x');   // long names are truncated
        CHECK(m.tryBegin(name, i).allowed);
        m.recordFailure(name, i);
    }
    CHECK(m.trackedNames() <= 100);

    // Many threads at once: no crash, bounds hold.
    LoginRateLimiter shared(mem);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&shared, t] {
            for (int i = 0; i < 500; ++i) {
                const std::string name = "t" + std::to_string(t) + "-" + std::to_string(i % 40);
                if (shared.tryBegin(name, i).allowed) {
                    if (i % 3 == 0) shared.recordSuccess(name, i);
                    else shared.recordFailure(name, i);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK(shared.trackedNames() <= 100);
}

namespace {
struct LimitedApi {
    std::shared_ptr<ManualClock> clock = std::make_shared<ManualClock>(1'793'000'000'000);
    std::unique_ptr<Platform> p;
    std::unique_ptr<TlxApi> api;
    explicit LimitedApi(LoginRateLimitPolicy pol) {
        PlatformConfig c;
        c.dataDir = tempDir("ratelimit").string();
        c.startScheduler = false;
        c.autoCheckpointEvery = 0;
        c.clock = clock;
        p = std::make_unique<Platform>(c);
        api = std::make_unique<TlxApi>(*p, pol);
        std::lock_guard<std::mutex> lock(p->mutex());
        p->auth().createUser("admin", "Admin", {Role::Admin}, kPassword);
        p->auth().createUser("auditor", "Auditor", {Role::Auditor}, kPassword);
    }
    tetl::HttpResponse login(const std::string& user, const std::string& pw) {
        Value b = Value::object();
        b.set("username", Value(user));
        b.set("password", Value(pw));
        tetl::HttpRequest r;
        r.method = "POST";
        r.path = "/api/v2/auth/login";
        r.body = b.serialize();
        return api->handle(r);
    }
    tetl::HttpResponse health() {
        tetl::HttpRequest r;
        r.method = "GET";
        r.path = "/api/v2/health";
        return api->handle(r);
    }
};

std::string retryAfter(const tetl::HttpResponse& r) {
    for (const auto& [k, v] : r.headers) {
        if (k == "Retry-After") return v;
    }
    return "";
}
} // namespace

TLX_TEST(login_api_returns_429_and_recovers_after_the_lockout) {
    LoginRateLimitPolicy pol;
    pol.maxFailures = 3;
    pol.baseLockoutMs = 60'000;
    pol.globalBurst = 1000;
    pol.globalPerMinute = 1000;
    LimitedApi env(pol);
    for (int i = 0; i < 3; ++i) CHECK_EQ(env.login("admin", "wrong-password").status, 401);
    auto r = env.login("admin", kPassword);   // correct password, but the name is locked
    CHECK_EQ(r.status, 429);
    CHECK(r.body.find("\"code\":\"rate_limited\"") != std::string::npos);
    CHECK_EQ(retryAfter(r), std::string("60"));
    CHECK_EQ(env.login("auditor", kPassword).status, 200);   // other accounts unaffected
    // Unknown names behave exactly like real ones (no user enumeration).
    std::vector<int> unknown;
    for (int i = 0; i < 4; ++i) unknown.push_back(env.login("no-such-user", "x").status);
    CHECK(unknown == (std::vector<int>{401, 401, 401, 429}));
    const auto u = env.login("no-such-user", "x");
    CHECK(u.body.find("Too many sign-in attempts") != std::string::npos);
    CHECK(r.body.find("Too many sign-in attempts") != std::string::npos);
    env.clock->advanceMillis(60'001);
    r = env.login("admin", kPassword);
    CHECK_EQ(r.status, 200);
    CHECK(r.body.find("\"token\"") != std::string::npos);
    // Malformed bodies are validation errors and never reach the limiter's budget.
    tetl::HttpRequest bad;
    bad.method = "POST";
    bad.path = "/api/v2/auth/login";
    bad.body = "{not json";
    CHECK_EQ(env.api->handle(bad).status, 400);
}

TLX_TEST(login_password_checks_do_not_block_other_api_requests) {
    LoginRateLimitPolicy pol;
    pol.globalBurst = 1e9;
    pol.globalPerMinute = 1e9;
    pol.maxFailures = 1'000'000;
    pol.maxConcurrentVerifications = 4;
    LimitedApi env(pol);
    std::atomic<bool> stop{false};
    std::atomic<int> logins{0};
    std::vector<std::thread> attackers;
    for (int t = 0; t < 4; ++t) {
        attackers.emplace_back([&, t] {
            while (!stop.load()) {
                env.login("admin-" + std::to_string(t), "wrong-password");
                ++logins;
            }
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    long long worstMs = 0;
    int healthy = 0;
    for (int i = 0; i < 40; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        if (env.health().status == 200) ++healthy;
        worstMs = std::max<long long>(worstMs, std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::steady_clock::now() - t0).count());
    }
    stop = true;
    for (auto& a : attackers) a.join();
    CHECK_EQ(healthy, 40);
    CHECK(logins.load() >= 4);
    // Each PBKDF2 takes tens of milliseconds; with the old code every health
    // check waited behind them under the global mutex. Generous bound for CI.
    CHECK(worstMs < 400);
    if (worstMs >= 400) std::cout << "    worst health latency " << worstMs << " ms\n";
}

// ===========================================================================
// seed-demo --public-demo (drives the real CLI in temporary directories)
// ===========================================================================
#ifdef TLX_CLI_PATH
namespace {
struct CliRun {
    int exitCode{-1};
    std::string output;
};

CliRun runCli(const std::vector<std::string>& args, const std::string& dataDir) {
    std::vector<std::string> argv = {TLX_CLI_PATH};
    argv.insert(argv.end(), args.begin(), args.end());
    Child ch = spawnProcess(argv, {{"TLX_DATA_DIR", dataDir}},
                            {"TLX_REQUIRE_EXISTING_KEYS", "TLX_PII_KEY", "TLX_WITNESS_DIRS", "TLX_ALLOW_DEVICE_ATTACK_SIMULATION"});
    CliRun r;
    if (ch.pid <= 0) return r;
    r.output = readAll(ch.outFd, 60000);
    ::close(ch.outFd);
    int status = 0;
    if (!waitExit(ch.pid, 60000, status)) {
        killAndReap(ch.pid);
        return r;
    }
    r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return r;
}

std::int64_t countRows(Platform& p, const std::string& sql) {
    auto st = p.store().db().statement(sql);
    return st.stepRow() ? st.columnInt(0) : -1;
}

std::vector<std::string> passwordsIn(const fs::path& credFile) {
    std::vector<std::string> pw;
    std::ifstream in(credFile);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto sp = line.find_last_of(' ');
        if (sp != std::string::npos) pw.push_back(line.substr(sp + 1));
    }
    return pw;
}
} // namespace

TLX_TEST(public_demo_seed_has_no_scheduled_payment_and_keeps_passwords_quiet) {
    UmaskScope permissive(022);
    const fs::path dir = tempDir("pubdemo") / "production-demo";   // absolute, does not exist yet
    const CliRun r = runCli({"seed-demo", "--public-demo", "--quiet"}, dir.string());
    CHECK_EQ(r.exitCode, 0);
    CHECK(r.output.find("public-demo") != std::string::npos);
    const fs::path cred = dir / "demo-credentials.txt";
    CHECK(fs::exists(cred));
    CHECK_EQ(mode(cred), 0600);
    CHECK_EQ(mode(dir), 0700);
    const auto pws = passwordsIn(cred);
    CHECK_EQ(pws.size(), std::size_t{5});
    for (const auto& pw : pws) CHECK(r.output.find(pw) == std::string::npos);   // --quiet: never on the terminal

    // The initialised directory passes the fail-closed check and has no scheduled transaction.
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    c.requireExistingKeys = true;
    Platform p(c);
    std::lock_guard<std::mutex> lock(p.mutex());
    CHECK_EQ(countRows(p, "SELECT COUNT(*) FROM tlx_transactions WHERE scheduled_for IS NOT NULL"), std::int64_t{0});
    CHECK_EQ(countRows(p, "SELECT COUNT(*) FROM tlx_transactions WHERE state = 'scheduled'"), std::int64_t{0});
    // The useful demo flows are still there.
    CHECK(countRows(p, "SELECT COUNT(*) FROM tlx_transactions WHERE state = 'pending_approval'") >= 1);
    CHECK(countRows(p, "SELECT COUNT(*) FROM tlx_transactions WHERE state = 'completed'") >= 10);
    CHECK(countRows(p, "SELECT COUNT(*) FROM tlx_checkpoints") >= 1);
    CHECK_EQ(p.sync().devices().size(), std::size_t{2});
}

TLX_TEST(public_demo_seed_refuses_reuse_relative_paths_and_force) {
    const fs::path base = tempDir("pubreuse");
    const fs::path nonEmpty = base / "used";
    fs::create_directories(nonEmpty);
    std::ofstream(nonEmpty / "something.txt") << "x";
    CliRun r = runCli({"seed-demo", "--public-demo", "--quiet"}, nonEmpty.string());
    CHECK(r.exitCode != 0);
    CHECK(r.output.find("Refusing to reuse") != std::string::npos);
    CHECK(!fs::exists(nonEmpty / "trustledger.sqlite"));   // nothing was created
    CHECK(!fs::exists(nonEmpty / "keys"));
    r = runCli({"seed-demo", "--public-demo"}, "relative/data");
    CHECK(r.exitCode != 0);
    CHECK(r.output.find("absolute") != std::string::npos);
    r = runCli({"seed-demo", "--public-demo", "--force"}, (base / "fresh").string());
    CHECK_EQ(r.exitCode, 64);
    CHECK(!fs::exists(base / "fresh"));
}

TLX_TEST(standard_seed_still_schedules_the_payment) {
    const fs::path dir = tempDir("stdseed") / "data";
    const CliRun r = runCli({"seed-demo", "--quiet"}, dir.string());
    CHECK_EQ(r.exitCode, 0);
    for (const auto& pw : passwordsIn(dir / "demo-credentials.txt")) CHECK(r.output.find(pw) == std::string::npos);
    PlatformConfig c;
    c.dataDir = dir.string();
    c.startScheduler = false;
    Platform p(c);
    std::lock_guard<std::mutex> lock(p.mutex());
    CHECK_EQ(countRows(p, "SELECT COUNT(*) FROM tlx_transactions WHERE scheduled_for IS NOT NULL AND amount_minor = 500000"),
             std::int64_t{1});
    // A second seed never overwrites the credentials file.
    const std::string credBefore = slurp(dir / "demo-credentials.txt");
    const CliRun again = runCli({"seed-demo", "--force", "--quiet"}, dir.string());
    CHECK(again.exitCode != 0);
    CHECK(slurp(dir / "demo-credentials.txt") == credBefore);
}
#endif

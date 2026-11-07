// TrustLedger X — services/Platform.cpp (composition root + observers + scheduler)
#include "tlx/services/Platform.h"

#include "services/EncryptionManager.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/Analytics.h"
#include "tlx/services/AuthService.h"
#include "tlx/services/BackupService.h"
#include "tlx/services/EvidenceService.h"
#include "tlx/services/Forensics.h"
#include "tlx/services/Integrity.h"
#include "tlx/services/Records.h"
#include "tlx/services/Sync.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/services/Witness.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"
#include "util/Hex.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>

namespace tlx {

namespace fs = std::filesystem;

namespace {

std::string envOr(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v && *v ? std::string(v) : fallback;
}

// Loads a 32-byte hex secret from `path`, generating it on first run with
// mode 0600. Secrets are NEVER compiled into the program.
std::string loadOrCreateSecretHex(const std::string& path) {
    if (fs::exists(path)) {
        std::ifstream in(path);
        std::string hex;
        std::getline(in, hex);
        while (!hex.empty() && (hex.back() == '\n' || hex.back() == '\r' || hex.back() == ' ')) hex.pop_back();
        if (hex.size() != 64) throw CryptographicException("Key file " + path + " is malformed.");
        return hex;
    }
    fs::create_directories(fs::path(path).parent_path());
    const std::string hex = randomHex(32);
    {
        std::ofstream out(path, std::ios::trunc);
        out << hex << "\n";
        if (!out) throw CryptographicException("Unable to create key file " + path);
    }
    ::chmod(path.c_str(), 0600);
    return hex;
}

} // namespace

PlatformConfig PlatformConfig::fromEnvironment() {
    PlatformConfig c;
    c.dataDir = envOr("TLX_DATA_DIR", c.dataDir);
    const std::string witnesses = envOr("TLX_WITNESS_DIRS", "");
    std::stringstream ss(witnesses);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) c.witnessDirs.push_back(item);
    }
    c.witnessQuorum = static_cast<std::size_t>(std::stoul(envOr("TLX_WITNESS_QUORUM", "1")));
    c.orgName = envOr("TLX_ORG_NAME", c.orgName);
    c.threads = static_cast<std::size_t>(std::stoul(envOr("TLX_THREADS", "0")));
    c.allowDeviceAttackSimulation = envOr("TLX_ALLOW_DEVICE_ATTACK_SIMULATION", "") == "1";
    return c;
}

Platform::Platform(PlatformConfig config) : m_config(std::move(config)) {
    m_clock = m_config.clock ? m_config.clock : std::make_shared<SystemClock>();
    fs::create_directories(m_config.dataDir);
    const std::string keys = m_config.dataDir + "/keys";

    const std::string piiHex = envOr("TLX_PII_KEY", "");
    m_pii = std::make_unique<tetl::EncryptionManager>(
        !piiHex.empty() && !m_config.sandbox ? piiHex : loadOrCreateSecretHex(keys + "/pii.key"));
    const std::string orgKeyPath = keys + "/org.key";
    if (fs::exists(orgKeyPath)) {
        m_orgKey = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::loadFromFile(orgKeyPath));
    } else {
        fs::create_directories(keys);
        m_orgKey = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::generate());
        m_orgKey->saveToFile(orgKeyPath);
    }

    m_store = std::make_unique<Store>(m_config.dataDir + "/trustledger.sqlite", *m_pii);
    m_pool = std::make_unique<ThreadPool>(m_config.threads ? m_config.threads : std::thread::hardware_concurrency());
    m_factory = std::make_unique<TransactionFactory>(*m_clock);

    if (m_config.witnessDirs.empty()) m_config.witnessDirs.push_back(m_config.dataDir + "/witnesses/witness-1");
    std::vector<std::unique_ptr<CheckpointWitness>> ws;
    for (std::size_t i = 0; i < m_config.witnessDirs.size(); ++i) {
        ws.push_back(std::make_unique<DirectoryWitness>("witness-" + std::to_string(i + 1), m_config.witnessDirs[i]));
    }
    m_witnesses = std::make_unique<WitnessCoordinator>(*m_store, std::move(ws), m_config.witnessQuorum);

    m_engine = std::make_unique<TransactionEngine>(*m_store, *m_clock, *m_factory, m_bus);
    m_accounts = std::make_unique<AccountService>(*m_store, *m_clock, m_bus);
    m_auth = std::make_unique<AuthService>(*m_store, *m_clock);
    m_integrity = std::make_unique<IntegrityEngine>(*m_store, *m_clock, *m_factory, *m_pool, m_witnesses.get());
    m_evidence = std::make_unique<EvidenceService>(*m_store, *m_clock, *m_factory, m_witnesses.get(), *m_orgKey,
                                                   m_config.orgName);
    m_reconciliation = std::make_unique<ReconciliationService>(*m_store);
    m_analytics = std::make_unique<AnalyticsService>(*m_store, *m_factory, *m_clock);
    m_metrics = std::make_unique<LiveMetrics>();
    m_sync = std::make_unique<SyncService>(*m_store, *m_clock, *m_engine, *m_accounts, m_bus, *m_orgKey,
                                           m_config.dataDir + "/devices");
    m_forensics = std::make_unique<ForensicLab>(*this, m_config.dataDir + "/sandbox");
    m_backups = std::make_unique<BackupService>(*this, m_config.dataDir + "/backups", keys + "/backup.key");

    // System accounts exist from the start so balances always sum to zero.
    for (Currency c : supportedCurrencies()) AccountRepository(*m_store).ensureExternal(c, m_clock->nowMillis());
    {
        SettingsRepository settings(*m_store);
        if (!settings.get("approval_validity_ms")) settings.savePolicy(ApprovalPolicy());
    }

    wireObservers();
    if (m_config.startScheduler) m_scheduler = std::thread([this] { schedulerLoop(); });
}

Platform::~Platform() {
    m_stop = true;
    m_wake.notify_all();
    if (m_scheduler.joinable()) m_scheduler.join();   // must finish before members are destroyed
    m_subscriptions.clear();
}

// ---------------------------------------------------------------------------
// OBSERVER wiring: four independent subscribers to the same event stream.
// ---------------------------------------------------------------------------
void Platform::wireObservers() {
    // 1. Audit service: human-readable audit trail (cross-referenced to chain seq).
    m_subscriptions.push_back(m_bus.subscribe("audit", [this](const DomainEvent& e) {
        AuditEntry a;
        a.atMs = e.atMs;
        a.actor = e.actor;
        a.category = e.type.substr(0, e.type.find('.'));
        a.message = e.summary;
        a.subjectId = e.subjectId;
        a.chainSeq = e.chainSeq;
        AuditLogRepository(*m_store).add(a);
    }));
    // 2. Notification service: role-targeted inbox entries.
    m_subscriptions.push_back(m_bus.subscribe("notifications", [this](const DomainEvent& e) {
        std::string role;
        std::string message;
        if (e.type == "txn.submitted" && e.data.getOptionalString("state") == "pending_approval") {
            role = "approver";
            message = e.summary + " needs " + std::to_string(e.data.find("requiredApprovals")->asInt()) + " approval(s).";
        } else if (e.type == "txn.approved") {
            role = "operator";
            message = "Approved and ready to execute: " + e.subjectId;
        } else if (e.type == "txn.failed") {
            role = "operator";
            message = e.summary + " (" + e.subjectId + ")";
        } else if (e.type == "sync.equivocation" || e.type == "dispute.opened") {
            role = "admin";
            message = e.summary;
        }
        if (role.empty()) return;
        Notification n;
        n.id = randomId("NTF", 6);
        n.role = role;
        n.message = message;
        n.subjectId = e.subjectId;
        n.createdAtMs = e.atMs;
        DocumentRepository<Notification>(*m_store).put(n, e.atMs);
    }));
    // 3. Analytics: lock-free live counters.
    m_subscriptions.push_back(m_bus.subscribe("analytics", [this](const DomainEvent& e) { m_metrics->onEvent(e); }));
    // 4. Integrity monitor: decides when a new witness checkpoint is due.
    m_subscriptions.push_back(m_bus.subscribe("integrity", [this](const DomainEvent&) {
        m_eventsSinceCheckpoint.fetch_add(1, std::memory_order_relaxed);
        m_wake.notify_one();
    }));
}

// ---------------------------------------------------------------------------
// Background scheduler
// ---------------------------------------------------------------------------
void Platform::tick() {
    // Caller must hold mutex().
    m_engine->runDue();
    if (m_config.autoCheckpointEvery > 0 && m_eventsSinceCheckpoint.load() >= m_config.autoCheckpointEvery) {
        m_witnesses->checkpointNow(m_clock->nowMillis());
        m_eventsSinceCheckpoint = 0;
    }
    const std::int64_t now = m_clock->nowMillis();
    if (now - m_lastReconciliationAt >= 60'000) {
        auto report = std::make_unique<ReconciliationReport>(m_reconciliation->reconcile(now));
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_lastReconciliation = std::move(report);
        m_lastReconciliationAt = now;
    }
}

void Platform::schedulerLoop() {
    while (!m_stop) {
        {
            std::unique_lock<std::mutex> lock(m_wakeMutex);
            m_wake.wait_for(lock, std::chrono::milliseconds(m_config.schedulerIntervalMs), [this] { return m_stop.load(); });
        }
        if (m_stop) break;
        try {
            std::lock_guard<std::mutex> lock(m_mutex);
            tick();
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            if (m_lastSchedulerError != e.what()) std::cerr << "[tlx scheduler] " << e.what() << "\n";
            m_lastSchedulerError = e.what();
        }
    }
}

std::optional<ReconciliationReport> Platform::lastReconciliation() const {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    if (!m_lastReconciliation) return std::nullopt;
    return *m_lastReconciliation;
}

std::string Platform::lastSchedulerError() const {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    return m_lastSchedulerError;
}

} // namespace tlx

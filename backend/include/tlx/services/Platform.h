#pragma once
// ===========================================================================
// TrustLedger X — services/Platform.h
//
// COMPOSITION ROOT (dependency injection by hand). Platform owns every
// long-lived object and wires them together in ONE place; services receive
// references to exactly what they need and never construct their own
// dependencies. Tests build the same graph with a ManualClock and temp dirs.
//
// Ownership map (all std::unique_ptr / values — no raw owning pointers):
//
//   Platform
//    ├─ Clock (shared_ptr: may be shared with a test harness)
//    ├─ EncryptionManager (PII key)     ├─ org Ed25519 key
//    ├─ Store (SQLite connection)       ├─ DomainEventBus + Subscriptions
//    ├─ ThreadPool                      ├─ TransactionFactory
//    ├─ WitnessCoordinator ─ owns DirectoryWitness objects
//    ├─ TransactionEngine, AccountService, AuthService
//    ├─ IntegrityEngine, EvidenceService, ReconciliationService
//    ├─ AnalyticsService, LiveMetrics, SyncService, ForensicLab
//    └─ Scheduler thread (std::thread + condition_variable), joined in ~Platform
//
// Members are declared in dependency order; C++ destroys them in REVERSE
// order, so the scheduler thread stops before the services it uses die.
//
// Concurrency contract: the HTTP layer and the scheduler acquire mutex()
// around every service call (single SQLite writer). Long CPU work inside a
// call (parallel verification, batch evidence checks) uses the ThreadPool on
// immutable copies of data only.
// ===========================================================================

#include <cstdint>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "tlx/core/Concurrency.h"
#include "tlx/services/UnitOfWork.h"

namespace tetl {
class EncryptionManager;
}

namespace tlx {

class Clock;
class Store;
class TransactionFactory;
class TransactionEngine;
class AccountService;
class AuthService;
class WitnessCoordinator;
class IntegrityEngine;
class EvidenceService;
class ReconciliationService;
class AnalyticsService;
class LiveMetrics;
class SyncService;
class ForensicLab;
class BackupService;
struct ReconciliationReport;
namespace crypto {
class Ed25519KeyPair;
}

struct PlatformConfig {
    std::string dataDir = "data/tlx";
    std::vector<std::string> witnessDirs;          // default: <dataDir>/witnesses/w1
    std::size_t witnessQuorum = 1;
    std::string orgName = "TrustLedger X Demo Organisation";
    std::size_t threads = 0;                       // 0 = hardware concurrency
    bool startScheduler = true;
    std::int64_t schedulerIntervalMs = 1000;
    std::int64_t autoCheckpointEvery = 25;         // events between witness checkpoints (0 = off)
    bool sandbox = false;
    // Allows POST /sync/devices/:id/equivocate (writes a forged event into a
    // device log of this platform). Off by default; enable only for a
    // disposable demo data directory.
    bool allowDeviceAttackSimulation = false;
    // Fail-closed hosting mode (TLX_REQUIRE_EXISTING_KEYS=1): the data
    // directory, trustledger.sqlite, keys/pii.key, keys/org.key,
    // keys/backup.key, every configured witness key and the key + log of every
    // registered device must already exist and be well-formed. Nothing is
    // generated or overwritten; a missing or malformed item stops startup.
    // Use it for an initialised instance and for every restored copy.
    bool requireExistingKeys = false;
    std::shared_ptr<Clock> clock;                  // null = SystemClock

    // Environment overrides: TLX_DATA_DIR, TLX_WITNESS_DIRS (comma separated),
    // TLX_WITNESS_QUORUM, TLX_ORG_NAME, TLX_THREADS,
    // TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1, TLX_REQUIRE_EXISTING_KEYS=1.
    static PlatformConfig fromEnvironment();
};

class Platform {
public:
    explicit Platform(PlatformConfig config);
    ~Platform();
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    std::mutex& mutex() noexcept { return m_mutex; }
    const PlatformConfig& config() const noexcept { return m_config; }

    const Clock& clock() const noexcept { return *m_clock; }
    Store& store() noexcept { return *m_store; }
    DomainEventBus& events() noexcept { return m_bus; }
    ThreadPool& pool() noexcept { return *m_pool; }
    const TransactionFactory& factory() const noexcept { return *m_factory; }
    TransactionEngine& engine() noexcept { return *m_engine; }
    AccountService& accounts() noexcept { return *m_accounts; }
    AuthService& auth() noexcept { return *m_auth; }
    WitnessCoordinator& witnesses() noexcept { return *m_witnesses; }
    IntegrityEngine& integrity() noexcept { return *m_integrity; }
    EvidenceService& evidence() noexcept { return *m_evidence; }
    ReconciliationService& reconciliation() noexcept { return *m_reconciliation; }
    AnalyticsService& analytics() noexcept { return *m_analytics; }
    LiveMetrics& liveMetrics() noexcept { return *m_metrics; }
    SyncService& sync() noexcept { return *m_sync; }
    ForensicLab& forensics() noexcept { return *m_forensics; }
    BackupService& backups() noexcept { return *m_backups; }
    const crypto::Ed25519KeyPair& organizationKey() const noexcept { return *m_orgKey; }

    std::int64_t eventsSinceCheckpoint() const noexcept { return m_eventsSinceCheckpoint.load(); }
    std::optional<ReconciliationReport> lastReconciliation() const;
    std::string lastSchedulerError() const;

    // One scheduler tick (also callable directly from tests/CLI).
    void tick();

private:
    void schedulerLoop();
    void wireObservers();
    void verifyRecordedState();

    PlatformConfig m_config;
    std::shared_ptr<Clock> m_clock;
    std::mutex m_mutex;
    std::unique_ptr<tetl::EncryptionManager> m_pii;
    std::unique_ptr<crypto::Ed25519KeyPair> m_orgKey;
    std::unique_ptr<Store> m_store;
    DomainEventBus m_bus;
    std::unique_ptr<ThreadPool> m_pool;
    std::unique_ptr<TransactionFactory> m_factory;
    std::unique_ptr<WitnessCoordinator> m_witnesses;
    std::unique_ptr<TransactionEngine> m_engine;
    std::unique_ptr<AccountService> m_accounts;
    std::unique_ptr<AuthService> m_auth;
    std::unique_ptr<IntegrityEngine> m_integrity;
    std::unique_ptr<EvidenceService> m_evidence;
    std::unique_ptr<ReconciliationService> m_reconciliation;
    std::unique_ptr<AnalyticsService> m_analytics;
    std::unique_ptr<LiveMetrics> m_metrics;
    std::unique_ptr<SyncService> m_sync;
    std::unique_ptr<ForensicLab> m_forensics;
    std::unique_ptr<BackupService> m_backups;
    std::vector<DomainEventBus::Subscription> m_subscriptions;

    std::atomic<std::int64_t> m_eventsSinceCheckpoint{0};
    mutable std::mutex m_statusMutex;
    std::unique_ptr<ReconciliationReport> m_lastReconciliation;
    std::int64_t m_lastReconciliationAt{0};
    std::string m_lastSchedulerError;

    std::atomic<bool> m_stop{false};
    std::mutex m_wakeMutex;
    std::condition_variable m_wake;
    std::thread m_scheduler;   // declared LAST: started last, joined first
};

} // namespace tlx

#pragma once
// ===========================================================================
// TrustLedger X — services/Sync.h
//
// Offline, multi-device operation (milestone M4): device logs, spending
// envelopes (reserved funds, an application of the escrow/demarcation idea),
// conflict handling and signed finality receipts.
//
// CONSISTENCY MODEL (also in docs/SYNC_PROTOCOL.md)
//   * Each device keeps its OWN append-only, hash-linked, Ed25519-signed log:
//       hash_i = SHA-256("TLX-OFFLINE-v1|" + hash_{i-1} + "|" + payload_i)
//     giving a total order PER DEVICE (deviceSeq). There is NO global order
//     while devices are disconnected; wall-clock timestamps are advisory.
//   * Cross-device causality is captured only by baseServerSeq: the server
//     chain position the device had seen when it recorded the event. Two
//     events are CONCURRENT if neither device had seen the other's effect.
//   * The server establishes the final order when it merges (its own chain
//     seq), and returns a signed FINALITY RECEIPT per event.
//
// FINALITY CLASSES of an offline transaction
//   applied_final        covered by a pre-authorized spending envelope:
//                        funds were moved to a per-device hold account
//                        BEFORE going offline, so the device can promise
//                        the payment locally and the merge cannot fail.
//   applied_provisional  not covered; applied at merge because funds were
//                        available.
//   conflict             not covered and funds/concurrency do not allow it;
//                        HELD for an explicit human decision (never silently
//                        dropped or overwritten).
//   duplicate            the same event (eventId / idempotency key) was
//                        already merged — returns the earlier outcome.
//   equivocation         the device signed two different events with the same
//                        sequence number: a self-contained cryptographic
//                        proof of misbehaviour; the device is suspended.
//   rejected             bad signature / broken device chain.
//
// RECOVERY: each event is merged in its own SQLite transaction together with
// the device cursor, so an interrupted sync resumes exactly where it stopped
// and never applies an event twice.
//
// The DeviceNode class SIMULATES a field device in-process (own SQLite file,
// own key). A real deployment would run the same logic on the device; the
// server-side SyncService is unchanged.
// ===========================================================================

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tlx/core/Money.h"
#include "tlx/core/Paged.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/services/Records.h"
#include "tlx/services/UnitOfWork.h"

namespace tetl {
class Database;
}

namespace tlx {

class Store;
class Clock;
class TransactionEngine;
class AccountService;

struct OfflineEvent {
    std::int64_t deviceSeq{0};
    std::string eventId;
    std::string prevHash;
    std::string hash;
    std::string payload;     // canonical JSON (tlx-offline/1)
    std::string signature;   // device Ed25519 over hash
    std::int64_t recordedAtMs{0};
    std::string outcome;     // filled from receipts on the device

    static std::string computeHash(const std::string& prevHash, const std::string& payload);
};

struct DeviceManifest {
    std::string deviceId;
    std::int64_t headSeq{0};
    std::string headHash;
    std::int64_t unacknowledged{0};
};

// ---------------------------------------------------------------------------
class DeviceNode {
public:
    // allowCreate = false: the device key and log must already exist
    // (TLX_REQUIRE_EXISTING_KEYS=1); nothing is generated.
    DeviceNode(const std::string& directory, const std::string& deviceId, bool allowCreate = true);
    ~DeviceNode();
    DeviceNode(const DeviceNode&) = delete;
    DeviceNode& operator=(const DeviceNode&) = delete;

    const std::string& id() const noexcept { return m_id; }
    std::string publicKey() const { return m_key->publicKeyHex(); }

    void installEnvelope(const SpendingEnvelope& envelope, const std::string& pinnedOrgKey);
    std::vector<SpendingEnvelope> envelopes() const;
    std::int64_t envelopeRemaining(const std::string& envelopeId) const;

    struct Spend {
        std::string kind;             // debit | transfer
        Money amount;
        std::string sourceAccountId;
        std::string destinationAccountId;
        std::string recordedBy;
        std::string idempotencyKey;
    };
    // Records an event in the local signed log. Uses an envelope automatically
    // when one for the source account has enough remaining balance.
    OfflineEvent record(const Spend& spend, std::int64_t nowMs);

    // Simulation of a compromised/buggy device: signs a DIFFERENT event that
    // reuses an existing sequence number (equivocation).
    OfflineEvent forgeEquivocation(std::int64_t deviceSeq, const Spend& spend, std::int64_t nowMs);

    std::vector<OfflineEvent> unacknowledged() const;
    std::vector<OfflineEvent> all() const;
    DeviceManifest manifest() const;
    void setBaseServerSeq(std::int64_t seq);
    std::int64_t baseServerSeq() const;
    // Applies a signed receipt; returns the number of events acknowledged.
    std::size_t applyReceipt(const std::string& receiptJson, const std::string& signature, const std::string& orgKey);

private:
    std::string meta(const std::string& key, const std::string& fallback) const;
    void setMeta(const std::string& key, const std::string& value);

    std::string m_id;
    std::string m_dir;
    std::unique_ptr<crypto::Ed25519KeyPair> m_key;
    std::unique_ptr<tetl::Database> m_db;
};

// ---------------------------------------------------------------------------
class SyncService {
public:
    SyncService(Store& store, const Clock& clock, TransactionEngine& engine, AccountService& accounts,
                DomainEventBus& bus, const crypto::Ed25519KeyPair& orgKey, std::string devicesDir,
                bool requireExistingDeviceState = false);
    ~SyncService();

    DeviceRecord provisionDevice(const std::string& name, const std::string& actorId);   // simulated device
    DeviceRecord setOnline(const std::string& deviceId, bool online, const std::string& actorId);
    DeviceRecord reinstate(const std::string& deviceId, const std::string& actorId);
    std::vector<DeviceRecord> devices() const;
    DeviceNode& node(const std::string& deviceId);

    SpendingEnvelope allocateEnvelope(const std::string& deviceId, const std::string& accountId, const Money& amount,
                                      const std::string& actorId, std::int64_t validityMs);
    SpendingEnvelope releaseEnvelope(const std::string& envelopeId, const std::string& actorId);
    std::vector<SpendingEnvelope> envelopes(const std::string& deviceId) const;

    OfflineEvent recordOffline(const std::string& deviceId, const DeviceNode::Spend& spend);

    struct SyncOptions {
        std::optional<std::size_t> interruptAfter;   // fault injection: stop after N merged events
        bool dropReceipt{false};                      // simulate a lost acknowledgement
    };
    SyncSession synchronize(const std::string& deviceId, const std::string& actorId, const SyncOptions& opts);

    PagedResult<SyncConflict> conflicts(PageRequest page, const std::string& status) const;
    SyncConflict resolveConflict(const std::string& conflictId, const std::map<std::string, bool>& acceptByEvent,
                                 const std::string& note, const std::string& actorId);
    PagedResult<SyncSession> sessions(PageRequest page, const std::string& deviceId) const;
    std::vector<tetl::json::Value> serverEvents(const std::string& deviceId) const;

private:
    struct Merge;   // per-event merge helper (defined in .cpp)
    DeviceRecord requireDevice(const std::string& deviceId) const;
    std::string holdAccountFor(const std::string& deviceId, Currency c, const std::string& actorId);

    Store& m_store;
    const Clock& m_clock;
    TransactionEngine& m_engine;
    AccountService& m_accounts;
    DomainEventBus& m_bus;
    const crypto::Ed25519KeyPair& m_orgKey;
    std::string m_devicesDir;
    bool m_requireExisting{false};   // TLX_REQUIRE_EXISTING_KEYS=1: never regenerate a registered device
    std::map<std::string, std::unique_ptr<DeviceNode>> m_nodes;
    mutable DocumentRepository<DeviceRecord> m_devices;
    mutable DocumentRepository<SpendingEnvelope> m_envelopes;
    mutable DocumentRepository<SyncConflict> m_conflicts;
    mutable DocumentRepository<SyncSession> m_sessions;
};

} // namespace tlx

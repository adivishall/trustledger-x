// TrustLedger X — services/Sync.cpp
#include "tlx/services/Sync.h"

#include "repositories/Database.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/core/SecureFiles.h"
#include "tlx/services/TransactionEngine.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <algorithm>
#include <filesystem>

namespace tlx {

using tetl::json::Value;
namespace fs = std::filesystem;

namespace {
const std::string kGenesis(64, '0');

std::int64_t num(const Value& v, const char* k) {
    const Value* f = v.find(k);
    return f ? f->asInt(0) : 0;
}
} // namespace

std::string OfflineEvent::computeHash(const std::string& prevHash, const std::string& payload) {
    return crypto::sha256Hex("TLX-OFFLINE-v1|" + prevHash + "|" + payload);
}

// ===========================================================================
// DeviceNode (simulated field device)
// ===========================================================================
DeviceNode::DeviceNode(const std::string& directory, const std::string& deviceId, bool allowCreate)
    : m_id(deviceId), m_dir(directory) {
    const std::string keyPath = m_dir + "/" + m_id + ".key";
    const std::string dbPath = m_dir + "/" + m_id + ".sqlite";
    if (allowCreate) {
        securefs::createPrivateDirectories(m_dir);
    } else if (!fs::exists(keyPath) || !fs::exists(dbPath)) {
        throw StorageException("Required device state missing for " + m_id + " in " + m_dir +
                               " (key and/or log); TLX_REQUIRE_EXISTING_KEYS=1 forbids generating a replacement.");
    }
    if (fs::exists(keyPath)) {
        m_key = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::loadFromFile(keyPath));
    } else {
        m_key = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::generate());
        m_key->saveToFile(keyPath);   // exclusive create, 0600
    }
    securefs::ensurePrivateFile(dbPath);   // SQLite then keeps 0600 for -wal/-shm too
    m_db = std::make_unique<tetl::Database>(dbPath);
    m_db->exec(R"SQL(
        CREATE TABLE IF NOT EXISTS device_log (
            seq INTEGER NOT NULL, event_id TEXT NOT NULL UNIQUE, prev_hash TEXT NOT NULL, hash TEXT NOT NULL,
            payload TEXT NOT NULL, signature TEXT NOT NULL, recorded_at INTEGER NOT NULL,
            acked INTEGER NOT NULL DEFAULT 0, outcome TEXT NOT NULL DEFAULT '', forged INTEGER NOT NULL DEFAULT 0);
        CREATE TABLE IF NOT EXISTS envelopes (id TEXT PRIMARY KEY, body TEXT NOT NULL, remaining INTEGER NOT NULL);
        CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
    )SQL");
}

DeviceNode::~DeviceNode() = default;

std::string DeviceNode::meta(const std::string& key, const std::string& fallback) const {
    auto st = m_db->statement("SELECT value FROM meta WHERE key = ?1");
    st.bind(1, key);
    return st.stepRow() ? st.columnText(0) : fallback;
}

void DeviceNode::setMeta(const std::string& key, const std::string& value) {
    auto st = m_db->statement("INSERT INTO meta (key, value) VALUES (?1,?2) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    st.bind(1, key);
    st.bind(2, value);
    st.step();
}

void DeviceNode::setBaseServerSeq(std::int64_t seq) { setMeta("base_server_seq", std::to_string(seq)); }
std::int64_t DeviceNode::baseServerSeq() const { return std::stoll(meta("base_server_seq", "0")); }

void DeviceNode::installEnvelope(const SpendingEnvelope& env, const std::string& pinnedOrgKey) {
    // The device trusts only grants signed by the organization key pinned at provisioning.
    if (env.signerPublicKey != pinnedOrgKey ||
        !crypto::Ed25519KeyPair::verifyHex(pinnedOrgKey, env.grantMessage(), env.signature)) {
        throw CryptographicException("Envelope grant is not signed by the pinned organization key.");
    }
    auto st = m_db->statement(
        "INSERT INTO envelopes (id, body, remaining) VALUES (?1,?2,?3) ON CONFLICT(id) DO UPDATE SET body=excluded.body, "
        "remaining=CASE WHEN ?4 = 'released' THEN 0 ELSE envelopes.remaining END");
    st.bind(1, env.id);
    st.bind(2, DocumentTraits<SpendingEnvelope>::toJson(env).serialize());
    st.bind(3, env.status == "active" ? env.amountMinor : 0);
    st.bind(4, env.status);
    st.step();
}

std::vector<SpendingEnvelope> DeviceNode::envelopes() const {
    auto st = m_db->statement("SELECT body FROM envelopes ORDER BY id");
    std::vector<SpendingEnvelope> out;
    while (st.stepRow()) out.push_back(DocumentTraits<SpendingEnvelope>::fromJson(tetl::json::parse(st.columnText(0))));
    return out;
}

std::int64_t DeviceNode::envelopeRemaining(const std::string& envelopeId) const {
    auto st = m_db->statement("SELECT remaining FROM envelopes WHERE id = ?1");
    st.bind(1, envelopeId);
    return st.stepRow() ? st.columnInt(0) : 0;
}

OfflineEvent DeviceNode::record(const Spend& spend, std::int64_t nowMs) {
    if (!spend.amount.isPositive()) throw ValidationException("Offline amount must be positive.");
    if (spend.kind != "debit" && spend.kind != "transfer") {
        throw ValidationException("Offline devices may record only debits and transfers.");
    }
    tetl::Database::TransactionGuard tx(*m_db);
    // Choose an envelope that can cover the spend (locally final).
    std::string envelopeId;
    {
        auto st = m_db->statement("SELECT id, body, remaining FROM envelopes WHERE remaining >= ?1 ORDER BY remaining");
        st.bind(1, spend.amount.minorUnits());
        while (st.stepRow()) {
            const auto env = DocumentTraits<SpendingEnvelope>::fromJson(tetl::json::parse(st.columnText(1)));
            if (env.accountId == spend.sourceAccountId && env.currency == currencyCode(spend.amount.currency()) &&
                env.status == "active" && env.expiresAtMs > nowMs) {
                envelopeId = env.id;
                break;
            }
        }
    }
    if (!envelopeId.empty()) {
        auto upd = m_db->statement("UPDATE envelopes SET remaining = remaining - ?2 WHERE id = ?1");
        upd.bind(1, envelopeId);
        upd.bind(2, spend.amount.minorUnits());
        upd.step();
    }
    OfflineEvent e;
    auto last = m_db->statement("SELECT seq, hash FROM device_log WHERE forged = 0 ORDER BY seq DESC LIMIT 1");
    e.deviceSeq = last.stepRow() ? last.columnInt(0) + 1 : 1;
    e.prevHash = e.deviceSeq > 1 ? last.columnText(1) : kGenesis;
    e.eventId = randomId("OFE", 8);
    e.recordedAtMs = nowMs;
    const std::int64_t lamport = std::stoll(meta("lamport", "0")) + 1;
    setMeta("lamport", std::to_string(lamport));
    Value p = Value::object();
    p.set("schema", Value("tlx-offline/1"));
    p.set("deviceId", Value(m_id));
    p.set("deviceSeq", Value(e.deviceSeq));
    p.set("eventId", Value(e.eventId));
    p.set("kind", Value(spend.kind));
    p.set("amountMinor", Value(spend.amount.minorUnits()));
    p.set("currency", Value(currencyCode(spend.amount.currency())));
    p.set("source", Value(spend.sourceAccountId));
    p.set("destination", Value(spend.destinationAccountId));
    p.set("idempotencyKey", Value(spend.idempotencyKey.empty() ? e.eventId : spend.idempotencyKey));
    p.set("envelopeId", Value(envelopeId));
    p.set("baseServerSeq", Value(baseServerSeq()));
    p.set("lamport", Value(lamport));
    p.set("recordedBy", Value(spend.recordedBy));
    p.set("recordedAtMs", Value(nowMs));
    e.payload = p.serialize();
    e.hash = OfflineEvent::computeHash(e.prevHash, e.payload);
    e.signature = m_key->signHex(e.hash);
    e.outcome = envelopeId.empty() ? "pending_provisional" : "pending_final";
    auto ins = m_db->statement(
        "INSERT INTO device_log (seq, event_id, prev_hash, hash, payload, signature, recorded_at, outcome) "
        "VALUES (?1,?2,?3,?4,?5,?6,?7,?8)");
    ins.bind(1, e.deviceSeq);
    ins.bind(2, e.eventId);
    ins.bind(3, e.prevHash);
    ins.bind(4, e.hash);
    ins.bind(5, e.payload);
    ins.bind(6, e.signature);
    ins.bind(7, nowMs);
    ins.bind(8, e.outcome);
    ins.step();
    tx.commit();
    return e;
}

OfflineEvent DeviceNode::forgeEquivocation(std::int64_t deviceSeq, const Spend& spend, std::int64_t nowMs) {
    auto st = m_db->statement("SELECT prev_hash FROM device_log WHERE seq = ?1 AND forged = 0");
    st.bind(1, deviceSeq);
    if (!st.stepRow()) throw NotFoundException("No event with that sequence number on the device.");
    OfflineEvent e;
    e.deviceSeq = deviceSeq;
    e.prevHash = st.columnText(0);
    e.eventId = randomId("OFE", 8);
    e.recordedAtMs = nowMs;
    Value p = Value::object();
    p.set("schema", Value("tlx-offline/1"));
    p.set("deviceId", Value(m_id));
    p.set("deviceSeq", Value(deviceSeq));
    p.set("eventId", Value(e.eventId));
    p.set("kind", Value(spend.kind));
    p.set("amountMinor", Value(spend.amount.minorUnits()));
    p.set("currency", Value(currencyCode(spend.amount.currency())));
    p.set("source", Value(spend.sourceAccountId));
    p.set("destination", Value(spend.destinationAccountId));
    p.set("idempotencyKey", Value(e.eventId));
    p.set("envelopeId", Value(""));
    p.set("baseServerSeq", Value(baseServerSeq()));
    p.set("lamport", Value(static_cast<std::int64_t>(0)));
    p.set("recordedBy", Value(spend.recordedBy));
    p.set("recordedAtMs", Value(nowMs));
    e.payload = p.serialize();
    e.hash = OfflineEvent::computeHash(e.prevHash, e.payload);
    e.signature = m_key->signHex(e.hash);   // validly signed by the real device key
    auto ins = m_db->statement(
        "INSERT INTO device_log (seq, event_id, prev_hash, hash, payload, signature, recorded_at, forged) "
        "VALUES (?1,?2,?3,?4,?5,?6,?7,1)");
    ins.bind(1, e.deviceSeq);
    ins.bind(2, e.eventId);
    ins.bind(3, e.prevHash);
    ins.bind(4, e.hash);
    ins.bind(5, e.payload);
    ins.bind(6, e.signature);
    ins.bind(7, nowMs);
    ins.step();
    return e;
}

namespace {
std::vector<OfflineEvent> readLog(tetl::Database& db, const char* where) {
    auto st = db.statement(std::string("SELECT seq, event_id, prev_hash, hash, payload, signature, recorded_at, outcome "
                                       "FROM device_log ") + where + " ORDER BY forged, seq");
    std::vector<OfflineEvent> out;
    while (st.stepRow()) {
        OfflineEvent e;
        e.deviceSeq = st.columnInt(0);
        e.eventId = st.columnText(1);
        e.prevHash = st.columnText(2);
        e.hash = st.columnText(3);
        e.payload = st.columnText(4);
        e.signature = st.columnText(5);
        e.recordedAtMs = st.columnInt(6);
        e.outcome = st.columnText(7);
        out.push_back(std::move(e));
    }
    return out;
}
} // namespace

std::vector<OfflineEvent> DeviceNode::unacknowledged() const { return readLog(*m_db, "WHERE acked = 0"); }
std::vector<OfflineEvent> DeviceNode::all() const { return readLog(*m_db, ""); }

DeviceManifest DeviceNode::manifest() const {
    DeviceManifest m;
    m.deviceId = m_id;
    auto st = m_db->statement("SELECT seq, hash FROM device_log WHERE forged = 0 ORDER BY seq DESC LIMIT 1");
    if (st.stepRow()) {
        m.headSeq = st.columnInt(0);
        m.headHash = st.columnText(1);
    }
    auto c = m_db->statement("SELECT COUNT(*) FROM device_log WHERE acked = 0");
    c.stepRow();
    m.unacknowledged = c.columnInt(0);
    return m;
}

std::size_t DeviceNode::applyReceipt(const std::string& receiptJson, const std::string& signature,
                                     const std::string& orgKey) {
    if (!crypto::Ed25519KeyPair::verifyHex(orgKey, "TLX-RECEIPT-v1|" + crypto::sha256Hex(receiptJson), signature)) {
        throw CryptographicException("Finality receipt signature is invalid; not acknowledging any event.");
    }
    const Value r = tetl::json::parse(receiptJson);
    if (r.getOptionalString("deviceId") != m_id) throw ValidationException("Receipt addressed to another device.");
    std::size_t acked = 0;
    const Value* results = r.find("results");
    tetl::Database::TransactionGuard tx(*m_db);
    for (std::size_t i = 0; results && i < results->size(); ++i) {
        const Value& item = results->at(i);
        auto st = m_db->statement("UPDATE device_log SET acked = 1, outcome = ?2 WHERE event_id = ?1");
        st.bind(1, item.getOptionalString("eventId"));
        st.bind(2, item.getOptionalString("outcome"));
        st.step();
        acked += static_cast<std::size_t>(m_db->changes());
    }
    tx.commit();
    return acked;
}

// ===========================================================================
// SyncService
// ===========================================================================
SyncService::SyncService(Store& store, const Clock& clock, TransactionEngine& engine, AccountService& accounts,
                         DomainEventBus& bus, const crypto::Ed25519KeyPair& orgKey, std::string devicesDir,
                         bool requireExistingDeviceState)
    : m_store(store), m_clock(clock), m_engine(engine), m_accounts(accounts), m_bus(bus), m_orgKey(orgKey),
      m_devicesDir(std::move(devicesDir)), m_requireExisting(requireExistingDeviceState), m_devices(store), m_envelopes(store), m_conflicts(store), m_sessions(store) {}

SyncService::~SyncService() = default;

DeviceRecord SyncService::requireDevice(const std::string& deviceId) const {
    auto d = m_devices.get(deviceId);
    if (!d) throw NotFoundException("Device '" + deviceId + "' is not registered.");
    return *d;
}

DeviceNode& SyncService::node(const std::string& deviceId) {
    requireDevice(deviceId);
    auto it = m_nodes.find(deviceId);
    // Re-opening a REGISTERED device: in fail-closed mode its key and log must
    // exist (a regenerated key would silently change the device identity).
    if (it == m_nodes.end()) {
        it = m_nodes.emplace(deviceId, std::make_unique<DeviceNode>(m_devicesDir, deviceId, !m_requireExisting)).first;
    }
    return *it->second;
}

DeviceRecord SyncService::provisionDevice(const std::string& name, const std::string& actorId) {
    if (name.empty() || name.size() > 60) throw ValidationException("Device name must be 1..60 characters.");
    DeviceRecord d;
    d.id = randomId("DEV", 4);
    d.name = name;
    d.status = "online";
    d.registeredBy = actorId;
    d.registeredAtMs = m_clock.nowMillis();
    auto nodePtr = std::make_unique<DeviceNode>(m_devicesDir, d.id);
    d.publicKey = nodePtr->publicKey();
    ChainRepository chain(m_store);
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    d.baseServerSeq = chain.head() ? chain.head()->seq : 0;
    nodePtr->setBaseServerSeq(d.baseServerSeq);
    m_devices.put(d, uow.now());
    Value p = Value::object();
    p.set("deviceId", Value(d.id));
    p.set("name", Value(d.name));
    p.set("publicKey", Value(d.publicKey));
    uow.record("device.registered", d.id, actorId, "Device '" + name + "' registered", p);
    uow.commit();
    m_nodes[d.id] = std::move(nodePtr);
    return d;
}

DeviceRecord SyncService::setOnline(const std::string& deviceId, bool online, const std::string& actorId) {
    auto d = requireDevice(deviceId);
    if (d.status == "suspended") throw StateTransitionException("Device is suspended pending investigation.");
    d.status = online ? "online" : "offline";
    ChainRepository chain(m_store);
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    m_devices.put(d, uow.now());
    Value p = Value::object();
    p.set("deviceId", Value(deviceId));
    p.set("status", Value(d.status));
    uow.record("device." + d.status, deviceId, actorId, "Device " + d.name + " is now " + d.status, p);
    uow.commit();
    return d;
}

DeviceRecord SyncService::reinstate(const std::string& deviceId, const std::string& actorId) {
    auto d = requireDevice(deviceId);
    if (d.status != "suspended") throw StateTransitionException("Device is not suspended.");
    d.status = "offline";
    ChainRepository chain(m_store);
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    m_devices.put(d, uow.now());
    Value p = Value::object();
    p.set("deviceId", Value(deviceId));
    uow.record("device.reinstated", deviceId, actorId, "Device " + d.name + " reinstated", p);
    uow.commit();
    return d;
}

std::vector<DeviceRecord> SyncService::devices() const { return m_devices.all(); }

std::string SyncService::holdAccountFor(const std::string& deviceId, Currency c, const std::string& actorId) {
    const std::string holdId = "HLD-" + deviceId.substr(4) + "-" + currencyCode(c);
    if (!AccountRepository(m_store).find(holdId)) {
        m_accounts.open("Envelope hold for " + deviceId, c, AccountKind::Internal, actorId, holdId);
    }
    return holdId;
}

SpendingEnvelope SyncService::allocateEnvelope(const std::string& deviceId, const std::string& accountId,
                                               const Money& amount, const std::string& actorId, std::int64_t validityMs) {
    const auto d = requireDevice(deviceId);
    if (d.status != "online") throw StateTransitionException("Envelopes can only be issued while the device is online.");
    const auto acc = AccountRepository(m_store).find(accountId);
    if (!acc || acc->kind() != AccountKind::Customer) throw NotFoundException("Customer account not found.");
    if (acc->currency() != amount.currency()) throw CurrencyMismatchException("Envelope currency must match the account.");
    if (!amount.isPositive()) throw ValidationException("Envelope amount must be positive.");
    SpendingEnvelope env;
    env.id = randomId("ENV", 5);
    env.deviceId = deviceId;
    env.accountId = accountId;
    env.holdAccountId = holdAccountFor(deviceId, amount.currency(), actorId);
    env.currency = currencyCode(amount.currency());
    env.amountMinor = amount.minorUnits();
    env.createdAtMs = m_clock.nowMillis();
    env.expiresAtMs = env.createdAtMs + std::max<std::int64_t>(validityMs, 60'000);

    // Funds are MOVED into the hold account before the device goes offline.
    TransactionSpec spec;
    spec.kind = "transfer";
    spec.amount = amount;
    spec.sourceAccountId = accountId;
    spec.destinationAccountId = env.holdAccountId;
    spec.category = "envelope";
    spec.memo = "Spending envelope " + env.id + " for device " + deviceId;
    spec.idempotencyKey = "envelope:" + env.id;
    auto funding = m_engine.submit(spec, actorId);
    if (funding.txn->state() != TransactionState::Completed) {
        throw TransactionException("Envelope funding transaction " + funding.txn->id() + " is " +
                                   toString(funding.txn->state()) +
                                   (funding.txn->state() == TransactionState::PendingApproval
                                        ? " — it needs approval before the envelope can be issued."
                                        : (": " + funding.txn->failureReason())));
    }
    env.allocationTxnId = funding.txn->id();
    env.status = "active";
    env.signerPublicKey = m_orgKey.publicKeyHex();
    env.signature = m_orgKey.signHex(env.grantMessage());

    ChainRepository chain(m_store);
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    m_envelopes.put(env, uow.now());
    Value p = DocumentTraits<SpendingEnvelope>::toJson(env);
    uow.record("envelope.issued", deviceId, actorId,
               "Envelope " + env.id + " of " + amount.format() + " issued to " + d.name, p);
    uow.commit();
    node(deviceId).installEnvelope(env, m_orgKey.publicKeyHex());
    return env;
}

SpendingEnvelope SyncService::releaseEnvelope(const std::string& envelopeId, const std::string& actorId) {
    auto env = m_envelopes.get(envelopeId);
    if (!env) throw NotFoundException("Envelope not found.");
    if (env->status != "active") throw StateTransitionException("Envelope is not active.");
    for (const auto& e : node(env->deviceId).unacknowledged()) {
        if (tetl::json::parse(e.payload).getOptionalString("envelopeId") == envelopeId) {
            throw ConflictException("The device has unsynchronised spends against this envelope; synchronise first.");
        }
    }
    const std::int64_t remaining = env->amountMinor - env->settledMinor;
    const Currency cur = *currencyFromCode(env->currency);
    if (remaining > 0) {
        TransactionSpec spec;
        spec.kind = "transfer";
        spec.amount = Money::fromMinor(remaining, cur);
        spec.sourceAccountId = env->holdAccountId;
        spec.destinationAccountId = env->accountId;
        spec.category = "envelope";
        spec.memo = "Release of envelope " + env->id;
        spec.idempotencyKey = "envelope-release:" + env->id;
        auto r = m_engine.submit(spec, actorId, true);
        if (r.txn->state() != TransactionState::Completed) {
            // Never record a release that did not return the money.
            throw TransactionException("Releasing envelope " + env->id + " failed (" + r.txn->id() + ": " +
                                       r.txn->failureReason() + "); the envelope stays active.");
        }
        env->releaseTxnId = r.txn->id();
    }
    env->status = "released";
    ChainRepository chain(m_store);
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    m_envelopes.put(*env, uow.now());
    Value p = Value::object();
    p.set("envelopeId", Value(env->id));
    p.set("returnedMinor", Value(remaining));
    uow.record("envelope.released", env->deviceId, actorId, "Envelope " + env->id + " released", p);
    uow.commit();
    node(env->deviceId).installEnvelope(*env, m_orgKey.publicKeyHex());
    return *env;
}

std::vector<SpendingEnvelope> SyncService::envelopes(const std::string& deviceId) const {
    return m_envelopes.all("", deviceId);
}

OfflineEvent SyncService::recordOffline(const std::string& deviceId, const DeviceNode::Spend& spend) {
    TransactionEngine::rejectSystemManagedAccounts(spend.sourceAccountId, spend.destinationAccountId);
    const auto d = requireDevice(deviceId);
    if (d.status == "suspended") throw StateTransitionException("Device is suspended.");
    return node(deviceId).record(spend, m_clock.nowMillis());
}

// ---------------------------------------------------------------------------
// Merge of ONE offline event. Each step is idempotent so that a crash at any
// point can be resumed safely:
//   1. ledger effect via engine.submit with idempotency key "offline:<eventId>"
//   2. offline-event row + device cursor in one UnitOfWork
// ---------------------------------------------------------------------------
struct SyncService::Merge {
    std::string outcome;
    std::string txnId;
    std::string detail;
    std::string conflictId;
};

namespace {
void insertOfflineRow(Store& store, const std::string& deviceId, const OfflineEvent& e, std::int64_t at,
                      const std::string& status, const std::string& txnId, const std::string& detail) {
    auto st = store.db().statement(
        "INSERT OR IGNORE INTO tlx_offline_events (event_id, device_id, device_seq, prev_device_hash, hash, payload, "
        "signature, received_at, status, result_txn_id, detail) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)");
    st.bind(1, e.eventId);
    st.bind(2, deviceId);
    st.bind(3, e.deviceSeq);
    st.bind(4, e.prevHash);
    st.bind(5, e.hash);
    st.bind(6, e.payload);
    st.bind(7, e.signature);
    st.bind(8, at);
    st.bind(9, status);
    st.bind(10, txnId);
    st.bind(11, detail);
    st.step();
}
} // namespace

SyncSession SyncService::synchronize(const std::string& deviceId, const std::string& actorId, const SyncOptions& opts) {
    auto device = requireDevice(deviceId);
    if (device.status == "suspended") throw StateTransitionException("Device is suspended; reinstate it before syncing.");
    if (device.status != "online") throw StateTransitionException("Device is offline; bring it online to synchronise.");
    DeviceNode& dev = node(deviceId);

    SyncSession session;
    session.id = randomId("SYN", 5);
    session.deviceId = deviceId;
    session.status = "running";
    session.startedAtMs = m_clock.nowMillis();
    const auto events = dev.unacknowledged();
    session.received = static_cast<std::int64_t>(events.size());
    m_sessions.put(session, session.startedAtMs);

    ChainRepository chain(m_store);
    AccountRepository accounts(m_store);
    TransactionStore txns(m_store, m_engine.factory());
    Value results = Value::array();
    std::size_t processed = 0;
    std::optional<SpendingEnvelope> envelopeToUpdate;

    for (const OfflineEvent& e : events) {
        if (opts.interruptAfter && processed >= *opts.interruptAfter) {
            session.status = "interrupted";
            m_sessions.put(session, m_clock.nowMillis());
            return session;   // no receipt: the device will resend; merging is idempotent
        }
        ++processed;
        envelopeToUpdate.reset();
        Merge m;
        Value payload;
        bool payloadOk = true;
        try {
            payload = tetl::json::parse(e.payload);
        } catch (const std::exception&) {
            payloadOk = false;
        }

        // ---- authenticity & per-device chain -------------------------------
        const bool sigOk = crypto::Ed25519KeyPair::verifyHex(device.publicKey, e.hash, e.signature);
        const bool hashOk = OfflineEvent::computeHash(e.prevHash, e.payload) == e.hash;
        auto prior = m_store.db().statement(
            "SELECT event_id, hash, status, result_txn_id FROM tlx_offline_events WHERE device_id = ?1 AND device_seq = ?2");
        prior.bind(1, deviceId);
        prior.bind(2, e.deviceSeq);
        std::optional<std::tuple<std::string, std::string, std::string, std::string>> priorRow;
        if (prior.stepRow()) priorRow = std::make_tuple(prior.columnText(0), prior.columnText(1), prior.columnText(2), prior.columnText(3));

        if (!payloadOk || !sigOk || !hashOk || payload.getOptionalString("deviceId") != deviceId ||
            num(payload, "deviceSeq") != e.deviceSeq) {
            m.outcome = "rejected";
            m.detail = !sigOk ? "invalid device signature" : (!hashOk ? "hash does not match payload" : "malformed event");
        } else if (priorRow && std::get<1>(*priorRow) == e.hash) {
            m.outcome = "duplicate";
            m.txnId = std::get<3>(*priorRow);
            m.detail = "already merged with outcome '" + std::get<2>(*priorRow) + "'";
        } else if (priorRow) {
            // Two valid signatures over different events with the same seq.
            m.outcome = "equivocation";
            SyncConflict c;
            c.id = randomId("CNF", 5);
            c.type = "equivocation";
            c.status = "open";
            c.deviceIds = {deviceId};
            c.eventIds = {std::get<0>(*priorRow), e.eventId};
            c.accountId = payload.getOptionalString("source");
            c.description = "Device " + device.name + " signed two different events with sequence #" +
                            std::to_string(e.deviceSeq) + ". This is cryptographic proof of a forked device log "
                            "(compromise or cloning). The device has been suspended.";
            Value ev = Value::object();
            ev.set("deviceSeq", Value(e.deviceSeq));
            ev.set("devicePublicKey", Value(device.publicKey));
            ev.set("firstHash", Value(std::get<1>(*priorRow)));
            ev.set("secondHash", Value(e.hash));
            ev.set("secondSignature", Value(e.signature));
            ev.set("secondPayload", Value(e.payload));
            c.evidence = ev.serialize();
            c.createdAtMs = m_clock.nowMillis();
            m.conflictId = c.id;
            UnitOfWork uow(m_store, chain, m_bus, m_clock);
            m_conflicts.put(c, uow.now());
            device.status = "suspended";
            m_devices.put(device, uow.now());
            insertOfflineRow(m_store, deviceId, OfflineEvent{e.deviceSeq, e.eventId, e.prevHash, e.hash, e.payload,
                                                             e.signature, e.recordedAtMs, ""},
                             uow.now(), "equivocation", "", [&] {
                                 Value d = Value::object();
                                 d.set("detail", Value("second signed event for sequence #" + std::to_string(e.deviceSeq) +
                                                       "; held as proof, not applied"));
                                 d.set("conflictId", Value(c.id));
                                 return d.serialize();
                             }());
            Value p = Value::object();
            p.set("conflictId", Value(c.id));
            p.set("deviceId", Value(deviceId));
            p.set("deviceSeq", Value(e.deviceSeq));
            uow.record("sync.equivocation", deviceId, actorId, c.description, p);
            uow.commit();
            ++session.conflicts;
            Value r = Value::object();
            r.set("eventId", Value(e.eventId));
            r.set("deviceSeq", Value(e.deviceSeq));
            r.set("outcome", Value(m.outcome));
            r.set("txnId", Value(""));
            results.pushBack(std::move(r));
            break;   // stop merging from a forked device
        } else if (e.deviceSeq != device.lastAppliedSeq + 1 ||
                   e.prevHash != (device.lastAppliedSeq == 0 ? kGenesis : device.lastAppliedHash)) {
            m.outcome = "rejected";
            m.detail = "device log discontinuity (expected seq " + std::to_string(device.lastAppliedSeq + 1) + ")";
        } else {
            // ---- ledger effect ----------------------------------------------
            const std::string kind = payload.getOptionalString("kind");
            const Currency cur = currencyFromCode(payload.getOptionalString("currency")).value_or(Currency::INR);
            const Money amount = Money::fromMinor(num(payload, "amountMinor"), cur);
            const std::string source = payload.getOptionalString("source");
            const std::string envelopeId = payload.getOptionalString("envelopeId");
            const std::string actor = "device:" + deviceId;
            TransactionSpec spec;
            spec.kind = kind;
            spec.amount = amount;
            spec.destinationAccountId = payload.getOptionalString("destination");
            spec.category = "offline";
            spec.memo = "Offline event " + e.eventId + " (device seq " + std::to_string(e.deviceSeq) + ")";
            spec.idempotencyKey = "offline:" + e.eventId;
            spec.originDeviceId = deviceId;

            auto env = envelopeId.empty() ? std::nullopt : m_envelopes.get(envelopeId);
            const bool covered = env && env->status == "active" && env->deviceId == deviceId &&
                                 env->accountId == source && env->currency == currencyCode(cur) &&
                                 env->settledMinor + amount.minorUnits() <= env->amountMinor;
            try {
                if (covered) {
                    spec.sourceAccountId = env->holdAccountId;   // spend the reserved funds
                    auto r = m_engine.submit(spec, actor, true);
                    m.txnId = r.txn->id();
                    if (r.txn->state() == TransactionState::Completed) {
                        m.outcome = "applied_final";
                        // Settlement is persisted in the SAME unit of work as the
                        // merge row below, so a crash can never count it twice.
                        env->settledMinor += amount.minorUnits();
                        envelopeToUpdate = *env;
                        m.detail = "covered by envelope " + env->id;
                    } else {
                        m.outcome = "conflict";
                        m.detail = "envelope-covered spend failed: " + r.txn->failureReason();
                    }
                } else {
                    spec.sourceAccountId = source;
                    const auto existing = txns.findByIdempotencyKey(actor, spec.idempotencyKey);
                    const auto acc = accounts.find(source);
                    // Concurrent spends: other devices' merged events on this
                    // account that this device could not have seen.
                    std::vector<std::string> concurrent;
                    auto cst = m_store.db().statement(
                        "SELECT event_id, detail FROM tlx_offline_events WHERE device_id <> ?1 AND status IN "
                        "('applied_final','applied_provisional') AND json_extract(payload,'$.source') = ?2");
                    cst.bind(1, deviceId);
                    cst.bind(2, source);
                    while (cst.stepRow()) {
                        try {
                            const Value dv = tetl::json::parse(cst.columnText(1));
                            if (num(dv, "chainSeq") > num(payload, "baseServerSeq")) concurrent.push_back(cst.columnText(0));
                        } catch (const std::exception&) {
                        }
                    }
                    if (existing || (acc && acc->isActive() && amount <= acc->balance())) {
                        auto r = m_engine.submit(spec, actor, false);
                        m.txnId = r.txn->id();
                        if (r.txn->state() == TransactionState::Completed) {
                            m.outcome = "applied_provisional";
                            m.detail = concurrent.empty() ? "funds available at merge"
                                                          : "funds available despite " + std::to_string(concurrent.size()) +
                                                                " concurrent spend(s)";
                        } else if (r.txn->state() == TransactionState::PendingApproval) {
                            m.outcome = "pending_approval";
                            m.detail = "requires approval under the current policy";
                        } else {
                            m.outcome = "conflict";
                            m.detail = r.txn->failureReason();
                        }
                    } else {
                        m.outcome = "conflict";
                        m.detail = !acc ? "account no longer exists"
                                        : (!acc->isActive() ? "account is not active"
                                                            : "insufficient funds at merge (" + acc->balance().format() +
                                                                  " available, " + amount.format() + " requested)");
                    }
                    if (m.outcome == "conflict") {
                        SyncConflict c;
                        c.id = randomId("CNF", 5);
                        c.type = concurrent.empty() ? "insufficient_funds" : "overdraft";
                        c.status = "open";
                        c.deviceIds = {deviceId};
                        c.eventIds = {e.eventId};
                        for (const auto& other : concurrent) c.eventIds.push_back(other);
                        c.accountId = source;
                        c.description = c.type == "overdraft"
                                            ? "Offline spend of " + amount.format() + " on " + source + " by " + device.name +
                                                  " is concurrent with " + std::to_string(concurrent.size()) +
                                                  " spend(s) merged from other devices; together they exceed the funds. "
                                                  "Decide whether to accept (may fail) or reject it."
                                            : "Offline spend of " + amount.format() + " on " + source + " by " + device.name +
                                                  " cannot be applied: " + m.detail + ".";
                        c.evidence = e.payload;
                        c.createdAtMs = m_clock.nowMillis();
                        m_conflicts.put(c, c.createdAtMs);
                        m.conflictId = c.id;
                    }
                }
            } catch (const TlxException& ex) {
                m.outcome = "rejected";
                m.detail = ex.what();
            }
        }

        // ---- persist the merge result + advance the device cursor ----------
        {
            UnitOfWork uow(m_store, chain, m_bus, m_clock);
            Value detail = Value::object();
            detail.set("detail", Value(m.detail));
            detail.set("chainSeq", Value(chain.head() ? chain.head()->seq : 0));
            detail.set("conflictId", Value(m.conflictId));
            if (envelopeToUpdate) m_envelopes.put(*envelopeToUpdate, uow.now());
            if (m.outcome != "duplicate") {
                insertOfflineRow(m_store, deviceId, e, uow.now(), m.outcome, m.txnId, detail.serialize());
            }
            if (m.outcome != "rejected" && m.outcome != "duplicate") {
                device.lastAppliedSeq = e.deviceSeq;
                device.lastAppliedHash = e.hash;
                m_devices.put(device, uow.now());
            }
            uow.commit();
        }
        if (m.outcome == "applied_final" || m.outcome == "applied_provisional" || m.outcome == "pending_approval") ++session.applied;
        else if (m.outcome == "duplicate") ++session.duplicates;
        else if (m.outcome == "conflict") ++session.conflicts;
        else ++session.rejected;
        session.cursorSeq = device.lastAppliedSeq;

        Value r = Value::object();
        r.set("eventId", Value(e.eventId));
        r.set("deviceSeq", Value(e.deviceSeq));
        r.set("outcome", Value(m.outcome));
        r.set("txnId", Value(m.txnId));
        r.set("detail", Value(m.detail));
        results.pushBack(std::move(r));
    }

    // ---- signed finality receipt -------------------------------------------
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    Value receipt = Value::object();
    receipt.set("schema", Value("tlx-receipt/1"));
    receipt.set("deviceId", Value(deviceId));
    receipt.set("sessionId", Value(session.id));
    receipt.set("results", std::move(results));
    receipt.set("serverChainSeq", Value(chain.head() ? chain.head()->seq : 0));
    receipt.set("issuedAtMs", Value(uow.now()));
    session.receipt = receipt.serialize();
    session.receiptSignature = m_orgKey.signHex("TLX-RECEIPT-v1|" + crypto::sha256Hex(session.receipt));
    session.status = "completed";
    session.completedAtMs = uow.now();
    m_sessions.put(session, uow.now());
    if (device.status != "suspended") {
        device.lastSyncAtMs = uow.now();
        m_devices.put(device, uow.now());
    }
    Value p = Value::object();
    p.set("sessionId", Value(session.id));
    p.set("deviceId", Value(deviceId));
    p.set("received", Value(session.received));
    p.set("applied", Value(session.applied));
    p.set("duplicates", Value(session.duplicates));
    p.set("conflicts", Value(session.conflicts));
    p.set("rejected", Value(session.rejected));
    p.set("receiptSha256", Value(crypto::sha256Hex(session.receipt)));
    const auto ev = uow.record("sync.merged", deviceId, actorId,
                               "Merged " + std::to_string(session.received) + " offline event(s) from " + device.name, p);
    uow.commit();
    if (!opts.dropReceipt) {
        dev.applyReceipt(session.receipt, session.receiptSignature, m_orgKey.publicKeyHex());
        dev.setBaseServerSeq(ev.seq);
        device.baseServerSeq = ev.seq;
        if (device.status != "suspended") m_devices.put(device, m_clock.nowMillis());
    }
    return session;
}

PagedResult<SyncConflict> SyncService::conflicts(PageRequest page, const std::string& status) const {
    return m_conflicts.list(page, status);
}

PagedResult<SyncSession> SyncService::sessions(PageRequest page, const std::string& deviceId) const {
    return m_sessions.list(page, "", deviceId);
}

std::vector<Value> SyncService::serverEvents(const std::string& deviceId) const {
    auto st = m_store.db().statement(
        "SELECT event_id, device_seq, hash, status, result_txn_id, detail, received_at, payload FROM tlx_offline_events "
        "WHERE device_id = ?1 ORDER BY device_seq, received_at");
    st.bind(1, deviceId);
    std::vector<Value> out;
    while (st.stepRow()) {
        Value o = Value::object();
        o.set("eventId", Value(st.columnText(0)));
        o.set("deviceSeq", Value(st.columnInt(1)));
        o.set("hash", Value(st.columnText(2)));
        o.set("status", Value(st.columnText(3)));
        o.set("txnId", Value(st.columnText(4)));
        // The detail column is JSON ({"detail": ...}); rows written by older
        // versions for equivocations hold a bare conflict id instead.
        try {
            o.set("detail", Value(tetl::json::parse(st.columnText(5)).getOptionalString("detail")));
        } catch (const std::exception&) {
            o.set("detail", Value(st.columnText(5)));
        }
        try {
            const Value pl = tetl::json::parse(st.columnText(7));
            o.set("kind", Value(pl.getOptionalString("kind")));
            o.set("amountMinor", Value(num(pl, "amountMinor")));
            o.set("currency", Value(pl.getOptionalString("currency")));
            o.set("source", Value(pl.getOptionalString("source")));
            o.set("destination", Value(pl.getOptionalString("destination")));
            o.set("envelopeId", Value(pl.getOptionalString("envelopeId")));
        } catch (const std::exception&) {
            o.set("detail", Value("payload unparseable"));
        }
        o.set("receivedAtMs", Value(st.columnInt(6)));
        out.push_back(std::move(o));
    }
    return out;
}

SyncConflict SyncService::resolveConflict(const std::string& conflictId, const std::map<std::string, bool>& acceptByEvent,
                                          const std::string& note, const std::string& actorId) {
    auto c = m_conflicts.get(conflictId);
    if (!c) throw NotFoundException("Conflict not found.");
    if (c->status != "open") throw StateTransitionException("Conflict is already resolved.");
    if (note.size() < 5) throw ValidationException("A resolution note is required.");

    std::vector<std::string> decisions;
    if (c->type != "equivocation") {
        // Only events held in 'conflict' status need a decision.
        for (const std::string& eventId : c->eventIds) {
            auto st = m_store.db().statement("SELECT status, payload FROM tlx_offline_events WHERE event_id = ?1");
            st.bind(1, eventId);
            if (!st.stepRow() || st.columnText(0) != "conflict") continue;
            const auto it = acceptByEvent.find(eventId);
            if (it == acceptByEvent.end()) {
                throw ValidationException("A decision (accept or reject) is required for event " + eventId + ".");
            }
            const Value payload = tetl::json::parse(st.columnText(1));
            std::string status = "resolved_rejected";
            std::string txnId;
            if (it->second) {
                TransactionSpec spec;
                spec.kind = payload.getOptionalString("kind");
                spec.amount = Money::fromMinor(num(payload, "amountMinor"),
                                               currencyFromCode(payload.getOptionalString("currency")).value_or(Currency::INR));
                spec.sourceAccountId = payload.getOptionalString("source");
                spec.destinationAccountId = payload.getOptionalString("destination");
                spec.category = "offline";
                spec.memo = "Conflict " + c->id + " accepted: " + note;
                spec.idempotencyKey = "offline-resolved:" + eventId;
                try {
                    auto r = m_engine.submit(spec, actorId);
                    txnId = r.txn->id();
                    status = r.txn->state() == TransactionState::Completed ? "resolved_applied"
                             : r.txn->state() == TransactionState::PendingApproval ? "resolved_pending_approval"
                                                                                   : "resolved_failed";
                } catch (const TlxException& ex) {
                    status = "resolved_failed";
                    txnId = std::string("error: ") + ex.what();
                }
            }
            auto upd = m_store.db().statement("UPDATE tlx_offline_events SET status = ?2, result_txn_id = ?3 WHERE event_id = ?1");
            upd.bind(1, eventId);
            upd.bind(2, status);
            upd.bind(3, txnId);
            upd.step();
            decisions.push_back(eventId + ":" + (it->second ? "accept" : "reject") + ":" + status);
        }
    } else {
        decisions.push_back("acknowledged: device remains suspended until reinstated");
    }
    ChainRepository chain(m_store);
    UnitOfWork uow(m_store, chain, m_bus, m_clock);
    c->status = "resolved";
    c->resolvedBy = actorId;
    c->resolvedAtMs = uow.now();
    c->resolution = note;
    c->decisions = decisions;
    m_conflicts.put(*c, uow.now());
    Value p = Value::object();
    p.set("conflictId", Value(c->id));
    p.set("type", Value(c->type));
    p.set("decisions", docjson::strings(decisions));
    p.set("noteSha256", Value(crypto::sha256Hex(note)));
    uow.record("conflict.resolved", c->accountId.empty() ? c->id : c->accountId, actorId,
               "Conflict " + c->id + " resolved: " + note, p);
    uow.commit();
    return *c;
}

} // namespace tlx

#pragma once
// ===========================================================================
// TrustLedger X — services/UnitOfWork.h
//
// UnitOfWork: RAII scope for ONE business operation.
//
//   UnitOfWork uow(platformStore, chain, bus, clock);
//   ... repository writes ...
//   uow.record("txn.completed", txnId, actor, "summary", payloadJson);
//   uow.commit();          // SQLite COMMIT, then publish DomainEvents
//
// Guarantees:
//   * Business rows and their hash-chain event commit atomically (same
//     SQLite transaction) — there is never a ledger change without its
//     tamper-evident record, or vice versa.
//   * Observers (audit, analytics, notifications, integrity monitor) are
//     notified only AFTER a successful commit, so they never react to a
//     change that was rolled back.
//   * If commit() is never reached (exception), the destructor rolls back
//     and the queued events are discarded.
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

#include "tlx/core/EventBus.h"
#include "tlx/crypto/ChainModel.h"
#include "tlx/storage/Store.h"
#include "util/Json.h"

namespace tlx {

class ChainRepository;
class Clock;

struct DomainEvent {
    std::string type;        // "txn.completed", "account.opened", ...
    std::string subjectId;
    std::string actor;
    std::string summary;     // human readable
    std::int64_t chainSeq{0};
    std::int64_t atMs{0};
    tetl::json::Value data;  // payload as recorded in the chain
};

using DomainEventBus = EventBus<DomainEvent>;

class UnitOfWork {
public:
    UnitOfWork(Store& store, ChainRepository& chain, const DomainEventBus& bus, const Clock& clock);
    ~UnitOfWork() = default;   // Store::Transaction rolls back if not committed
    UnitOfWork(const UnitOfWork&) = delete;
    UnitOfWork& operator=(const UnitOfWork&) = delete;

    // Appends a chain event inside this transaction and queues a DomainEvent.
    ChainEvent record(const std::string& type, const std::string& subjectId, const std::string& actor,
                      const std::string& summary, const tetl::json::Value& payload);
    void commit();
    std::int64_t now() const noexcept { return m_now; }

private:
    Store::Transaction m_tx;
    ChainRepository& m_chain;
    const DomainEventBus& m_bus;
    std::int64_t m_now;
    std::vector<DomainEvent> m_pending;
    bool m_committed{false};
};

} // namespace tlx

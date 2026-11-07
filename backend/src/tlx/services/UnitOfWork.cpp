// TrustLedger X — services/UnitOfWork.cpp
#include "tlx/services/UnitOfWork.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/storage/Repositories.h"

#include <iostream>

namespace tlx {

UnitOfWork::UnitOfWork(Store& store, ChainRepository& chain, const DomainEventBus& bus, const Clock& clock)
    : m_tx(store.db()), m_chain(chain), m_bus(bus), m_now(clock.nowMillis()) {}

ChainEvent UnitOfWork::record(const std::string& type, const std::string& subjectId, const std::string& actor,
                              const std::string& summary, const tetl::json::Value& payload) {
    if (m_committed) throw std::logic_error("UnitOfWork already committed");
    tetl::json::Value body = payload;
    if (body.isObject() && !body.has("actor")) body.set("actor", tetl::json::Value(actor));
    const ChainEvent e = m_chain.append(type, subjectId, body.serialize(), m_now);
    DomainEvent de;
    de.type = type;
    de.subjectId = subjectId;
    de.actor = actor;
    de.summary = summary;
    de.chainSeq = e.seq;
    de.atMs = m_now;
    de.data = std::move(body);
    m_pending.push_back(std::move(de));
    return e;
}

void UnitOfWork::commit() {
    try {
        m_tx.commit();
    } catch (const std::exception& e) {
        throw StorageException(std::string("Commit failed: ") + e.what());
    }
    m_committed = true;
    // Publish after the durable commit. Observer failures are reported, not
    // swallowed: they cannot undo the committed business change, so they are
    // logged to stderr for operators (and the audit observer is itself a
    // subscriber, so its own failure is visible here).
    for (const DomainEvent& de : m_pending) {
        const auto report = m_bus.publish(de);
        for (const std::string& failure : report.failures) {
            std::cerr << "[tlx] observer failure on " << de.type << ": " << failure << "\n";
        }
    }
    m_pending.clear();
}

} // namespace tlx

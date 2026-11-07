#pragma once
// ===========================================================================
// TrustLedger X — core/EventBus.h
//
// EventBus<T>: a generic, thread-safe publish/subscribe channel — the
// OBSERVER pattern implemented as a class template.
//
// When the engine completes a transaction it publishes ONE TransactionEvent;
// the audit, analytics, notification and integrity services each receive it
// without the engine knowing they exist (loose coupling).
//
// Ownership/lifetime design (RAII, smart pointers):
//   * subscribe() returns a move-only Subscription token. When the token is
//     destroyed the handler is removed automatically, so a destroyed
//     observer can never be called (no dangling `this`).
//   * The token holds a std::weak_ptr to the bus internals, so destroying the
//     bus before the token is also safe — the token's destructor simply
//     finds nothing to unsubscribe. This is the one place shared ownership
//     is genuinely needed: two independent lifetimes (bus vs. subscriber).
//   * publish() copies the handler list under the lock and invokes handlers
//     WITHOUT holding it, so a handler may subscribe/unsubscribe or publish
//     again without deadlocking.
//   * A throwing handler does not stop delivery to the others; failures are
//     counted and reported to the caller (never silently swallowed).
// ===========================================================================

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace tlx {

template <typename T>
class EventBus {
    struct Core;   // forward declaration: Subscription refers to it below

public:
    using Handler = std::function<void(const T&)>;

    struct DeliveryReport {
        std::size_t delivered{0};
        std::vector<std::string> failures;   // "subscriber-name: what()"
    };

    class Subscription {
    public:
        Subscription() = default;
        Subscription(const Subscription&) = delete;
        Subscription& operator=(const Subscription&) = delete;
        Subscription(Subscription&& other) noexcept
            : m_core(std::move(other.m_core)), m_id(other.m_id) { other.m_id = 0; }
        Subscription& operator=(Subscription&& other) noexcept {
            if (this != &other) {
                reset();
                m_core = std::move(other.m_core);
                m_id = other.m_id;
                other.m_id = 0;
            }
            return *this;
        }
        ~Subscription() { reset(); }

        void reset() noexcept {
            if (auto core = m_core.lock()) {
                std::lock_guard<std::mutex> lock(core->mutex);
                core->handlers.erase(m_id);
            }
            m_core.reset();
            m_id = 0;
        }
        bool active() const noexcept { return !m_core.expired() && m_id != 0; }

    private:
        friend class EventBus;
        Subscription(std::weak_ptr<typename EventBus::Core> core, std::uint64_t id)
            : m_core(std::move(core)), m_id(id) {}
        std::weak_ptr<typename EventBus::Core> m_core;
        std::uint64_t m_id{0};
    };

    EventBus() : m_core(std::make_shared<Core>()) {}
    EventBus(const EventBus&) = delete;             // a bus has identity
    EventBus& operator=(const EventBus&) = delete;

    [[nodiscard]] Subscription subscribe(std::string name, Handler handler) {
        std::lock_guard<std::mutex> lock(m_core->mutex);
        const std::uint64_t id = ++m_core->nextId;
        m_core->handlers.emplace(id, Entry{std::move(name), std::move(handler)});
        return Subscription(m_core, id);
    }

    DeliveryReport publish(const T& event) const {
        std::vector<Entry> snapshot;
        {
            std::lock_guard<std::mutex> lock(m_core->mutex);
            snapshot.reserve(m_core->handlers.size());
            for (const auto& kv : m_core->handlers) snapshot.push_back(kv.second);
        }
        DeliveryReport report;
        for (const Entry& e : snapshot) {
            try {
                e.handler(event);
                ++report.delivered;
            } catch (const std::exception& ex) {
                report.failures.push_back(e.name + ": " + ex.what());
            } catch (...) {
                report.failures.push_back(e.name + ": unknown exception");
            }
        }
        return report;
    }

    std::size_t subscriberCount() const {
        std::lock_guard<std::mutex> lock(m_core->mutex);
        return m_core->handlers.size();
    }

private:
    struct Entry {
        std::string name;
        Handler handler;
    };
    struct Core {
        std::mutex mutex;
        std::map<std::uint64_t, Entry> handlers;   // ordered => deterministic delivery
        std::uint64_t nextId{0};
    };
    std::shared_ptr<Core> m_core;
};

} // namespace tlx

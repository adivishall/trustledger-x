#pragma once
// ===========================================================================
// TrustLedger X — services/Analytics.h
//
// Financial analytics + EXPLAINABLE anomaly indicators.
//
// Design rules (requirement: "a transaction that looks unusual is not
// necessarily fraudulent"):
//   * Every flag carries the rule that fired and a plain-language reason
//     with the numbers that triggered it.
//   * Flags are called "indicators", never "fraud". They are advisory and
//     never block or alter a transaction.
//   * Anomaly detection is kept separate from cryptographic integrity:
//     integrity says "the record was/wasn't altered"; analytics says "this
//     legitimate-looking record is statistically unusual".
//   * Statistics (median/MAD robust z-score) use double for the SCORE only;
//     money values stay integer minor units.
//
// Observers: LiveMetrics subscribes to the DomainEventBus and keeps
// real-time counters (std::atomic) without querying the database.
// ===========================================================================

#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "tlx/services/UnitOfWork.h"

namespace tlx {

class Store;
class Clock;
class TransactionFactory;

struct AnomalyFlag {
    std::string transactionId;
    std::string accountId;
    std::string rule;
    std::string severity;     // low | medium | high
    double score{0.0};
    std::string explanation;
    std::int64_t atMs{0};
};

struct DailyPoint {
    std::string day;          // YYYY-MM-DD (UTC)
    std::int64_t completed{0};
    std::int64_t failed{0};
    std::map<std::string, std::int64_t> volumeMinor;   // currency -> completed volume
};

struct ApprovalDelayStats {
    std::int64_t decided{0};
    std::int64_t pending{0};
    std::int64_t averageMs{0};
    std::int64_t p50Ms{0};
    std::int64_t p90Ms{0};
    std::int64_t maxMs{0};
    std::int64_t oldestPendingMs{0};
};

class LiveMetrics {
public:
    void onEvent(const DomainEvent& e);
    std::map<std::string, std::int64_t> snapshot() const;

private:
    std::atomic<std::int64_t> m_events{0};
    std::atomic<std::int64_t> m_completed{0};
    std::atomic<std::int64_t> m_failed{0};
    std::atomic<std::int64_t> m_approvals{0};
    std::atomic<std::int64_t> m_submitted{0};
    std::atomic<std::int64_t> m_syncMerges{0};
};

class AnalyticsService {
public:
    AnalyticsService(Store& store, const TransactionFactory& factory, const Clock& clock);

    tetl::json::Value overview() const;
    std::vector<DailyPoint> daily(int days) const;
    std::map<std::string, std::int64_t> countByKind() const;
    std::map<std::string, std::int64_t> countByState() const;
    std::map<std::string, std::int64_t> failureReasons() const;
    ApprovalDelayStats approvalDelays() const;
    std::vector<AnomalyFlag> anomalies() const;
    struct AccountVolume {
        std::string accountId;
        std::string currency;
        std::int64_t volumeMinor{0};
    };
    // The n most active accounts IN EACH CURRENCY (minor units are only
    // comparable within one currency), ordered by currency, then volume.
    std::vector<AccountVolume> topAccountsByVolume(std::size_t n) const;

private:
    Store& m_store;
    const TransactionFactory& m_factory;
    const Clock& m_clock;
};

} // namespace tlx

#pragma once
// ===========================================================================
// TETL — services/AnalyticsService.h
//
// All numbers come from SQL aggregates over the transaction table itself;
// only records with a *verified* status (or explicit filter inclusion) are
// counted for balance-relevant metrics (documented policy). No client-side
// data dumps — the API returns small aggregate payloads.
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

namespace tetl {

class Database;
class TransactionRepository;
class AuditRepository;

class AnalyticsService {
public:
    AnalyticsService(Database& db, TransactionRepository& txns,
                     AuditRepository& audit);

    // date range: ISO dates "YYYY-MM-DD" inclusive; empty = open range.
    struct RangeQuery {
        std::string fromDateIso;
        std::string toDateIso;
        std::string typeFilter;       // "" | credit | debit
        bool includeUnverified{false}; // policy switch, defaults false
    };

    struct TimePoint {
        std::string dayIso;   // YYYY-MM-DD bucket
        std::int64_t creditsPaise{0};
        std::int64_t debitsPaise{0};
        std::int64_t count{0};
    };

    struct Overview {
        std::int64_t totalCreditsPaise{0};
        std::int64_t totalDebitsPaise{0};
        std::int64_t netFlowPaise{0};
        std::int64_t count{0};
        std::int64_t averageAmountPaise{0};
        std::int64_t largestPaise{0};
        std::string largestTxnId;
        std::string largestCustomerName;  // decrypted for authorized display
        std::int64_t excludedUnverified{0};
    };

    struct DistributionPoint {
        std::string type;
        std::int64_t count{0};
        std::int64_t amountPaise{0};
    };

    Overview overview(const RangeQuery& q) const;
    std::vector<TimePoint> dailyTimeseries(const RangeQuery& q) const;
    std::vector<DistributionPoint> typeDistribution(const RangeQuery& q) const;

    // Convenience summary for GET /api/transactions/summary (delegates to
    // TransactionService::summary for the finer accounting rules).
    Overview overviewForRange(const std::string& fromDateIso, const std::string& toDateIso) const;

private:
    Database* m_db;
    TransactionRepository* m_txns;
    AuditRepository* m_audit;
};

} // namespace tetl

// TETL — services/AnalyticsService.cpp
#include "services/AnalyticsService.h"

#include "repositories/AuditRepository.h"
#include "repositories/Database.h"
#include "repositories/TransactionRepository.h"
#include "services/EncryptionManager.h"
#include "services/TransactionService.h"

namespace tetl {

AnalyticsService::AnalyticsService(Database& db, TransactionRepository& txns,
                                   AuditRepository& audit)
    : m_db(&db), m_txns(&txns), m_audit(&audit) {}

AnalyticsService::Overview AnalyticsService::overview(const RangeQuery& q) const {
    // Balance-relevant policy: only records that passed the latest
    // verification are counted for money figures when a verification has
    // been run AND it failed. When no verification has run yet OR the latest
    // run was fully valid, all records count (they are indistinguishable).
    // The `excludedUnverified`/exclusion count is surfaced to the UI so the
    // dashboard can explain the policy.
    bool excludeBadRecords = false;
    std::int64_t badTotal = 0;
    if (const auto rep = m_audit->latestReport()) {
        if (rep->status == "invalid") {
            excludeBadRecords = true;
            badTotal = rep->failedRecords + rep->malformedRecords + rep->brokenLinks;
        }
    }

    std::string where =
        " WHERE (?1 = '' OR created_at >= ?1 || 'T00:00:00Z')"
        " AND (?2 = '' OR created_at <= ?2 || 'T23:59:59Z')"
        " AND (?3 = '' OR type = ?3)";
    if (excludeBadRecords) {
        // Exclude the seq positions of known-bad records from the latest run.
        where += " AND seq NOT IN (SELECT seq FROM integrity_findings WHERE "
                 "report_id = (SELECT MAX(id) FROM integrity_reports))";
    }

    Database::Statement st = m_db->statement(
        "SELECT "
        " COALESCE(SUM(CASE WHEN type='credit' THEN amount_paise ELSE 0 END),0),"
        " COALESCE(SUM(CASE WHEN type='debit'  THEN amount_paise ELSE 0 END),0),"
        " COUNT(*),"
        " COALESCE(MAX(amount_paise),0)"
        " FROM transactions" + where);
    st.bind(1, q.fromDateIso);
    st.bind(2, q.toDateIso);
    st.bind(3, q.typeFilter);

    Overview o;
    if (st.stepRow()) {
        o.totalCreditsPaise = st.columnInt(0);
        o.totalDebitsPaise = st.columnInt(1);
        o.netFlowPaise = o.totalCreditsPaise - o.totalDebitsPaise;
        o.count = st.columnInt(2);
        o.largestPaise = st.columnInt(3);
    }
    o.averageAmountPaise = o.count > 0 ? (o.totalCreditsPaise + o.totalDebitsPaise) / o.count : 0;
    if (excludeBadRecords) o.excludedUnverified = badTotal;
    if (o.largestPaise > 0) {
        Database::Statement lg = m_db->statement(
            "SELECT txn_id FROM transactions WHERE amount_paise = ?1 ORDER BY seq ASC LIMIT 1");
        lg.bind(1, o.largestPaise);
        if (lg.stepRow()) o.largestTxnId = lg.columnText(0);
    }
    return o;
}

std::vector<AnalyticsService::TimePoint> AnalyticsService::dailyTimeseries(const RangeQuery& q) const {
    Database::Statement st = m_db->statement(
        "SELECT substr(created_at,1,10) AS day,"
        " COALESCE(SUM(CASE WHEN type='credit' THEN amount_paise ELSE 0 END),0),"
        " COALESCE(SUM(CASE WHEN type='debit'  THEN amount_paise ELSE 0 END),0),"
        " COUNT(*)"
        " FROM transactions"
        " WHERE (?1 = '' OR created_at >= ?1 || 'T00:00:00Z')"
        " AND   (?2 = '' OR created_at <= ?2 || 'T23:59:59Z')"
        " AND   (?3 = '' OR type = ?3)"
        " GROUP BY day ORDER BY day ASC");
    st.bind(1, q.fromDateIso);
    st.bind(2, q.toDateIso);
    st.bind(3, q.typeFilter);

    std::vector<TimePoint> out;
    while (st.stepRow()) {
        TimePoint tp;
        tp.dayIso = st.columnText(0);
        tp.creditsPaise = st.columnInt(1);
        tp.debitsPaise = st.columnInt(2);
        tp.count = st.columnInt(3);
        out.push_back(std::move(tp));
    }
    return out;
}

std::vector<AnalyticsService::DistributionPoint> AnalyticsService::typeDistribution(const RangeQuery& q) const {
    Database::Statement st = m_db->statement(
        "SELECT type, COUNT(*), COALESCE(SUM(amount_paise),0) FROM transactions"
        " WHERE (?1 = '' OR created_at >= ?1 || 'T00:00:00Z')"
        " AND   (?2 = '' OR created_at <= ?2 || 'T23:59:59Z')"
        " GROUP BY type ORDER BY type ASC");
    st.bind(1, q.fromDateIso);
    st.bind(2, q.toDateIso);

    std::vector<DistributionPoint> out;
    while (st.stepRow()) {
        DistributionPoint dp;
        dp.type = st.columnText(0);
        dp.count = st.columnInt(1);
        dp.amountPaise = st.columnInt(2);
        out.push_back(std::move(dp));
    }
    return out;
}

AnalyticsService::Overview AnalyticsService::overviewForRange(const std::string& fromDateIso,
                                                              const std::string& toDateIso) const {
    RangeQuery q;
    q.fromDateIso = fromDateIso;
    q.toDateIso = toDateIso;
    return overview(q);
}

} // namespace tetl

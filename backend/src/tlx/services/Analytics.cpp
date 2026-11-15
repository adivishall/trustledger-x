// TrustLedger X — services/Analytics.cpp
#include "tlx/services/Analytics.h"

#include "tlx/core/Clock.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/services/Records.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>
#include <sstream>

namespace tlx {

using tetl::json::Value;

// ---------------------------------------------------------------------------
// LiveMetrics (observer)
// ---------------------------------------------------------------------------
void LiveMetrics::onEvent(const DomainEvent& e) {
    m_events.fetch_add(1, std::memory_order_relaxed);
    if (e.type == "txn.completed") m_completed.fetch_add(1, std::memory_order_relaxed);
    else if (e.type == "txn.failed") m_failed.fetch_add(1, std::memory_order_relaxed);
    else if (e.type == "approval.recorded") m_approvals.fetch_add(1, std::memory_order_relaxed);
    else if (e.type == "txn.submitted") m_submitted.fetch_add(1, std::memory_order_relaxed);
    else if (e.type == "sync.merged") m_syncMerges.fetch_add(1, std::memory_order_relaxed);
}

std::map<std::string, std::int64_t> LiveMetrics::snapshot() const {
    return {{"eventsSinceStart", m_events.load()},     {"submittedSinceStart", m_submitted.load()},
            {"completedSinceStart", m_completed.load()}, {"failedSinceStart", m_failed.load()},
            {"approvalsSinceStart", m_approvals.load()}, {"syncMergesSinceStart", m_syncMerges.load()}};
}

// ---------------------------------------------------------------------------
namespace {
std::string dayOf(std::int64_t ms) { return isoFromMillis(ms).substr(0, 10); }

// Generic algorithm (function template): median of any arithmetic sequence.
template <typename It>
double median(It first, It last) {
    std::vector<double> v(first, last);
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

std::string fmt(std::int64_t minor, Currency c) { return Money::fromMinor(minor, c).format(); }
} // namespace

AnalyticsService::AnalyticsService(Store& store, const TransactionFactory& factory, const Clock& clock)
    : m_store(store), m_factory(factory), m_clock(clock) {}

std::map<std::string, std::int64_t> AnalyticsService::countByState() const {
    return TransactionStore(m_store, m_factory).countByState();
}

std::map<std::string, std::int64_t> AnalyticsService::countByKind() const {
    auto st = m_store.db().statement("SELECT kind, COUNT(*) FROM tlx_transactions GROUP BY kind");
    std::map<std::string, std::int64_t> out;
    while (st.stepRow()) out[st.columnText(0)] = st.columnInt(1);
    return out;
}

std::map<std::string, std::int64_t> AnalyticsService::failureReasons() const {
    auto st = m_store.db().statement(
        "SELECT failure_reason, COUNT(*) FROM tlx_transactions WHERE state IN ('failed','rejected','expired') "
        "GROUP BY failure_reason ORDER BY COUNT(*) DESC LIMIT 20");
    std::map<std::string, std::int64_t> out;
    while (st.stepRow()) {
        std::string reason = st.columnText(0);
        // Collapse account-specific details so reasons group meaningfully.
        if (reason.rfind("Insufficient funds", 0) == 0) reason = "Insufficient funds";
        else if (reason.find("limit") != std::string::npos) reason = "Limit exceeded";
        if (reason.empty()) reason = "(no reason recorded)";
        out[reason] += st.columnInt(1);
    }
    return out;
}

std::vector<DailyPoint> AnalyticsService::daily(int days) const {
    days = std::clamp(days, 1, 366);
    const std::int64_t since = m_clock.nowMillis() - static_cast<std::int64_t>(days) * kMillisPerDay;
    auto st = m_store.db().statement(
        "SELECT created_at, state, currency, amount_minor, executed_at FROM tlx_transactions WHERE created_at >= ?1");
    st.bind(1, since);
    std::map<std::string, DailyPoint> byDay;
    while (st.stepRow()) {
        const std::string state = st.columnText(1);
        const std::int64_t at = st.columnIsNull(4) ? st.columnInt(0) : st.columnInt(4);
        DailyPoint& p = byDay[dayOf(at)];
        p.day = dayOf(at);
        if (state == "completed" || state == "reversed" || state == "disputed") {
            ++p.completed;
            p.volumeMinor[st.columnText(2)] += st.columnInt(3);
        } else if (state == "failed") {
            ++p.failed;
        }
    }
    std::vector<DailyPoint> out;
    for (auto& kv : byDay) out.push_back(std::move(kv.second));
    return out;
}

ApprovalDelayStats AnalyticsService::approvalDelays() const {
    // Delay = first submission event -> approval-complete (or rejection) event.
    auto st = m_store.db().statement(
        "SELECT subject_id, event_type, created_at FROM tlx_chain WHERE event_type IN "
        "('txn.submitted','txn.approved','txn.rejected') ORDER BY seq");
    std::map<std::string, std::int64_t> submitted;
    std::vector<std::int64_t> delays;
    while (st.stepRow()) {
        const std::string id = st.columnText(0);
        const std::string type = st.columnText(1);
        if (type == "txn.submitted") {
            submitted.emplace(id, st.columnInt(2));
        } else if (submitted.count(id)) {
            delays.push_back(st.columnInt(2) - submitted[id]);
            submitted.erase(id);
        }
    }
    ApprovalDelayStats s;
    s.decided = static_cast<std::int64_t>(delays.size());
    std::sort(delays.begin(), delays.end());
    if (!delays.empty()) {
        std::int64_t total = 0;
        for (auto d : delays) total += d;
        s.averageMs = total / s.decided;
        s.p50Ms = delays[delays.size() / 2];
        s.p90Ms = delays[std::min(delays.size() - 1, delays.size() * 9 / 10)];
        s.maxMs = delays.back();
    }
    const std::int64_t now = m_clock.nowMillis();
    for (const auto& t : TransactionStore(m_store, m_factory).byState("pending_approval", 1000)) {
        ++s.pending;
        s.oldestPendingMs = std::max(s.oldestPendingMs, now - t->createdAtMs());
    }
    return s;
}

std::vector<AnalyticsService::AccountVolume> AnalyticsService::topAccountsByVolume(std::size_t n) const {
    auto st = m_store.db().statement(
        "SELECT account_id, currency, SUM(amount_minor) AS v FROM tlx_journal WHERE account_id NOT LIKE 'EXT-%' "
        "GROUP BY account_id, currency ORDER BY currency, v DESC, account_id");
    std::vector<AccountVolume> out;
    std::map<std::string, std::size_t> perCurrency;
    while (st.stepRow()) {
        AccountVolume a{st.columnText(0), st.columnText(1), st.columnInt(2)};
        if (perCurrency[a.currency]++ < n) out.push_back(std::move(a));
    }
    return out;
}

std::vector<AnomalyFlag> AnalyticsService::anomalies() const {
    std::vector<AnomalyFlag> flags;
    const auto all = TransactionStore(m_store, m_factory).all();
    const ApprovalPolicy policy = SettingsRepository(m_store).loadPolicy();

    // Per-source-account history of executed outflows, in time order.
    std::map<std::string, std::vector<const FinancialTransaction*>> outflows;
    std::map<std::string, std::vector<const FinancialTransaction*>> inflows;
    std::map<std::string, std::vector<const FinancialTransaction*>> failures;
    for (const auto& t : all) {
        const bool executed = t->executedAtMs().has_value();
        const bool outflowKind = t->kind() == TransactionKind::Debit || t->kind() == TransactionKind::Transfer;
        if (executed && outflowKind && !t->sourceAccountId().empty()) outflows[t->sourceAccountId()].push_back(t.get());
        if (executed && !t->destinationAccountId().empty() &&
            (t->kind() == TransactionKind::Credit || t->kind() == TransactionKind::Transfer)) {
            inflows[t->destinationAccountId()].push_back(t.get());
        }
        if (t->state() == TransactionState::Failed && !t->sourceAccountId().empty()) {
            failures[t->sourceAccountId()].push_back(t.get());
        }
    }

    for (const auto& [account, txns] : outflows) {
        // Rule 1: robust amount outlier (median / MAD).
        for (std::size_t i = 5; i < txns.size(); ++i) {
            std::vector<double> prior;
            for (std::size_t j = 0; j < i; ++j) prior.push_back(static_cast<double>(txns[j]->amount().minorUnits()));
            const double med = median(prior.begin(), prior.end());
            std::vector<double> dev;
            for (double v : prior) dev.push_back(std::fabs(v - med));
            const double mad = median(dev.begin(), dev.end());
            const double x = static_cast<double>(txns[i]->amount().minorUnits());
            const double score = mad > 0 ? 0.6745 * (x - med) / mad : (x > 3 * med && med > 0 ? 10.0 : 0.0);
            if (score > 3.5) {
                std::ostringstream why;
                why << "Amount " << txns[i]->amount().format() << " is far above this account's usual outflow "
                    << "(median " << fmt(static_cast<std::int64_t>(med), txns[i]->amount().currency())
                    << " over " << prior.size() << " prior transactions; robust z-score "
                    << std::round(score * 10) / 10 << " > 3.5).";
                flags.push_back({txns[i]->id(), account, "amount_outlier", score > 7 ? "high" : "medium", score,
                                 why.str(), *txns[i]->executedAtMs()});
            }
        }
        // Rule 2: velocity — 5+ outflows within 10 minutes.
        std::deque<const FinancialTransaction*> window;
        for (const auto* t : txns) {
            window.push_back(t);
            while (!window.empty() && *t->executedAtMs() - *window.front()->executedAtMs() > 10 * 60'000) window.pop_front();
            if (window.size() >= 5) {
                flags.push_back({t->id(), account, "high_velocity", "medium", static_cast<double>(window.size()),
                                 std::to_string(window.size()) + " outgoing transactions from " + account +
                                     " within 10 minutes (threshold 5).",
                                 *t->executedAtMs()});
                window.clear();
            }
        }
        // Rule 3: repeated identical payment (same destination + amount) 3+ times in 24h.
        std::map<std::pair<std::string, std::int64_t>, std::vector<std::int64_t>> repeats;
        for (const auto* t : txns) {
            auto& times = repeats[{t->destinationAccountId(), t->amount().minorUnits()}];
            times.push_back(*t->executedAtMs());
            const auto recent = std::count_if(times.begin(), times.end(), [&](std::int64_t ts) {
                return *t->executedAtMs() - ts <= kMillisPerDay;
            });
            if (recent == 3) {
                flags.push_back({t->id(), account, "repeated_payment", "low", static_cast<double>(recent),
                                 "Third identical payment of " + t->amount().format() + " to " +
                                     (t->destinationAccountId().empty() ? std::string("external") : t->destinationAccountId()) +
                                     " within 24 hours (possible duplicate submission).",
                                 *t->executedAtMs()});
            }
        }
        // Rule 4: structuring just below the approval threshold.
        std::vector<std::int64_t> nearThreshold;
        for (const auto* t : txns) {
            for (const ApprovalRule& r : policy.rules()) {
                if (r.currency != t->amount().currency()) continue;
                const std::int64_t m = t->amount().minorUnits();
                if (m >= r.minAmountMinor * 9 / 10 && m < r.minAmountMinor) {
                    nearThreshold.push_back(*t->executedAtMs());
                    const auto recent = std::count_if(nearThreshold.begin(), nearThreshold.end(), [&](std::int64_t ts) {
                        return *t->executedAtMs() - ts <= kMillisPerDay;
                    });
                    if (recent >= 2) {
                        flags.push_back({t->id(), account, "below_threshold_pattern", "medium",
                                         static_cast<double>(recent),
                                         std::to_string(recent) + " transactions within 24h each just below the " +
                                             fmt(r.minAmountMinor, r.currency) +
                                             " approval threshold (pattern consistent with splitting payments).",
                                         *t->executedAtMs()});
                    }
                }
            }
        }
    }
    // Rule 5: rapid pass-through — inflow followed by >=90% outflow within an hour.
    // Each outflow is flagged at most once (against the latest qualifying
    // inflow before it), however many inflows preceded it.
    for (const auto& [account, outs] : outflows) {
        const auto it = inflows.find(account);
        if (it == inflows.end()) continue;
        for (const auto* out : outs) {
            const FinancialTransaction* match = nullptr;
            for (const auto* in : it->second) {
                const std::int64_t dt = *out->executedAtMs() - *in->executedAtMs();
                if (dt >= 0 && dt <= 60 * 60'000 && out->amount().currency() == in->amount().currency() &&
                    out->amount().minorUnits() * 10 >= in->amount().minorUnits() * 9 && in->amount().minorUnits() >= 10'000'00 &&
                    (!match || *in->executedAtMs() > *match->executedAtMs())) {
                    match = in;
                }
            }
            if (!match) continue;
            const std::int64_t dt = *out->executedAtMs() - *match->executedAtMs();
            const std::string within = dt < 60'000 ? "less than a minute" : std::to_string(dt / 60'000) + " minute(s)";
            flags.push_back({out->id(), account, "rapid_pass_through", "medium", 1.0,
                             "Received " + match->amount().format() + " and sent out " + out->amount().format() +
                                 " within " + within + ".",
                             *out->executedAtMs()});
        }
    }
    // Rule 6: burst of failed attempts.
    for (const auto& [account, fails] : failures) {
        for (std::size_t i = 2; i < fails.size(); ++i) {
            if (fails[i]->updatedAtMs() - fails[i - 2]->updatedAtMs() <= 60 * 60'000) {
                flags.push_back({fails[i]->id(), account, "failed_attempt_burst", "low", 3.0,
                                 "Three or more failed transactions from " + account + " within one hour.",
                                 fails[i]->updatedAtMs()});
                break;
            }
        }
    }
    std::sort(flags.begin(), flags.end(), [](const AnomalyFlag& a, const AnomalyFlag& b) { return a.atMs > b.atMs; });
    return flags;
}

Value AnalyticsService::overview() const {
    Value o = Value::object();
    AccountRepository accounts(m_store);
    o.set("accounts", Value(accounts.count()));   // all non-external accounts (kept for API compatibility)
    // Customer money is reported separately from money reserved in offline
    // spending envelopes (held in system HLD-* accounts) and from internal
    // accounts, so the dashboard never presents system accounts as customers.
    std::map<std::string, std::int64_t> customer, reserved, internal;
    std::int64_t customerCount = 0;
    for (const Account& a : accounts.all()) {
        const std::string cur = currencyCode(a.currency());
        if (a.kind() == AccountKind::Customer) {
            customer[cur] += a.balance().minorUnits();
            ++customerCount;
        } else if (a.isEnvelopeHold()) {
            if (a.balance().minorUnits() != 0) reserved[cur] += a.balance().minorUnits();
        } else if (a.kind() == AccountKind::Internal) {
            internal[cur] += a.balance().minorUnits();
        }
    }
    auto toValue = [](const std::map<std::string, std::int64_t>& m) {
        Value v = Value::object();
        for (const auto& [c, x] : m) v.set(c, Value(x));
        return v;
    };
    o.set("customerAccounts", Value(customerCount));
    o.set("aggregateBalanceMinor", toValue(customer));        // customer accounts only
    o.set("reservedInEnvelopesMinor", toValue(reserved));     // held for offline devices
    o.set("internalBalanceMinor", toValue(internal));
    Value states = Value::object();
    std::int64_t total = 0;
    for (const auto& [s, n] : countByState()) {
        states.set(s, Value(n));
        total += n;
    }
    o.set("transactionsByState", std::move(states));
    o.set("transactions", Value(total));
    auto vol = m_store.db().statement(
        "SELECT currency, COALESCE(SUM(amount_minor),0), COUNT(*) FROM tlx_transactions WHERE executed_at IS NOT NULL "
        "GROUP BY currency");
    Value volume = Value::object();
    while (vol.stepRow()) volume.set(vol.columnText(0), Value(vol.columnInt(1)));
    o.set("executedVolumeMinor", std::move(volume));
    o.set("chainEvents", Value(ChainRepository(m_store).count()));
    o.set("journalLines", Value(JournalRepository(m_store).lineCount()));
    o.set("openIncidents", Value(DocumentRepository<Incident>(m_store).count("open")));
    o.set("openConflicts", Value(DocumentRepository<SyncConflict>(m_store).count("open")));
    o.set("devices", Value(DocumentRepository<DeviceRecord>(m_store).count()));
    o.set("riskIndicators", Value(static_cast<std::int64_t>(anomalies().size())));
    return o;
}

} // namespace tlx

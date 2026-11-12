#pragma once
// ===========================================================================
// TrustLedger X — services/Integrity.h
//
// STRATEGY PATTERN: interchangeable verification algorithms behind one
// interface, selected at runtime by name ("full", "incremental", "evidence").
//
//   FullVerification        every event re-hashed (in PARALLEL on the thread
//                           pool), every link checked, ledger tables
//                           cross-checked against the chain, balances
//                           reconciled, local checkpoints and external
//                           witnesses compared.          Cost: O(n)
//   IncrementalVerification only events after the last witnessed checkpoint,
//                           anchored by the witness-signed head hash.
//                                                        Cost: O(new events)
//                           Limitation (documented): an in-place payload edit
//                           of an OLD event that leaves its stored hashes
//                           untouched is only caught by a full run.
//   EvidencePackageVerification
//                           verifies an exported evidence package with no
//                           database access at all (the auditor's view).
//
// Also: ReconciliationService (balances vs journal, currency sums, journal
// balance) — a FINANCIAL-invariant check kept separate from cryptographic
// integrity, and from anomaly analytics.
// ===========================================================================

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "tlx/core/Concurrency.h"
#include "tlx/core/Paged.h"
#include "tlx/crypto/Evidence.h"
#include "tlx/services/Records.h"
#include "tlx/services/Witness.h"

namespace tlx {

class Store;
class Clock;
class TransactionFactory;

// ---------------------------------------------------------------------------
struct ReconciliationReport {
    std::string status;                          // balanced | discrepancies
    std::int64_t accountsChecked{0};
    std::int64_t journalLines{0};
    std::map<std::string, std::int64_t> currencyTotals;   // must all be 0
    std::vector<Finding> findings;
    std::int64_t atMs{0};
};

class ReconciliationService {
public:
    explicit ReconciliationService(Store& store) : m_store(store) {}
    ReconciliationReport reconcile(std::int64_t nowMs) const;

private:
    Store& m_store;
};

// ---------------------------------------------------------------------------
// Pure, reusable chain checker. Splits work into segments verified on the
// pool (if given) and merges results; boundaries are checked after join.
std::vector<Finding> verifyChainEvents(const std::vector<ChainEvent>& events, std::int64_t expectedFirstSeq,
                                       const std::string& expectedPrevHash, ThreadPool* pool,
                                       std::int64_t& threadsUsed);

struct VerificationContext {
    Store& store;
    const Clock& clock;
    const TransactionFactory& factory;
    ThreadPool& pool;
    WitnessCoordinator* witnesses;   // may be null (no witnesses configured)
};

class VerificationStrategy {
public:
    virtual ~VerificationStrategy() = default;
    virtual std::string name() const = 0;
    virtual std::string description() const = 0;
    virtual VerificationRun run(VerificationContext& ctx, const std::string& requestedBy) const = 0;
};

class FullVerification final : public VerificationStrategy {
public:
    std::string name() const override { return "full"; }
    std::string description() const override {
        return "Re-hash every event (split across worker threads once the chain has 2,048+ events), check links, cross-check ledger tables, reconcile balances, "
               "verify local checkpoints and compare with the witness logs.";
    }
    VerificationRun run(VerificationContext& ctx, const std::string& requestedBy) const override;
};

class IncrementalVerification final : public VerificationStrategy {
public:
    std::string name() const override { return "incremental"; }
    std::string description() const override {
        return "Verify only events after the last witnessed checkpoint, anchored by the witness-signed head hash.";
    }
    VerificationRun run(VerificationContext& ctx, const std::string& requestedBy) const override;
};

class EvidencePackageVerification final : public VerificationStrategy {
public:
    EvidencePackageVerification(std::string packageJson, EvidenceTrustAnchors anchors)
        : m_package(std::move(packageJson)), m_anchors(std::move(anchors)) {}
    std::string name() const override { return "evidence"; }
    std::string description() const override {
        return "Verify an exported evidence package without database access.";
    }
    VerificationRun run(VerificationContext& ctx, const std::string& requestedBy) const override;

private:
    std::string m_package;
    EvidenceTrustAnchors m_anchors;
};

// Cross-checks business tables against the chain (detects edits to
// tlx_transactions / tlx_journal that bypass the chain).
std::vector<Finding> crossCheckLedger(Store& store, const TransactionFactory& factory);

class IntegrityEngine {
public:
    IntegrityEngine(Store& store, const Clock& clock, const TransactionFactory& factory, ThreadPool& pool,
                    WitnessCoordinator* witnesses);

    void registerStrategy(std::unique_ptr<VerificationStrategy> strategy);
    std::vector<std::pair<std::string, std::string>> strategies() const;   // name, description

    // Runs and PERSISTS a verification (records an integrity.verified event).
    VerificationRun run(const std::string& strategyName, const std::string& requestedBy);
    // Runs a one-off strategy object (e.g. an evidence package) and persists it.
    VerificationRun runWith(const VerificationStrategy& strategy, const std::string& requestedBy);
    // Runs WITHOUT persisting anything (forensic sandbox / read-only checks).
    VerificationRun dryRun(const std::string& strategyName, const std::string& requestedBy);

    std::optional<VerificationRun> latest() const;
    PagedResult<VerificationRun> history(PageRequest page) const;
    std::optional<VerificationRun> get(const std::string& id) const;
    WitnessCoordinator* witnesses() const noexcept { return m_witnesses; }

private:
    VerificationRun execute(const VerificationStrategy& s, const std::string& requestedBy);

    Store& m_store;
    const Clock& m_clock;
    const TransactionFactory& m_factory;
    ThreadPool& m_pool;
    WitnessCoordinator* m_witnesses;
    std::map<std::string, std::unique_ptr<VerificationStrategy>> m_strategies;
    DocumentRepository<VerificationRun> m_runs;
};

} // namespace tlx

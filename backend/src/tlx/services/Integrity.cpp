// TrustLedger X — services/Integrity.cpp
#include "tlx/services/Integrity.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Merkle.h"
#include "tlx/domain/TransactionFactory.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <set>

namespace tlx {

using tetl::json::Value;

namespace {
Finding finding(const std::string& category, const std::string& severity, std::int64_t seq, const std::string& eventId,
                const std::string& subject, const std::string& expected, const std::string& actual,
                const std::string& detail) {
    return Finding{category, severity, seq, eventId, subject, expected, actual, detail};
}

std::int64_t micros(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - since).count();
}
} // namespace

// ===========================================================================
// Reconciliation (financial invariants)
// ===========================================================================
ReconciliationReport ReconciliationService::reconcile(std::int64_t nowMs) const {
    ReconciliationReport r;
    r.atMs = nowMs;
    AccountRepository accounts(m_store);
    JournalRepository journal(m_store);
    const auto journalBalances = journal.balancesFromJournal();
    r.journalLines = journal.lineCount();
    for (const Account& a : accounts.all()) {
        ++r.accountsChecked;
        const auto it = journalBalances.find(a.id());
        const std::int64_t expected = it == journalBalances.end() ? 0 : it->second;
        r.currencyTotals[currencyCode(a.currency())] += a.balance().minorUnits();
        if (expected != a.balance().minorUnits()) {
            r.findings.push_back(finding(
                "balance_mismatch", "critical", 0, "", a.id(), Money::fromMinor(expected, a.currency()).format(),
                a.balance().format(),
                "Stored balance of " + a.id() + " differs from the balance implied by its journal lines."));
        }
        if (a.kind() == AccountKind::Customer && a.balance().isNegative()) {
            r.findings.push_back(finding("negative_customer_balance", "critical", 0, "", a.id(), ">= 0",
                                         a.balance().format(), "Customer account is overdrawn."));
        }
    }
    for (const auto& [currency, total] : r.currencyTotals) {
        if (total != 0) {
            r.findings.push_back(finding("ledger_unbalanced", "critical", 0, "", currency, "0", std::to_string(total),
                                         "Balances in " + currency + " do not sum to zero; money was created or destroyed."));
        }
    }
    // Every journal (one per executed transaction) must balance on its own.
    auto st = m_store.db().statement(
        "SELECT journal_id, transaction_id, SUM(CASE side WHEN 'debit' THEN amount_minor ELSE 0 END), "
        "SUM(CASE side WHEN 'credit' THEN amount_minor ELSE 0 END) FROM tlx_journal GROUP BY journal_id "
        "HAVING SUM(CASE side WHEN 'debit' THEN amount_minor ELSE 0 END) <> "
        "SUM(CASE side WHEN 'credit' THEN amount_minor ELSE 0 END)");
    while (st.stepRow()) {
        r.findings.push_back(finding("journal_unbalanced", "critical", 0, "", st.columnText(1),
                                     std::to_string(st.columnInt(2)), std::to_string(st.columnInt(3)),
                                     "Journal " + st.columnText(0) + " has unequal debits and credits."));
    }
    r.status = r.findings.empty() ? "balanced" : "discrepancies";
    return r;
}

// ===========================================================================
// Parallel chain verification
// ===========================================================================
std::vector<Finding> verifyChainEvents(const std::vector<ChainEvent>& events, std::int64_t expectedFirstSeq,
                                       const std::string& expectedPrevHash, ThreadPool* pool,
                                       std::int64_t& threadsUsed) {
    std::vector<Finding> out;
    if (events.empty()) return out;

    // Per-event checks are independent -> parallel segments.
    auto checkRange = [&events](std::size_t begin, std::size_t end) {
        std::vector<Finding> local;
        for (std::size_t i = begin; i < end; ++i) {
            const ChainEvent& e = events[i];
            const std::string payloadHash = ChainEvent::computePayloadHash(e.payload);
            if (payloadHash != e.payloadHash) {
                local.push_back(finding("payload_modified", "critical", e.seq, e.eventId, e.subjectId, e.payloadHash,
                                        payloadHash, "Event payload no longer matches its recorded hash."));
            }
            const std::string recomputed = ChainEvent::computeHash(e);
            if (recomputed != e.hash) {
                local.push_back(finding("event_hash_mismatch", "critical", e.seq, e.eventId, e.subjectId, e.hash,
                                        recomputed,
                                        "Event metadata (sequence, type, subject, timestamp, previous hash or payload "
                                        "hash) differs from what its hash commits to."));
            }
            if (i > begin) {
                const ChainEvent& prev = events[i - 1];
                if (e.seq != prev.seq + 1) {
                    local.push_back(finding(e.seq > prev.seq ? "sequence_gap" : "sequence_reordered", "critical", e.seq,
                                            e.eventId, e.subjectId, std::to_string(prev.seq + 1), std::to_string(e.seq),
                                            e.seq > prev.seq ? std::to_string(e.seq - prev.seq - 1) +
                                                                   " event(s) missing before this one (deletion)."
                                                             : "Sequence numbers are not increasing (reordering)."));
                }
                if (e.prevHash != prev.hash) {
                    local.push_back(finding("chain_link_broken", "critical", e.seq, e.eventId, e.subjectId, prev.hash,
                                            e.prevHash, "Previous-hash link does not match the preceding event."));
                }
            }
        }
        return local;
    };

    const std::size_t n = events.size();
    const std::size_t workers = pool ? std::max<std::size_t>(1, pool->size()) : 1;
    const std::size_t segments = (pool && n >= 2048) ? workers : 1;
    threadsUsed = static_cast<std::int64_t>(segments);
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
    const std::size_t chunk = (n + segments - 1) / segments;
    for (std::size_t b = 0; b < n; b += chunk) ranges.emplace_back(b, std::min(n, b + chunk));

    if (segments == 1) {
        out = checkRange(0, n);
    } else {
        std::vector<std::future<std::vector<Finding>>> futures;
        for (const auto& [b, e] : ranges) futures.push_back(pool->submit([&checkRange, b = b, e = e] { return checkRange(b, e); }));
        for (auto& f : futures) {
            auto part = f.get();
            out.insert(out.end(), part.begin(), part.end());
        }
        // Segment boundaries (the only links not checked inside a worker).
        for (std::size_t r = 1; r < ranges.size(); ++r) {
            const ChainEvent& prev = events[ranges[r].first - 1];
            const ChainEvent& e = events[ranges[r].first];
            if (e.seq != prev.seq + 1) {
                out.push_back(finding(e.seq > prev.seq ? "sequence_gap" : "sequence_reordered", "critical", e.seq,
                                      e.eventId, e.subjectId, std::to_string(prev.seq + 1), std::to_string(e.seq),
                                      "Sequence discontinuity at a segment boundary."));
            }
            if (e.prevHash != prev.hash) {
                out.push_back(finding("chain_link_broken", "critical", e.seq, e.eventId, e.subjectId, prev.hash,
                                      e.prevHash, "Previous-hash link does not match the preceding event."));
            }
        }
    }
    // Anchor of the first event.
    const ChainEvent& first = events.front();
    if (first.seq != expectedFirstSeq) {
        out.push_back(finding("sequence_gap", "critical", first.seq, first.eventId, first.subjectId,
                              std::to_string(expectedFirstSeq), std::to_string(first.seq),
                              "The chain does not start where expected; earlier events are missing."));
    }
    if (first.prevHash != expectedPrevHash) {
        out.push_back(finding("chain_link_broken", "critical", first.seq, first.eventId, first.subjectId,
                              expectedPrevHash, first.prevHash, "First verified event is not anchored correctly."));
    }
    std::stable_sort(out.begin(), out.end(), [](const Finding& a, const Finding& b) { return a.seq < b.seq; });
    return out;
}

// ===========================================================================
// Ledger cross-check: business tables vs chain
// ===========================================================================
std::vector<Finding> crossCheckLedger(Store& store, const TransactionFactory& factory) {
    std::vector<Finding> out;
    TransactionStore txns(store, factory);
    ChainRepository chain(store);
    JournalRepository journal(store);

    // Latest committed digest + legs per transaction according to the chain.
    struct ChainView {
        std::string digest;
        std::string legs;
        std::int64_t seq{0};
        bool completed{false};
    };
    std::map<std::string, ChainView> fromChain;
    auto st = store.db().statement(
        "SELECT seq, event_type, subject_id, payload FROM tlx_chain WHERE event_type IN "
        "('txn.submitted','txn.amended','txn.completed') ORDER BY seq");
    while (st.stepRow()) {
        try {
            const Value p = tetl::json::parse(st.columnText(3));
            ChainView& v = fromChain[st.columnText(2)];
            v.digest = p.getOptionalString("digest");
            v.seq = st.columnInt(0);
            if (st.columnText(1) == "txn.completed") {
                v.completed = true;
                if (const Value* l = p.find("legs")) v.legs = l->serialize();
            }
        } catch (const std::exception&) {
            out.push_back(finding("payload_unparseable", "high", st.columnInt(0), "", st.columnText(2), "JSON", "garbage",
                                  "Chain payload is not valid JSON."));
        }
    }

    std::set<std::string> seenRows;
    for (const auto& t : txns.all()) {
        seenRows.insert(t->id());
        const auto it = fromChain.find(t->id());
        if (it == fromChain.end()) {
            out.push_back(finding("ledger_row_unrecorded", "critical", 0, "", t->id(), "chain event", "none",
                                  "Transaction row has no corresponding chain record (inserted outside the engine)."));
            continue;
        }
        if (t->memo() == "[unreadable]") {
            out.push_back(finding("encrypted_field_tampered", "critical", it->second.seq, "", t->id(),
                                  "AES-GCM tag valid", "authentication failed",
                                  "Encrypted memo failed AES-256-GCM authentication (ciphertext or tag modified)."));
        }
        const std::string rowDigest = t->digest();
        if (rowDigest != it->second.digest) {
            out.push_back(finding("ledger_row_modified", "critical", it->second.seq, "", t->id(), it->second.digest,
                                  rowDigest,
                                  "Transaction row (amount, accounts, memo or other signed fields) differs from the "
                                  "version committed to the chain."));
        }
        const bool rowExecuted = t->executedAtMs().has_value();
        if (rowExecuted && it->second.completed) {
            Value legs = Value::array();
            for (const JournalLine& l : journal.forTransaction(t->id())) {
                Value leg = Value::object();
                leg.set("account", Value(l.accountId));
                leg.set("side", Value(toString(l.side)));
                leg.set("amountMinor", Value(l.amount.minorUnits()));
                legs.pushBack(std::move(leg));
            }
            if (legs.serialize() != it->second.legs) {
                out.push_back(finding("journal_mismatch", "critical", it->second.seq, "", t->id(), it->second.legs,
                                      legs.serialize(), "Journal lines differ from the legs recorded at execution."));
            }
        } else if (rowExecuted != it->second.completed) {
            out.push_back(finding("state_mismatch", "high", it->second.seq, "", t->id(),
                                  it->second.completed ? "executed" : "not executed",
                                  rowExecuted ? "executed" : "not executed",
                                  "Execution status in the table disagrees with the chain."));
        }
    }
    for (const auto& [id, view] : fromChain) {
        if (!seenRows.count(id)) {
            out.push_back(finding("ledger_row_missing", "critical", view.seq, "", id, "row present", "missing",
                                  "The chain records this transaction but its table row was deleted."));
        }
    }
    return out;
}

// ===========================================================================
// Strategies
// ===========================================================================
namespace {

void checkLocalCheckpoints(VerificationContext& ctx, const std::vector<ChainEvent>& events, VerificationRun& run) {
    CheckpointRepository local(ctx.store);
    std::vector<std::string> hashes;
    hashes.reserve(events.size());
    for (const auto& e : events) hashes.push_back(e.hash);
    const crypto::MerkleTree tree(hashes);
    for (const Checkpoint& cp : local.recent(50)) {
        if (!cp.signatureValid()) {
            run.findings.push_back(finding("checkpoint_signature_invalid", "critical", cp.treeSize, "", cp.witnessId,
                                           "valid Ed25519 signature", "invalid",
                                           "Stored checkpoint #" + std::to_string(cp.id) + " has an invalid signature."));
            continue;
        }
        if (ctx.witnesses) {
            const auto pinned = ctx.witnesses->pinnedKey(cp.witnessId);
            if (!pinned || *pinned != cp.witnessPublicKey) {
                run.findings.push_back(finding("checkpoint_key_untrusted", "critical", cp.treeSize, "", cp.witnessId,
                                               pinned ? *pinned : "configured witness", cp.witnessPublicKey,
                                               "Stored checkpoint is signed by a key that is not a configured witness "
                                               "(possible forged checkpoint)."));
                continue;
            }
        }
        if (cp.treeSize > static_cast<std::int64_t>(tree.size())) continue;   // reported by witness comparison
        const std::string root = tree.rootHex(static_cast<std::size_t>(cp.treeSize));
        if (root != cp.merkleRoot) {
            run.findings.push_back(finding("checkpoint_root_mismatch", "critical", cp.treeSize, "", cp.witnessId,
                                           cp.merkleRoot, root,
                                           "Events covered by checkpoint #" + std::to_string(cp.id) +
                                               " no longer hash to its signed Merkle root."));
        }
    }
}

void applyWitnessComparisons(const std::vector<WitnessComparison>& cmps, VerificationRun& run) {
    std::string overall = cmps.empty() ? "no_witness_configured" : "consistent";
    for (const auto& c : cmps) {
        run.checkpointTreeSize = std::max(run.checkpointTreeSize, c.witnessedTreeSize);
        if (c.status == "rollback") {
            run.rollbackSuspected = true;
            overall = "rollback";
            run.findings.push_back(finding("rollback_detected", "critical", c.witnessedTreeSize, "", c.witnessId,
                                           std::to_string(c.witnessedTreeSize), std::to_string(c.liveTreeSize), c.detail));
        } else if (c.status == "divergent") {
            if (overall != "rollback") overall = "divergent";
            run.rollbackSuspected = true;
            run.findings.push_back(finding("witness_divergence", "critical", c.witnessedTreeSize, "", c.witnessId,
                                           "history extending witnessed root", "different history", c.detail));
        } else if (c.status == "bad_signature" || c.status == "untrusted_key" || c.status == "witness_unavailable") {
            if (overall == "consistent") overall = c.status;
            run.findings.push_back(finding("witness_" + c.status, "high", c.witnessedTreeSize, "", c.witnessId, "", "",
                                           c.detail));
        } else if (c.status == "no_checkpoint" && overall == "consistent") {
            overall = "no_witness_checkpoint";
        }
    }
    run.witnessStatus = overall;
}

} // namespace

VerificationRun FullVerification::run(VerificationContext& ctx, const std::string& requestedBy) const {
    VerificationRun run;
    run.strategy = name();
    run.requestedBy = requestedBy;
    ChainRepository chain(ctx.store);
    // Read EVERY row (whatever its seq) so out-of-range/reordered seqs are seen.
    const auto events = chain.range(std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max());
    run.fromSeq = events.empty() ? 0 : events.front().seq;
    run.toSeq = events.empty() ? 0 : events.back().seq;
    run.eventsChecked = static_cast<std::int64_t>(events.size());
    run.findings = verifyChainEvents(events, 1, ChainEvent::genesisHash(), &ctx.pool, run.threadsUsed);
    for (auto& f : crossCheckLedger(ctx.store, ctx.factory)) run.findings.push_back(std::move(f));
    for (auto& f : ReconciliationService(ctx.store).reconcile(ctx.clock.nowMillis()).findings) {
        run.findings.push_back(std::move(f));
    }
    checkLocalCheckpoints(ctx, events, run);
    if (ctx.witnesses) applyWitnessComparisons(ctx.witnesses->compareAll(), run);
    else run.witnessStatus = "no_witness_configured";
    return run;
}

VerificationRun IncrementalVerification::run(VerificationContext& ctx, const std::string& requestedBy) const {
    VerificationRun run;
    run.strategy = name();
    run.requestedBy = requestedBy;
    ChainRepository chain(ctx.store);
    const auto head = chain.head();
    const std::int64_t live = head ? head->seq : 0;

    // Anchor: newest checkpoint that a configured witness signed.
    std::optional<Checkpoint> anchor;
    std::vector<WitnessComparison> cmps;
    if (ctx.witnesses) {
        for (const auto& w : ctx.witnesses->witnesses()) {
            WitnessComparison c;
            c.witnessId = w->id();
            c.liveTreeSize = live;
            const auto cp = w->latest();
            if (!cp) { c.status = "no_checkpoint"; cmps.push_back(c); continue; }
            c.witnessedTreeSize = cp->treeSize;
            if (!cp->signatureValid() || cp->witnessPublicKey != w->publicKeyHex()) {
                c.status = "bad_signature";
                c.detail = "Witness checkpoint signature invalid.";
            } else if (live < cp->treeSize) {
                c.status = "rollback";
                c.detail = "Live ledger has " + std::to_string(live) + " events; witness " + w->id() + " signed " +
                           std::to_string(cp->treeSize) + ".";
            } else {
                const auto at = chain.bySeq(cp->treeSize);
                if (!at || at->hash != cp->headHash) {
                    c.status = "divergent";
                    c.detail = "Event #" + std::to_string(cp->treeSize) + " no longer has the hash witness " + w->id() +
                               " signed; history before it was rewritten.";
                } else {
                    c.status = "consistent";
                    if (!anchor || cp->treeSize > anchor->treeSize) anchor = cp;
                }
            }
            cmps.push_back(c);
        }
    }
    applyWitnessComparisons(cmps, run);

    const std::int64_t from = anchor ? anchor->treeSize + 1 : 1;
    const std::string anchorHash = anchor ? anchor->headHash : ChainEvent::genesisHash();
    const auto events = chain.range(from, live);
    run.fromSeq = from;
    run.toSeq = live;
    run.eventsChecked = static_cast<std::int64_t>(events.size());
    for (auto& f : verifyChainEvents(events, from, anchorHash, &ctx.pool, run.threadsUsed)) {
        run.findings.push_back(std::move(f));
    }
    if (!anchor) {
        run.findings.push_back(finding("no_anchor", "info", 0, "", "", "witnessed checkpoint", "none",
                                       "No witnessed checkpoint yet: verified from genesis without an external anchor."));
    }
    return run;
}

VerificationRun EvidencePackageVerification::run(VerificationContext&, const std::string& requestedBy) const {
    VerificationRun run;
    run.strategy = name();
    run.requestedBy = requestedBy;
    const EvidenceReport report = EvidenceVerifier::verify(m_package, m_anchors);
    run.eventsChecked = static_cast<std::int64_t>(report.checks.size());
    run.checkpointTreeSize = report.checkpointTreeSize;
    run.witnessStatus = report.status;
    for (const auto& c : report.checks) {
        if (!c.passed) {
            run.findings.push_back(finding("evidence_" + c.name, "critical", 0, "", report.transactionId, "pass", "fail",
                                           c.detail));
        }
    }
    for (const auto& w : report.warnings) {
        run.findings.push_back(finding("evidence_warning", "info", 0, "", report.transactionId, "", "", w));
    }
    return run;
}

// ===========================================================================
// IntegrityEngine
// ===========================================================================
IntegrityEngine::IntegrityEngine(Store& store, const Clock& clock, const TransactionFactory& factory, ThreadPool& pool,
                                 WitnessCoordinator* witnesses)
    : m_store(store), m_clock(clock), m_factory(factory), m_pool(pool), m_witnesses(witnesses), m_runs(store) {
    registerStrategy(std::make_unique<FullVerification>());
    registerStrategy(std::make_unique<IncrementalVerification>());
}

void IntegrityEngine::registerStrategy(std::unique_ptr<VerificationStrategy> strategy) {
    const std::string n = strategy->name();
    m_strategies[n] = std::move(strategy);
}

std::vector<std::pair<std::string, std::string>> IntegrityEngine::strategies() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& [n, s] : m_strategies) out.emplace_back(n, s->description());
    out.emplace_back("evidence", EvidencePackageVerification("", {}).description());
    return out;
}

VerificationRun IntegrityEngine::execute(const VerificationStrategy& s, const std::string& requestedBy) {
    VerificationContext ctx{m_store, m_clock, m_factory, m_pool, m_witnesses};
    const auto started = std::chrono::steady_clock::now();
    const std::int64_t startedAt = m_clock.nowMillis();
    VerificationRun run = s.run(ctx, requestedBy);   // virtual dispatch on the strategy
    run.id = randomId("VER", 6);
    run.startedAtMs = startedAt;
    run.completedAtMs = m_clock.nowMillis();
    run.durationMicros = micros(started);
    const bool anyBad = std::any_of(run.findings.begin(), run.findings.end(),
                                    [](const Finding& f) { return f.severity != "info"; });
    run.status = anyBad ? "invalid" : "valid";
    return run;
}

VerificationRun IntegrityEngine::runWith(const VerificationStrategy& strategy, const std::string& requestedBy) {
    VerificationRun run = execute(strategy, requestedBy);
    m_runs.put(run, m_clock.nowMillis());
    return run;
}

VerificationRun IntegrityEngine::run(const std::string& strategyName, const std::string& requestedBy) {
    const auto it = m_strategies.find(strategyName);
    if (it == m_strategies.end()) throw ValidationException("Unknown verification strategy '" + strategyName + "'.");
    return runWith(*it->second, requestedBy);
}

VerificationRun IntegrityEngine::dryRun(const std::string& strategyName, const std::string& requestedBy) {
    const auto it = m_strategies.find(strategyName);
    if (it == m_strategies.end()) throw ValidationException("Unknown verification strategy '" + strategyName + "'.");
    return execute(*it->second, requestedBy);
}

std::optional<VerificationRun> IntegrityEngine::latest() const {
    auto page = m_runs.list(PageRequest{1, 1});
    if (page.items.empty()) return std::nullopt;
    return page.items.front();
}

PagedResult<VerificationRun> IntegrityEngine::history(PageRequest page) const { return m_runs.list(page); }

std::optional<VerificationRun> IntegrityEngine::get(const std::string& id) const { return m_runs.get(id); }

} // namespace tlx

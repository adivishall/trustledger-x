#pragma once
// ===========================================================================
// TrustLedger X — domain/TransactionFactory.h
//
// FACTORY PATTERN. The only place that knows which concrete subclass to
// instantiate for a kind name. Callers (HTTP layer, CLI, sync merge, CSV
// import, repository rehydration) receive std::unique_ptr<FinancialTransaction>
// and work through the base interface only.
//
// It is a registry (std::unordered_map<string, Creator>) rather than a
// hard-coded switch, so a new transaction type is added by registering one
// creator — the engine does not change (Open/Closed principle).
//
// Function overloading — four create() entry points for four input shapes:
//   create(const TransactionSpec&)                       canonical
//   create(const tetl::json::Value&, actor)              HTTP JSON body
//   create(kind, Money, from, to, actor)                 programmatic/tests
//   rehydrate(spec, id, createdAt, PersistedState)       storage
// ===========================================================================

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "tlx/domain/Transactions.h"

namespace tlx {

class Clock;

class TransactionFactory {
public:
    using Creator = std::function<std::unique_ptr<FinancialTransaction>(std::string id, const TransactionSpec&,
                                                                        Money amount, std::int64_t createdAtMs)>;

    explicit TransactionFactory(const Clock& clock);   // registers the five built-in types

    void registerType(const std::string& kind, Creator creator);
    bool supports(const std::string& kind) const;
    std::vector<std::string> kinds() const;

    // Parses an HTTP/CLI JSON body into a spec (no object created yet).
    static TransactionSpec specFromJson(const tetl::json::Value& body, const std::string& actor);

    std::unique_ptr<FinancialTransaction> create(const TransactionSpec& spec) const;
    std::unique_ptr<FinancialTransaction> create(const tetl::json::Value& body, const std::string& actor) const;
    std::unique_ptr<FinancialTransaction> create(TransactionKind kind, Money amount, const std::string& from,
                                                 const std::string& to, const std::string& actor) const;

    std::unique_ptr<FinancialTransaction> rehydrate(const TransactionSpec& spec, const std::string& id,
                                                    std::int64_t createdAtMs,
                                                    const FinancialTransaction::PersistedState& state) const;

    // Reversal convenience: amount defaults to the original amount.
    std::unique_ptr<FinancialTransaction> createReversalOf(const FinancialTransaction& original,
                                                           const std::string& actor, const std::string& memo) const;

private:
    std::unique_ptr<FinancialTransaction> build(std::string id, const TransactionSpec& spec,
                                                std::int64_t createdAtMs) const;

    const Clock& m_clock;
    std::unordered_map<std::string, Creator> m_creators;
};

} // namespace tlx

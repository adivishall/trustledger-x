// TrustLedger X — domain/TransactionFactory.cpp
#include "tlx/domain/TransactionFactory.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"

#include <algorithm>

namespace tlx {

namespace {
// Function template generating a Creator for any concrete subclass — one
// line per registration instead of five hand-written lambdas.
template <typename Concrete>
TransactionFactory::Creator creatorFor() {
    static_assert(std::is_base_of_v<FinancialTransaction, Concrete>,
                  "registered types must derive from FinancialTransaction");
    return [](std::string id, const TransactionSpec& spec, Money amount, std::int64_t at) {
        return std::unique_ptr<FinancialTransaction>(std::make_unique<Concrete>(std::move(id), spec, amount, at));
    };
}
} // namespace

TransactionFactory::TransactionFactory(const Clock& clock) : m_clock(clock) {
    registerType("credit", creatorFor<CreditTransaction>());
    registerType("debit", creatorFor<DebitTransaction>());
    registerType("transfer", creatorFor<TransferTransaction>());
    registerType("refund", creatorFor<RefundTransaction>());
    registerType("reversal", creatorFor<ReversalTransaction>());
}

void TransactionFactory::registerType(const std::string& kind, Creator creator) {
    if (!creator) throw std::invalid_argument("creator must be callable");
    m_creators[kind] = std::move(creator);
}

bool TransactionFactory::supports(const std::string& kind) const { return m_creators.count(kind) > 0; }

std::vector<std::string> TransactionFactory::kinds() const {
    std::vector<std::string> out;
    for (const auto& kv : m_creators) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}

std::unique_ptr<FinancialTransaction> TransactionFactory::build(std::string id, const TransactionSpec& spec,
                                                                std::int64_t createdAtMs) const {
    const auto it = m_creators.find(spec.kind);
    if (it == m_creators.end()) throw ValidationException("Unsupported transaction type '" + spec.kind + "'.");
    if (!spec.amount) throw ValidationException("Amount is required.");
    return it->second(std::move(id), spec, *spec.amount, createdAtMs);
}

std::unique_ptr<FinancialTransaction> TransactionFactory::create(const TransactionSpec& spec) const {
    return build(randomId("TXN", 8), spec, m_clock.nowMillis());
}

TransactionSpec TransactionFactory::specFromJson(const tetl::json::Value& body, const std::string& actor) {
    if (!body.isObject()) throw ValidationException("Request body must be a JSON object.");
    TransactionSpec spec;
    spec.kind = body.getOptionalString("type");
    if (spec.kind.empty()) spec.kind = body.getOptionalString("kind");
    const std::string currencyText = body.getOptionalString("currency");
    const auto currency = currencyFromCode(currencyText.empty() ? "INR" : currencyText);
    if (!currency) throw ValidationException("Unsupported currency '" + currencyText + "'.");
    const std::string amountText = body.getOptionalString("amount");
    if (!amountText.empty()) spec.amount = Money::parse(amountText, *currency);
    spec.sourceAccountId = body.getOptionalString("sourceAccountId");
    spec.destinationAccountId = body.getOptionalString("destinationAccountId");
    spec.originalTransactionId = body.getOptionalString("originalTransactionId");
    spec.memo = body.getOptionalString("memo");
    spec.category = body.getOptionalString("category");
    spec.idempotencyKey = body.getOptionalString("idempotencyKey");
    const std::string scheduled = body.getOptionalString("scheduledFor");
    if (!scheduled.empty()) spec.scheduledForMs = millisFromIso(scheduled);
    spec.createdBy = actor;
    return spec;
}

std::unique_ptr<FinancialTransaction> TransactionFactory::create(const tetl::json::Value& body,
                                                                 const std::string& actor) const {
    return create(specFromJson(body, actor));
}

std::unique_ptr<FinancialTransaction> TransactionFactory::create(TransactionKind kind, Money amount,
                                                                 const std::string& from, const std::string& to,
                                                                 const std::string& actor) const {
    TransactionSpec spec;
    spec.kind = toString(kind);
    spec.amount = amount;
    spec.sourceAccountId = from;
    spec.destinationAccountId = to;
    spec.createdBy = actor;
    return create(spec);
}

std::unique_ptr<FinancialTransaction> TransactionFactory::rehydrate(
    const TransactionSpec& spec, const std::string& id, std::int64_t createdAtMs,
    const FinancialTransaction::PersistedState& state) const {
    auto txn = build(id, spec, createdAtMs);
    txn->restoreState(state);
    return txn;
}

std::unique_ptr<FinancialTransaction> TransactionFactory::createReversalOf(const FinancialTransaction& original,
                                                                           const std::string& actor,
                                                                           const std::string& memo) const {
    TransactionSpec spec;
    spec.kind = "reversal";
    spec.amount = original.amount();
    spec.originalTransactionId = original.id();
    spec.createdBy = actor;
    spec.memo = memo;
    spec.category = "reversal";
    return create(spec);
}

} // namespace tlx

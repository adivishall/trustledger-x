#pragma once
// ===========================================================================
// TETL — services/TransactionService.h
//
// Orchestrates: validation -> envelope encryption -> canonical serialization
// -> chain hash -> single-transaction persist -> audit event.
// Never reports "saved" before SQLite confirms the insert (Improvement 3).
// ===========================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "models/ChainRecord.h"
#include "models/Transaction.h"

namespace tetl {

class Database;
class EncryptionManager;
class HashManager;
class TransactionRepository;
class AuditRepository;

// Validated, plain-text view the API layer fills from JSON.
struct NewTransactionRequest {
    std::string txnId;              // empty => auto-generate "TXN-<yymmdd>-<rand4>"
    std::string transactionType;    // "credit" / "debit"
    std::string amountString;       // decimal, e.g. "456.78" or paise as string
    std::string customerName;
    std::string description;
};

struct TransactionView {
    std::int64_t seq{0};
    std::string  txnId;
    std::string  type;              // "credit"/"debit"
    std::int64_t amountPaise{0};
    std::string  customerName;      // decrypted for display
    std::string  description;       // decrypted for display
    std::string  createdAtIso;
    bool         verified{false};   // true only after a fresh successful verify
    bool         verificationFailed{false};
    bool         decryptionFailed{false};
};

class TransactionService {
public:
    TransactionService(Database& db, const EncryptionManager& crypto,
                       const HashManager& hasher);

    // Validates strictly (backend source of truth, Improvement 2). Throws
    // std::invalid_argument with an HTTP-usable message.
    TransactionView create(const NewTransactionRequest& req);

    // Search/filter/sort with total count; pages are bounded at the SQL layer.
    struct ListQuery {
        std::string contains;        // id or name substring
        std::string typeFilter;      // "" | credit | debit
        std::string fromDateIso;     // "" or YYYY-MM-DD
        std::string toDateIso;
        std::string sortBy;          // date|amount|id
        bool        descending{true};
        std::int64_t page{1};
        std::int64_t pageSize{20};   // cap 100
        bool        onlyVerifiedLast{false};
    };
    struct ListResult {
        std::vector<TransactionView> rows;
        std::int64_t total{0};
        std::int64_t page{1};
        std::int64_t pageSize{20};
    };
    ListResult list(const ListQuery& q) const;

    std::optional<TransactionView> byId(const std::string& txnId) const;
    std::optional<TransactionView> bySeq(std::int64_t seq) const;

    struct Summary {
        std::int64_t totalRecords{0};
        std::int64_t validRecords{0};    // from the latest verification report
        std::int64_t failedRecords{0};
        std::int64_t malformedRecords{0};
        std::int64_t totalCreditsPaise{0};
        std::int64_t totalDebitsPaise{0};
        std::int64_t netFlowPaise{0};
        std::int64_t openingBalancePaise{0};
        std::int64_t balancePaise{0};    // opening + net
        std::string  verificationStatus; // never_verified | valid | invalid
        std::string  largestTxnId;
        std::int64_t largestPaise{0};
    };
    Summary summary() const;

private:
    Database* m_db;
    const EncryptionManager* m_crypto;
    const HashManager* m_hasher;
};

} // namespace tetl

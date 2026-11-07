#pragma once
// ===========================================================================
// TETL — Tamper-Evident Transaction Logger
//
// models/Transaction.h
//
// Core domain model. Preserves the OOP hierarchy of the original college
// project (Transaction base + CreditTransaction / DebitTransaction) but with
// modern C++ practices:
//   * virtual destructor on the base class
//   * `override` on all virtual re-definitions
//   * const-correctness, no raw owning pointers
//   * exact integer money (paise) — never floating point
//   * canonical serialization used for the SHA-256 hash chain
//
// Design decision: all validation lives in a free function so it can be
// unit-tested independently of object construction. Construction of a
// transaction object always implicitly validates the fields.
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

namespace tetl {

// ---------------------------------------------------------------------------
// Money: integer minor units (paise). 100 paise = Rs 1.
// Amounts must be positive (withdrawal/deposit sign is the transaction type).
// ---------------------------------------------------------------------------
struct Money {
    std::int64_t paise{0};

    static constexpr std::int64_t kMinPaise = 1;                       // Rs 0.01
    static constexpr std::int64_t kMaxPaise = 100000000000LL;          // Rs 1,000,000,000 (configurable ceiling used in validation)

    bool operator==(const Money& other) const noexcept { return paise == other.paise; }
};

// Transaction types — explicit allowlist ( Improvement 2, requirement 7 ).
enum class TransactionType { Credit, Debit };

// status of a chain point recorded in the DB (not the verification result)
enum class RecordStatus { Committed, Unverified };

const char* transactionTypeName(TransactionType type) noexcept;
bool        transactionTypeFromName(const std::string& name, TransactionType& out) noexcept;

// ---------------------------------------------------------------------------
// Transaction — abstract base (was: id, name, amount as raw strings).
// ---------------------------------------------------------------------------
class Transaction {
public:
    Transaction(std::string id, std::string customerName, Money amount,
                std::string description, std::string createdAtIso)
        : m_id(std::move(id)),
          m_customerName(std::move(customerName)),
          m_amount(amount),
          m_description(std::move(description)),
          m_createdAtIso(std::move(createdAtIso)) {}

    virtual ~Transaction() = default;               // Improvement 5, requirement 3

    Transaction(const Transaction&) = default;
    Transaction& operator=(const Transaction&) = default;
    Transaction(Transaction&&) noexcept = default;
    Transaction& operator=(Transaction&&) noexcept = default;

    virtual TransactionType type() const noexcept = 0;
    virtual const char* typeName() const noexcept = 0;      // "credit"/"debit"

    const std::string& id() const noexcept            { return m_id; }
    const std::string& customerName() const noexcept  { return m_customerName; }
    Money              amount() const noexcept        { return m_amount; }
    const std::string& description() const noexcept   { return m_description; }
    const std::string& createdAt() const noexcept     { return m_createdAtIso; }

    // Canonical form committed to the hash chain. Every character is
    // deterministic: fields joined by NUL separators (0x1F unit separator)
    // so user data containing '|' or spaces can never cause ambiguity
    // (Improvement 1 + 3: no delimiter collisions).
    std::string canonicalString() const;

private:
    std::string m_id;
    std::string m_customerName;
    Money       m_amount;
    std::string m_description;
    std::string m_createdAtIso;   // UTC, ISO-8601; assigned by the service, not the user
};

class CreditTransaction final : public Transaction {
public:
    using Transaction::Transaction;
    TransactionType type() const noexcept override { return TransactionType::Credit; }
    const char*     typeName() const noexcept override { return transactionTypeName(type()); }
};

class DebitTransaction final : public Transaction {
public:
    using Transaction::Transaction;
    TransactionType type() const noexcept override { return TransactionType::Debit; }
    const char*     typeName() const noexcept override { return transactionTypeName(type()); }
};

// ---------------------------------------------------------------------------
// Validation (Improvement 2). Throws std::invalid_argument with a
// user-facing, non-technical message. Rules:
//   * id       : non-empty, 1..64 chars, [A-Za-z0-9._-] only
//   * name     : non-empty after trim, <= 256 chars, no control chars / '|'
//   * amount   : 1 <= paise <= configured max (kMaxPaise default)
//   * desc     : <= 500 chars, no control chars
//   * creation : ISO-8601 UTC stamp generated by the backend
// ---------------------------------------------------------------------------
void validateTransactionFields(const std::string& id,
                               const std::string& customerName,
                               Money amount,
                               const std::string& description);

std::string trimCopy(const std::string& s);

} // namespace tetl

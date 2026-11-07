// TETL — models/Transaction.cpp
#include "models/Transaction.h"

#include <cctype>
#include <sstream>
#include <stdexcept>

namespace tetl {

const char* transactionTypeName(TransactionType type) noexcept {
    return type == TransactionType::Credit ? "credit" : "debit";
}

bool transactionTypeFromName(const std::string& name, TransactionType& out) noexcept {
    std::string lower;
    lower.reserve(name.size());
    for (char c : name) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (lower == "credit") { out = TransactionType::Credit; return true; }
    if (lower == "debit")  { out = TransactionType::Debit;  return true; }
    return false;
}

std::string trimCopy(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

static bool hasControlOrPipe(const std::string& s, bool allowPipe) {
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) return true;   // NO control characters
        if (c == 0x1F) return true;               // envelope separator, forbidden
        if (c == '|' && !allowPipe) return true;
    }
    return false;
}

void validateTransactionFields(const std::string& id,
                               const std::string& customerName,
                               Money amount,
                               const std::string& description) {
    if (id.empty()) throw std::invalid_argument("Transaction ID is required.");
    if (id.size() > 64) throw std::invalid_argument("Transaction ID must be at most 64 characters.");
    for (char c : id) {
        const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
        if (!ok) throw std::invalid_argument("Transaction ID may contain only letters, digits, '.', '_' and '-'.");
    }

    const std::string name = trimCopy(customerName);
    if (name.empty()) throw std::invalid_argument("Customer name is required.");
    if (name.size() > 256) throw std::invalid_argument("Customer name must be at most 256 characters.");
    if (hasControlOrPipe(name, false)) {
        throw std::invalid_argument("Customer name contains invalid control characters or '|'.");
    }

    if (amount.paise < Money::kMinPaise) {
        throw std::invalid_argument("Amount must be greater than zero.");
    }
    if (amount.paise > Money::kMaxPaise) {
        throw std::invalid_argument("Amount exceeds the maximum supported value (Rs 100,00,00,000).");
    }

    if (description.size() > 500) {
        throw std::invalid_argument("Description must be at most 500 characters.");
    }
    if (hasControlOrPipe(description, false)) {
        throw std::invalid_argument("Description contains invalid control characters or '|'.");
    }
}

static const char kSeparator = '\x1F';

std::string Transaction::canonicalString() const {
    std::ostringstream ss;
    ss << "TETL-TXN-v1" << kSeparator
       << m_id << kSeparator
       << customerName() << kSeparator
       << m_amount.paise << kSeparator
       << typeName() << kSeparator
       << m_description << kSeparator
       << m_createdAtIso;
    return ss.str();
}

} // namespace tetl

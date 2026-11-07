#pragma once
// ===========================================================================
// TrustLedger X — domain/Enums.h
//
// Closed vocabularies of the domain with string conversions. Enums are used
// for DATA (a state, a role), never to dispatch BEHAVIOUR: behaviour that
// varies by transaction type lives in virtual functions of the
// FinancialTransaction hierarchy (see Transactions.h). This is the direct fix
// for audit finding A-1 ("the original processing path switched on an enum").
// ===========================================================================

#include <optional>
#include <string>

namespace tlx {

enum class TransactionKind { Credit, Debit, Transfer, Refund, Reversal };

enum class TransactionState {
    Draft,
    PendingValidation,
    PendingApproval,
    Approved,
    Scheduled,
    Processing,
    Completed,
    Failed,
    Rejected,
    Expired,
    Cancelled,
    Disputed,
    Reversed,
};

enum class AccountKind { Customer, Internal, External };
enum class AccountStatus { Active, Frozen, Closed };
enum class Side { Debit, Credit };

enum class Role { Admin, Operator, Approver, Auditor };

enum class Permission {
    ManageUsers,
    ManagePolicy,
    OpenAccount,
    ManageAccounts,
    CreateTransaction,
    ApproveTransaction,
    ExecuteTransaction,
    ViewTransactions,
    ManageDisputes,
    VerifyIntegrity,
    RunForensics,
    ExportEvidence,
    ManageDevices,
    ResolveConflicts,
    ViewAudit,
    ViewAnalytics,
};

const char* toString(TransactionKind k) noexcept;
const char* toString(TransactionState s) noexcept;
const char* toString(AccountKind k) noexcept;
const char* toString(AccountStatus s) noexcept;
const char* toString(Side s) noexcept;
const char* toString(Role r) noexcept;
const char* toString(Permission p) noexcept;

// Overloaded parsers: the target enum is chosen by the output parameter's
// type (function overloading on parameter type).
bool parse(const std::string& text, TransactionKind& out) noexcept;
bool parse(const std::string& text, TransactionState& out) noexcept;
bool parse(const std::string& text, AccountKind& out) noexcept;
bool parse(const std::string& text, AccountStatus& out) noexcept;
bool parse(const std::string& text, Side& out) noexcept;
bool parse(const std::string& text, Role& out) noexcept;

// Function template built on the overloads: parse-or-throw with a message.
template <typename Enum>
Enum parseOrThrow(const std::string& text, const char* what);

bool isTerminal(TransactionState s) noexcept;

} // namespace tlx

#include "tlx/core/Errors.h"

namespace tlx {
template <typename Enum>
Enum parseOrThrow(const std::string& text, const char* what) {
    Enum value{};
    if (!parse(text, value)) throw ValidationException(std::string("Unknown ") + what + ": '" + text + "'.");
    return value;
}
} // namespace tlx

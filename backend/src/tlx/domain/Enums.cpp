// TrustLedger X — domain/Enums.cpp
#include "tlx/domain/Enums.h"

#include <array>
#include <utility>

namespace tlx {

namespace {

// One table per enum keeps toString/parse in sync (single source of truth).
template <typename E, std::size_t N>
using Table = std::array<std::pair<E, const char*>, N>;

constexpr Table<TransactionKind, 5> kKinds{{
    {TransactionKind::Credit, "credit"},
    {TransactionKind::Debit, "debit"},
    {TransactionKind::Transfer, "transfer"},
    {TransactionKind::Refund, "refund"},
    {TransactionKind::Reversal, "reversal"},
}};

constexpr Table<TransactionState, 13> kStates{{
    {TransactionState::Draft, "draft"},
    {TransactionState::PendingValidation, "pending_validation"},
    {TransactionState::PendingApproval, "pending_approval"},
    {TransactionState::Approved, "approved"},
    {TransactionState::Scheduled, "scheduled"},
    {TransactionState::Processing, "processing"},
    {TransactionState::Completed, "completed"},
    {TransactionState::Failed, "failed"},
    {TransactionState::Rejected, "rejected"},
    {TransactionState::Expired, "expired"},
    {TransactionState::Cancelled, "cancelled"},
    {TransactionState::Disputed, "disputed"},
    {TransactionState::Reversed, "reversed"},
}};

constexpr Table<AccountKind, 3> kAccountKinds{{
    {AccountKind::Customer, "customer"},
    {AccountKind::Internal, "internal"},
    {AccountKind::External, "external"},
}};

constexpr Table<AccountStatus, 3> kAccountStatuses{{
    {AccountStatus::Active, "active"},
    {AccountStatus::Frozen, "frozen"},
    {AccountStatus::Closed, "closed"},
}};

constexpr Table<Side, 2> kSides{{{Side::Debit, "debit"}, {Side::Credit, "credit"}}};

constexpr Table<Role, 4> kRoles{{
    {Role::Admin, "admin"},
    {Role::Operator, "operator"},
    {Role::Approver, "approver"},
    {Role::Auditor, "auditor"},
}};

constexpr Table<Permission, 16> kPermissions{{
    {Permission::ManageUsers, "manage_users"},
    {Permission::ManagePolicy, "manage_policy"},
    {Permission::OpenAccount, "open_account"},
    {Permission::ManageAccounts, "manage_accounts"},
    {Permission::CreateTransaction, "create_transaction"},
    {Permission::ApproveTransaction, "approve_transaction"},
    {Permission::ExecuteTransaction, "execute_transaction"},
    {Permission::ViewTransactions, "view_transactions"},
    {Permission::ManageDisputes, "manage_disputes"},
    {Permission::VerifyIntegrity, "verify_integrity"},
    {Permission::RunForensics, "run_forensics"},
    {Permission::ExportEvidence, "export_evidence"},
    {Permission::ManageDevices, "manage_devices"},
    {Permission::ResolveConflicts, "resolve_conflicts"},
    {Permission::ViewAudit, "view_audit"},
    {Permission::ViewAnalytics, "view_analytics"},
}};

template <typename E, std::size_t N>
const char* lookupName(const Table<E, N>& table, E value) noexcept {
    for (const auto& [e, name] : table) if (e == value) return name;
    return "unknown";
}

template <typename E, std::size_t N>
bool lookupValue(const Table<E, N>& table, const std::string& text, E& out) noexcept {
    for (const auto& [e, name] : table) {
        if (text == name) { out = e; return true; }
    }
    return false;
}

} // namespace

const char* toString(TransactionKind k) noexcept { return lookupName(kKinds, k); }
const char* toString(TransactionState s) noexcept { return lookupName(kStates, s); }
const char* toString(AccountKind k) noexcept { return lookupName(kAccountKinds, k); }
const char* toString(AccountStatus s) noexcept { return lookupName(kAccountStatuses, s); }
const char* toString(Side s) noexcept { return lookupName(kSides, s); }
const char* toString(Role r) noexcept { return lookupName(kRoles, r); }
const char* toString(Permission p) noexcept { return lookupName(kPermissions, p); }

bool parse(const std::string& t, TransactionKind& out) noexcept { return lookupValue(kKinds, t, out); }
bool parse(const std::string& t, TransactionState& out) noexcept { return lookupValue(kStates, t, out); }
bool parse(const std::string& t, AccountKind& out) noexcept { return lookupValue(kAccountKinds, t, out); }
bool parse(const std::string& t, AccountStatus& out) noexcept { return lookupValue(kAccountStatuses, t, out); }
bool parse(const std::string& t, Side& out) noexcept { return lookupValue(kSides, t, out); }
bool parse(const std::string& t, Role& out) noexcept { return lookupValue(kRoles, t, out); }

bool isTerminal(TransactionState s) noexcept {
    switch (s) {
        case TransactionState::Failed:
        case TransactionState::Rejected:
        case TransactionState::Expired:
        case TransactionState::Cancelled:
        case TransactionState::Reversed:
            return true;
        default:
            return false;
    }
}

} // namespace tlx

// TrustLedger X — domain/Security.cpp
#include "tlx/domain/Security.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/crypto/Crypto.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace tlx {

const std::set<Permission>& permissionsFor(Role role) {
    using P = Permission;
    static const std::map<Role, std::set<Permission>> table = {
        {Role::Admin,
         {P::ManageUsers, P::ManagePolicy, P::OpenAccount, P::ManageAccounts, P::ViewTransactions,
          P::VerifyIntegrity, P::RunForensics, P::ExportEvidence, P::ManageDevices, P::ResolveConflicts,
          P::ViewAudit, P::ViewAnalytics, P::ManageDisputes}},
        // Separation of duties: operators create & execute, but never approve.
        {Role::Operator,
         {P::OpenAccount, P::CreateTransaction, P::ExecuteTransaction, P::ViewTransactions, P::ManageDisputes,
          P::ExportEvidence, P::ManageDevices, P::ViewAnalytics}},
        {Role::Approver, {P::ApproveTransaction, P::ViewTransactions, P::ViewAnalytics, P::ResolveConflicts}},
        // Auditors are read-only + verification/forensics/evidence.
        {Role::Auditor,
         {P::ViewTransactions, P::VerifyIntegrity, P::RunForensics, P::ExportEvidence, P::ViewAudit,
          P::ViewAnalytics}},
    };
    return table.at(role);
}

User::User(std::string id, std::string username, std::string displayName, std::set<Role> roles)
    : m_id(std::move(id)), m_username(std::move(username)), m_displayName(std::move(displayName)) {
    if (m_username.size() < 3 || m_username.size() > 40) throw ValidationException("Username must be 3..40 characters.");
    for (char c : m_username) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-')) {
            throw ValidationException("Username may contain letters, digits, '.', '_' and '-'.");
        }
    }
    setRoles(std::move(roles));
}

void User::setRoles(std::set<Role> roles) {
    if (roles.empty()) throw ValidationException("A user needs at least one role.");
    m_roles = std::move(roles);
}

bool User::can(Permission p) const noexcept {
    if (!m_active) return false;
    return std::any_of(m_roles.begin(), m_roles.end(),
                       [p](Role r) { return permissionsFor(r).count(p) > 0; });
}

std::set<Permission> User::permissions() const {
    std::set<Permission> out;
    for (Role r : m_roles) {
        const auto& ps = permissionsFor(r);
        out.insert(ps.begin(), ps.end());
    }
    return out;
}

void User::setCredentials(std::string passwordHash, std::string signingPublicKey, std::string sealedSigningKey,
                          std::string keySalt) {
    m_passwordHash = std::move(passwordHash);
    m_signingPublicKey = std::move(signingPublicKey);
    m_sealedSigningKey = std::move(sealedSigningKey);
    m_keySalt = std::move(keySalt);
}

const char* toString(ApprovalDecision d) noexcept { return d == ApprovalDecision::Approve ? "approve" : "reject"; }

std::string ApprovalRecord::messageFor(const std::string& txnId, int version, const std::string& digest,
                                       const std::string& approverId, const std::string& decision,
                                       std::int64_t signedAtMs, std::int64_t expiresAtMs,
                                       const std::string& reasonSha256) {
    std::ostringstream ss;
    ss << "TLX-APPROVAL-v1|" << txnId << "|" << version << "|" << digest << "|" << approverId << "|" << decision
       << "|" << signedAtMs << "|" << expiresAtMs << "|" << reasonSha256;
    return ss.str();
}

std::string ApprovalRecord::signingMessage() const {
    return messageFor(transactionId, transactionVersion, transactionDigest, approverId, toString(decision),
                      signedAtMs, expiresAtMs, crypto::sha256Hex(reason));
}

bool ApprovalRecord::signatureValid() const noexcept {
    return crypto::Ed25519KeyPair::verifyHex(publicKeyHex, signingMessage(), signatureHex);
}

ApprovalPolicy::ApprovalPolicy()
    : m_rules({
          {Currency::INR, 50'000'00, 2},        // >= Rs 50,000      -> 2 approvals
          {Currency::INR, 10'00'000'00, 3},     // >= Rs 10,00,000   -> 3 approvals
          {Currency::USD, 1'000'00, 2},
          {Currency::EUR, 1'000'00, 2},
          {Currency::GBP, 1'000'00, 2},
          {Currency::JPY, 150'000, 2},
          {Currency::KWD, 300'000, 2},
      }),
      m_approvalValidityMs(48 * kMillisPerHour),
      m_pendingExpiryMs(72 * kMillisPerHour) {}

int ApprovalPolicy::requiredApprovalsFor(const Money& amount) const {
    int required = 0;
    for (const ApprovalRule& r : m_rules) {
        if (r.currency == amount.currency() && amount.minorUnits() >= r.minAmountMinor) {
            required = std::max(required, r.requiredApprovals);
        }
    }
    return required;
}

void ApprovalPolicy::setRules(std::vector<ApprovalRule> rules) {
    for (const ApprovalRule& r : rules) {
        if (r.minAmountMinor <= 0) throw ValidationException("Approval thresholds must be positive.");
        if (r.requiredApprovals < 1 || r.requiredApprovals > 5) {
            throw ValidationException("Required approvals must be between 1 and 5.");
        }
    }
    std::sort(rules.begin(), rules.end(), [](const ApprovalRule& a, const ApprovalRule& b) {
        return a.currency != b.currency ? a.currency < b.currency : a.minAmountMinor < b.minAmountMinor;
    });
    m_rules = std::move(rules);
}

void ApprovalPolicy::setDurations(std::int64_t approvalValidityMs, std::int64_t pendingExpiryMs) {
    if (approvalValidityMs < kMillisPerHour / 60 || pendingExpiryMs < kMillisPerHour / 60) {
        throw ValidationException("Durations must be at least one minute.");
    }
    m_approvalValidityMs = approvalValidityMs;
    m_pendingExpiryMs = pendingExpiryMs;
}

const char* toString(DisputeStatus s) noexcept {
    switch (s) {
        case DisputeStatus::Open: return "open";
        case DisputeStatus::Upheld: return "upheld";
        case DisputeStatus::Rejected: return "rejected";
    }
    return "unknown";
}

bool parse(const std::string& text, DisputeStatus& out) noexcept {
    if (text == "open") { out = DisputeStatus::Open; return true; }
    if (text == "upheld") { out = DisputeStatus::Upheld; return true; }
    if (text == "rejected") { out = DisputeStatus::Rejected; return true; }
    return false;
}

} // namespace tlx

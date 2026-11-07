#pragma once
// ===========================================================================
// TrustLedger X — domain/Security.h
//
// Users, roles, permissions, approval records, approval policy, disputes.
//
// Role -> permission mapping is DATA (a std::map of std::set), so checks are
// `user.can(Permission::ApproveTransaction)` — not role-name comparisons
// scattered through the code.
//
// ApprovalRecord binds a decision to an exact transaction VERSION + DIGEST
// and carries an Ed25519 signature over a canonical message. A verifier only
// needs the approver's public key to check it, so approvals are
// independently auditable (they travel inside evidence packages).
// ===========================================================================

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tlx/core/Money.h"
#include "tlx/domain/Enums.h"

namespace tlx {

const std::set<Permission>& permissionsFor(Role role);

class User {
public:
    User(std::string id, std::string username, std::string displayName, std::set<Role> roles);

    const std::string& id() const noexcept { return m_id; }
    const std::string& username() const noexcept { return m_username; }
    const std::string& displayName() const noexcept { return m_displayName; }
    const std::set<Role>& roles() const noexcept { return m_roles; }
    bool active() const noexcept { return m_active; }
    bool hasRole(Role r) const noexcept { return m_roles.count(r) > 0; }
    bool can(Permission p) const noexcept;
    std::set<Permission> permissions() const;

    // Credentials (hashes / sealed blobs only — never plaintext).
    const std::string& passwordHash() const noexcept { return m_passwordHash; }
    const std::string& signingPublicKey() const noexcept { return m_signingPublicKey; }
    const std::string& sealedSigningKey() const noexcept { return m_sealedSigningKey; }
    const std::string& keySalt() const noexcept { return m_keySalt; }

    void setCredentials(std::string passwordHash, std::string signingPublicKey, std::string sealedSigningKey,
                        std::string keySalt);
    void deactivate() noexcept { m_active = false; }
    void setActive(bool a) noexcept { m_active = a; }
    void setRoles(std::set<Role> roles);

private:
    std::string m_id;
    std::string m_username;
    std::string m_displayName;
    std::set<Role> m_roles;
    bool m_active{true};
    std::string m_passwordHash;
    std::string m_signingPublicKey;
    std::string m_sealedSigningKey;
    std::string m_keySalt;
};

enum class ApprovalDecision { Approve, Reject };
const char* toString(ApprovalDecision d) noexcept;

struct ApprovalRecord {
    std::string id;
    std::string transactionId;
    int transactionVersion{1};
    std::string transactionDigest;   // SHA-256 of FinancialTransaction::canonicalJson()
    std::string approverId;
    ApprovalDecision decision{ApprovalDecision::Approve};
    std::string reason;
    std::int64_t signedAtMs{0};
    std::int64_t expiresAtMs{0};
    std::string publicKeyHex;
    std::string signatureHex;

    // "TLX-APPROVAL-v1|txn|version|digest|approver|decision|signedAt|expiresAt|sha256(reason)"
    std::string signingMessage() const;
    // Same message rebuilt from public fields only (reason disclosed as its
    // SHA-256), used by the independent evidence verifier.
    static std::string messageFor(const std::string& txnId, int version, const std::string& digest,
                                  const std::string& approverId, const std::string& decision,
                                  std::int64_t signedAtMs, std::int64_t expiresAtMs,
                                  const std::string& reasonSha256);
    bool signatureValid() const noexcept;
    bool appliesTo(const std::string& digest) const noexcept { return digest == transactionDigest; }
    bool expiredAt(std::int64_t nowMs) const noexcept { return nowMs >= expiresAtMs; }
};

// Threshold rules: amounts >= minAmount (per currency) need N approvals.
struct ApprovalRule {
    Currency currency{Currency::INR};
    std::int64_t minAmountMinor{0};
    int requiredApprovals{0};
};

class ApprovalPolicy {
public:
    ApprovalPolicy();   // sensible defaults (INR 50,000 -> 2 approvals, ...)

    int requiredApprovalsFor(const Money& amount) const;
    const std::vector<ApprovalRule>& rules() const noexcept { return m_rules; }
    void setRules(std::vector<ApprovalRule> rules);          // validated
    std::int64_t approvalValidityMs() const noexcept { return m_approvalValidityMs; }
    std::int64_t pendingExpiryMs() const noexcept { return m_pendingExpiryMs; }
    void setDurations(std::int64_t approvalValidityMs, std::int64_t pendingExpiryMs);

private:
    std::vector<ApprovalRule> m_rules;
    std::int64_t m_approvalValidityMs;
    std::int64_t m_pendingExpiryMs;
};

enum class DisputeStatus { Open, Upheld, Rejected };
const char* toString(DisputeStatus s) noexcept;
bool parse(const std::string& text, DisputeStatus& out) noexcept;

struct Dispute {
    std::string id;
    std::string transactionId;
    std::string openedBy;
    std::string reason;
    DisputeStatus status{DisputeStatus::Open};
    std::string resolution;
    std::string resolvedBy;
    std::string compensatingTransactionId;
    std::int64_t openedAtMs{0};
    std::int64_t resolvedAtMs{0};
};

} // namespace tlx

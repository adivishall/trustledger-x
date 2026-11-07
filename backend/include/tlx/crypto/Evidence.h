#pragma once
// ===========================================================================
// TrustLedger X — crypto/Evidence.h
//
// Independent evidence verification (no database, no server).
//
// An evidence package ("tlx-evidence/1", JSON) lets an organization give an
// auditor proof about ONE transaction without database access:
//   transaction canonical form + digest, signed approvals, journal legs,
//   the transaction's chain events with RFC 9162 inclusion proofs, a
//   witness-signed checkpoint, a manifest of section hashes, and the
//   organization's signature over the manifest.
//
// EvidenceVerifier re-derives everything from first principles. It takes
// TRUST ANCHORS (pinned public keys) from the auditor: a package that is
// internally consistent but signed by keys the auditor did not pin is
// reported VERIFIED_UNPINNED, never silently "valid".
//
// Data minimisation: customer names and memos are NOT in the package; only
// their SHA-256 commitments (memoSha256 inside the canonical transaction).
// ===========================================================================

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace tlx {

struct EvidenceTrustAnchors {
    std::set<std::string> witnessKeys;        // hex Ed25519 public keys
    std::set<std::string> organizationKeys;
};

struct EvidenceCheck {
    std::string name;
    bool passed{false};
    std::string detail;
};

struct EvidenceReport {
    std::string status;                       // VERIFIED | VERIFIED_UNPINNED | FAILED
    std::string transactionId;
    std::string transactionDigest;
    std::int64_t checkpointTreeSize{0};
    std::vector<EvidenceCheck> checks;
    std::vector<std::string> warnings;

    bool passed() const noexcept { return status != "FAILED"; }
    std::string toText() const;               // human-readable report
    std::string toJson() const;               // machine-readable report
};

class EvidenceVerifier {
public:
    static constexpr const char* kSchema = "tlx-evidence/1";
    static EvidenceReport verify(const std::string& packageJson, const EvidenceTrustAnchors& anchors);
};

} // namespace tlx

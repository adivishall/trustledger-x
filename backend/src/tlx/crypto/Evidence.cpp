// TrustLedger X — crypto/Evidence.cpp  (independent evidence verifier)
#include "tlx/crypto/Evidence.h"

#include "tlx/crypto/ChainModel.h"
#include "tlx/crypto/Crypto.h"
#include "tlx/crypto/Merkle.h"
#include "tlx/domain/Security.h"
#include "util/Json.h"

#include <algorithm>
#include <map>
#include <sstream>

namespace tlx {

using tetl::json::Value;

namespace {

std::int64_t num(const Value& v, const char* key) {
    const Value* f = v.find(key);
    return f ? f->asInt(0) : 0;
}
std::string str(const Value& v, const char* key) { return v.getOptionalString(key); }

class Checker {
public:
    explicit Checker(EvidenceReport& r) : m_report(r) {}
    bool check(const std::string& name, bool ok, const std::string& detail) {
        m_report.checks.push_back({name, ok, detail});
        if (!ok) m_failed = true;
        return ok;
    }
    bool failed() const noexcept { return m_failed; }

private:
    EvidenceReport& m_report;
    bool m_failed{false};
};

} // namespace

std::string EvidenceReport::toText() const {
    std::ostringstream ss;
    ss << "TrustLedger X — Independent Evidence Verification Report\n"
       << "=========================================================\n"
       << "Result:            " << status << "\n"
       << "Transaction:       " << transactionId << "\n"
       << "Digest:            " << transactionDigest << "\n"
       << "Checkpoint size:   " << checkpointTreeSize << "\n\n";
    for (const EvidenceCheck& c : checks) {
        ss << (c.passed ? "  [PASS] " : "  [FAIL] ") << c.name << " — " << c.detail << "\n";
    }
    if (!warnings.empty()) {
        ss << "\nWarnings:\n";
        for (const auto& w : warnings) ss << "  - " << w << "\n";
    }
    ss << "\nThis report states what the package PROVES cryptographically. It does not assess whether the\n"
          "underlying business activity was legitimate.\n";
    return ss.str();
}

std::string EvidenceReport::toJson() const {
    Value o = Value::object();
    o.set("status", Value(status));
    o.set("transactionId", Value(transactionId));
    o.set("transactionDigest", Value(transactionDigest));
    o.set("checkpointTreeSize", Value(checkpointTreeSize));
    Value arr = Value::array();
    for (const auto& c : checks) {
        Value x = Value::object();
        x.set("name", Value(c.name));
        x.set("passed", Value(c.passed));
        x.set("detail", Value(c.detail));
        arr.pushBack(std::move(x));
    }
    o.set("checks", std::move(arr));
    Value w = Value::array();
    for (const auto& s : warnings) w.pushBack(Value(s));
    o.set("warnings", std::move(w));
    return o.serialize();
}

EvidenceReport EvidenceVerifier::verify(const std::string& packageJson, const EvidenceTrustAnchors& anchors) {
    EvidenceReport report;
    Checker ck(report);
    Value pkg;
    try {
        pkg = tetl::json::parse(packageJson);
    } catch (const std::exception& e) {
        ck.check("structure", false, std::string("Package is not valid JSON: ") + e.what());
        report.status = "FAILED";
        return report;
    }

    // ---- 1. structure ---------------------------------------------------------
    const char* sections[] = {"transaction", "approvals", "journal", "events", "checkpoint"};
    bool structureOk = pkg.isObject() && str(pkg, "schema") == kSchema;
    std::string missing;
    for (const char* s : sections) {
        if (!pkg.has(s)) { structureOk = false; missing += std::string(" ") + s; }
    }
    if (!pkg.has("manifest") || !pkg.has("signature")) { structureOk = false; missing += " manifest/signature"; }
    if (!ck.check("structure", structureOk,
                  structureOk ? "Schema tlx-evidence/1 with all required sections."
                              : "Unsupported schema or missing sections:" + missing)) {
        report.status = "FAILED";
        return report;
    }
    const Value& txn = *pkg.find("transaction");
    const Value& approvals = *pkg.find("approvals");
    const Value& journal = *pkg.find("journal");
    const Value& events = *pkg.find("events");
    const Value& cp = *pkg.find("checkpoint");
    const Value& manifest = *pkg.find("manifest");
    report.transactionId = str(txn, "id");

    // ---- 2. manifest + organization signature ---------------------------------
    bool manifestOk = true;
    std::string manifestDetail = "All section hashes match.";
    const Value* secHashes = manifest.find("sections");
    if (!secHashes || !secHashes->isObject()) {
        manifestOk = false;
        manifestDetail = "Manifest has no section hashes.";
    } else {
        for (const char* s : sections) {
            const std::string expected = secHashes->getOptionalString(s);
            const std::string actual = crypto::sha256Hex(pkg.find(s)->serialize());
            if (expected != actual) {
                manifestOk = false;
                manifestDetail = std::string("Section '") + s + "' was altered or removed after export.";
                break;
            }
        }
    }
    const std::string manifestHash = secHashes ? crypto::sha256Hex(secHashes->serialize()) : "";
    if (manifestOk && str(manifest, "manifestHash") != manifestHash) {
        manifestOk = false;
        manifestDetail = "Manifest hash does not match its section list.";
    }
    ck.check("manifest", manifestOk, manifestDetail);

    const Value& sig = *pkg.find("signature");
    const std::string orgKey = str(sig, "publicKey");
    const bool orgSigOk =
        crypto::Ed25519KeyPair::verifyHex(orgKey, "TLX-EVIDENCE-v1|" + manifestHash, str(sig, "signature"));
    ck.check("organization_signature", orgSigOk,
             orgSigOk ? "Manifest signed by organization key " + crypto::Ed25519KeyPair::keyIdFor(orgKey) + "."
                      : "Organization signature over the manifest is missing or invalid.");
    bool unpinned = false;
    if (anchors.organizationKeys.empty()) {
        report.warnings.push_back("No organization key pinned: the exporter's identity is not established.");
        unpinned = true;
    } else if (!anchors.organizationKeys.count(orgKey)) {
        ck.check("organization_key_pinned", false, "Package signed by an organization key the auditor does not trust.");
    }

    // ---- 3. transaction digest -----------------------------------------------
    const std::string canonical = str(txn, "canonicalJson");
    const std::string digest = str(txn, "digest");
    report.transactionDigest = digest;
    bool digestOk = crypto::sha256Hex(canonical) == digest && digest.size() == 64;
    std::string digestDetail = "SHA-256(canonical form) matches the stated digest.";
    if (digestOk) {
        try {
            const Value c = tetl::json::parse(canonical);
            const bool fieldsMatch = str(c, "id") == report.transactionId &&
                                     num(c, "amountMinor") == num(txn, "amountMinor") &&
                                     str(c, "currency") == str(txn, "currency") &&
                                     str(c, "source") == str(txn, "source") &&
                                     str(c, "destination") == str(txn, "destination") &&
                                     num(c, "version") == num(txn, "version");
            if (!fieldsMatch) {
                digestOk = false;
                digestDetail = "Displayed transaction fields disagree with the signed canonical form.";
            }
        } catch (const std::exception&) {
            digestOk = false;
            digestDetail = "Canonical form is not valid JSON.";
        }
    } else {
        digestDetail = "Digest does not match the canonical transaction form.";
    }
    ck.check("transaction_digest", digestOk, digestDetail);

    // ---- 4. approvals ---------------------------------------------------------
    const std::int64_t required = num(pkg, "requiredApprovals");
    const std::string creator = str(txn, "createdBy");
    std::set<std::string> validApprovers;
    bool approvalSigsOk = true;
    std::string approvalDetail;
    for (std::size_t i = 0; approvals.isArray() && i < approvals.size(); ++i) {
        const Value& a = approvals.at(i);
        const std::string msg = ApprovalRecord::messageFor(
            report.transactionId, static_cast<int>(num(a, "version")), str(a, "digest"), str(a, "approverId"),
            str(a, "decision"), num(a, "signedAtMs"), num(a, "expiresAtMs"), str(a, "reasonSha256"));
        const bool sigOk = crypto::Ed25519KeyPair::verifyHex(str(a, "publicKey"), msg, str(a, "signature"));
        if (!sigOk) {
            approvalSigsOk = false;
            approvalDetail += " approval " + str(a, "approvalId") + " has an invalid signature;";
            continue;
        }
        if (str(a, "decision") == "approve" && str(a, "digest") == digest && num(a, "version") == num(txn, "version") &&
            str(a, "approverId") != creator) {
            validApprovers.insert(str(a, "approverId"));
        }
    }
    ck.check("approval_signatures", approvalSigsOk,
             approvalSigsOk ? std::to_string(approvals.size()) + " approval record(s) carry valid Ed25519 signatures."
                            : "Invalid approval signature(s):" + approvalDetail);
    const bool quorumOk = static_cast<std::int64_t>(validApprovers.size()) >= required;
    ck.check("approval_quorum", quorumOk,
             std::to_string(validApprovers.size()) + " distinct approver(s) signed the exact digest; " +
                 std::to_string(required) + " required.");

    // ---- 5. chain events + Merkle inclusion -----------------------------------
    const std::int64_t treeSize = num(cp, "treeSize");
    report.checkpointTreeSize = treeSize;
    const std::string root = str(cp, "merkleRoot");
    bool eventsOk = events.isArray() && events.size() > 0;
    bool merkleOk = eventsOk;
    bool completedSeen = false;
    std::string eventsDetail = eventsOk ? "" : "No chain events included.";
    std::int64_t prevSeq = 0;
    std::string prevHash;
    for (std::size_t i = 0; events.isArray() && i < events.size(); ++i) {
        const Value& e = events.at(i);
        ChainEvent ev;
        ev.seq = num(e, "seq");
        ev.eventId = str(e, "eventId");
        ev.type = str(e, "type");
        ev.subjectId = str(e, "subjectId");
        ev.payload = str(e, "payload");
        ev.payloadHash = str(e, "payloadHash");
        ev.prevHash = str(e, "prevHash");
        ev.hash = str(e, "hash");
        ev.createdAtMs = num(e, "createdAtMs");
        if (ChainEvent::computePayloadHash(ev.payload) != ev.payloadHash) {
            eventsOk = false;
            eventsDetail += " event #" + std::to_string(ev.seq) + " payload altered;";
        }
        if (ChainEvent::computeHash(ev) != ev.hash) {
            eventsOk = false;
            eventsDetail += " event #" + std::to_string(ev.seq) + " hash mismatch;";
        }
        if (ev.subjectId != report.transactionId) {
            eventsOk = false;
            eventsDetail += " event #" + std::to_string(ev.seq) + " belongs to another subject;";
        }
        if (i > 0 && ev.seq <= prevSeq) {
            eventsOk = false;
            eventsDetail += " events out of order;";
        }
        if (i > 0 && ev.seq == prevSeq + 1 && ev.prevHash != prevHash) {
            eventsOk = false;
            eventsDetail += " broken link at #" + std::to_string(ev.seq) + ";";
        }
        prevSeq = ev.seq;
        prevHash = ev.hash;
        std::vector<std::string> proof;
        if (const Value* p = e.find("merkleProof"); p && p->isArray()) {
            for (std::size_t k = 0; k < p->size(); ++k) proof.push_back(p->at(k).asString());
        }
        if (ev.seq < 1 || ev.seq > treeSize ||
            !crypto::MerkleTree::verifyInclusion(ev.hash, static_cast<std::size_t>(ev.seq - 1),
                                                 static_cast<std::size_t>(treeSize), proof, root)) {
            merkleOk = false;
        }
        if (ev.type == "txn.completed") {
            try {
                const Value payload = tetl::json::parse(ev.payload);
                const bool sameDigest = str(payload, "digest") == digest;
                std::string legs, journalLegs;
                if (const Value* l = payload.find("legs")) legs = l->serialize();
                Value jl = Value::array();
                for (std::size_t k = 0; journal.isArray() && k < journal.size(); ++k) {
                    Value leg = Value::object();
                    leg.set("account", Value(str(journal.at(k), "account")));
                    leg.set("side", Value(str(journal.at(k), "side")));
                    leg.set("amountMinor", Value(num(journal.at(k), "amountMinor")));
                    jl.pushBack(std::move(leg));
                }
                journalLegs = jl.serialize();
                completedSeen = sameDigest && legs == journalLegs;
                if (!completedSeen) eventsDetail += " completion event disagrees with digest or journal legs;";
            } catch (const std::exception&) {
                eventsOk = false;
            }
        }
    }
    ck.check("chain_events", eventsOk,
             eventsOk ? std::to_string(events.size()) + " chain event(s) re-hashed and linked correctly."
                      : "Chain event problems:" + eventsDetail);
    ck.check("ledger_execution", completedSeen,
             completedSeen ? "Completion event commits to this digest and exactly these journal legs."
                           : "No completion event matching the digest and journal legs.");
    ck.check("merkle_inclusion", merkleOk,
             merkleOk ? "Every event is included in the checkpoint's Merkle root (size " + std::to_string(treeSize) + ")."
                      : "One or more events are NOT included in the checkpoint's Merkle tree.");

    // ---- 6. checkpoint --------------------------------------------------------
    Checkpoint c;
    c.treeSize = treeSize;
    c.headHash = str(cp, "headHash");
    c.merkleRoot = root;
    c.createdAtMs = num(cp, "createdAtMs");
    c.previousCheckpointHash = str(cp, "previousCheckpointHash");
    c.witnessId = str(cp, "witnessId");
    c.witnessPublicKey = str(cp, "witnessPublicKey");
    c.signature = str(cp, "signature");
    const bool cpSig = c.signatureValid();
    ck.check("checkpoint_signature", cpSig,
             cpSig ? "Checkpoint signed by witness '" + c.witnessId + "' (key " +
                         crypto::Ed25519KeyPair::keyIdFor(c.witnessPublicKey) + ")."
                   : "Witness signature on the checkpoint is invalid.");
    if (anchors.witnessKeys.empty()) {
        report.warnings.push_back("No witness key pinned: checkpoint independence is not established.");
        unpinned = true;
    } else if (!anchors.witnessKeys.count(c.witnessPublicKey)) {
        ck.check("witness_key_pinned", false, "Checkpoint signed by a witness key the auditor does not trust.");
    }

    report.status = ck.failed() ? "FAILED" : (unpinned ? "VERIFIED_UNPINNED" : "VERIFIED");
    return report;
}

} // namespace tlx

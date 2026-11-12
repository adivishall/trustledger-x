#pragma once
// ===========================================================================
// TrustLedger X — services/Witness.h
//
// Checkpoint WITNESSES: the answer to audit finding S-1 ("the database and
// the HMAC checkpoint key live on the same machine").
//
// A witness is an independent party that:
//   1. holds its OWN Ed25519 signing key (never on the ledger host),
//   2. keeps its OWN append-only log of every checkpoint it has signed,
//   3. refuses to sign a checkpoint that does not EXTEND the last one it
//      signed — it checks an RFC 9162 consistency proof — so it will not
//      help anyone fork, truncate or roll back history.
//
// Guarantee this gives (and its limits — documented, not overstated):
//   * An attacker who controls the ledger host (database + org key) can
//     rewrite or roll back the database, but cannot make the history agree
//     with what the witness signed earlier: verification compares the live
//     chain against the witness's log and reports rollback/divergence.
//   * Events appended AFTER the last witnessed checkpoint are only protected
//     by the local hash chain until the next checkpoint.
//   * If the attacker ALSO controls the witness (or every witness in a
//     k-of-n set), detection is not possible. Hashing alone never prevents
//     deletion or rollback; it only makes them detectable relative to an
//     anchor the attacker cannot rewrite.
//
// CheckpointWitness is an abstract interface (runtime polymorphism). The
// implementation here, DirectoryWitness, keeps its key + log in a directory
// that in deployment lives on another machine/volume (or an HSM-backed
// service); a remote HTTP witness is a drop-in subclass (future work).
// ===========================================================================

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tlx/crypto/ChainModel.h"
#include "tlx/crypto/Crypto.h"

namespace tlx {

struct CheckpointRequest {
    std::int64_t treeSize{0};
    std::string headHash;
    std::string merkleRoot;
    std::int64_t createdAtMs{0};
    // Proof that [0, previousTreeSize) of the witness's last checkpoint is a
    // prefix of the new tree. Empty for the first checkpoint.
    std::vector<std::string> consistencyProof;
};

class CheckpointWitness {
public:
    virtual ~CheckpointWitness() = default;
    virtual std::string id() const = 0;
    virtual std::string publicKeyHex() const = 0;
    // Signs if and only if the request consistently extends the witness log.
    // Throws IntegrityException with the reason when it refuses.
    virtual Checkpoint cosign(const CheckpointRequest& request) = 0;
    virtual std::optional<Checkpoint> latest() const = 0;
    virtual std::vector<Checkpoint> history() const = 0;
};

class DirectoryWitness final : public CheckpointWitness {
public:
    // Creates the directory (0700) and a key (0600) on first use. With
    // allowCreate = false (TLX_REQUIRE_EXISTING_KEYS=1) a missing directory or
    // key is an error and nothing is generated.
    DirectoryWitness(std::string witnessId, std::string directory, bool allowCreate = true);

    std::string id() const override { return m_id; }
    std::string publicKeyHex() const override { return m_publicKey; }
    Checkpoint cosign(const CheckpointRequest& request) override;
    std::optional<Checkpoint> latest() const override;
    std::vector<Checkpoint> history() const override;

    const std::string& directory() const noexcept { return m_dir; }

private:
    void append(const Checkpoint& cp) const;
    std::string logPath() const;

    std::string m_id;
    std::string m_dir;
    std::unique_ptr<crypto::Ed25519KeyPair> m_key;
    std::string m_publicKey;
};

// The ledger side: builds checkpoint requests, collects cosignatures from a
// k-of-n witness set and compares the live chain with what was witnessed.
class ChainRepository;
class CheckpointRepository;
class Store;

struct WitnessComparison {
    std::string witnessId;
    std::string status;          // consistent | rollback | divergent | no_checkpoint | bad_signature | untrusted_key
    std::string detail;
    std::int64_t witnessedTreeSize{0};
    std::int64_t liveTreeSize{0};
};

class WitnessCoordinator {
public:
    // pinnedKeys: witnessId -> public key the verifier TRUSTS (configuration,
    // not database). A checkpoint whose key differs is reported untrusted.
    WitnessCoordinator(Store& store, std::vector<std::unique_ptr<CheckpointWitness>> witnesses, std::size_t quorum);

    // Builds a checkpoint over the current chain head and obtains a quorum
    // of cosignatures. Stores every cosigned checkpoint locally as well.
    std::vector<Checkpoint> checkpointNow(std::int64_t nowMs);

    std::vector<WitnessComparison> compareAll() const;
    const std::vector<std::unique_ptr<CheckpointWitness>>& witnesses() const noexcept { return m_witnesses; }
    std::size_t quorum() const noexcept { return m_quorum; }
    std::optional<std::string> pinnedKey(const std::string& witnessId) const;

private:
    Store& m_store;
    std::vector<std::unique_ptr<CheckpointWitness>> m_witnesses;
    std::size_t m_quorum;
};

} // namespace tlx

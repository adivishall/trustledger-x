// TrustLedger X — services/Witness.cpp
#include "tlx/services/Witness.h"

#include "tlx/core/Errors.h"
#include "tlx/core/SecureFiles.h"
#include "tlx/crypto/Merkle.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"
#include "util/Json.h"

#include <filesystem>
#include <fstream>

namespace tlx {

namespace fs = std::filesystem;
using tetl::json::Value;

namespace {
Value checkpointJson(const Checkpoint& c) {
    Value o = Value::object();
    o.set("treeSize", Value(c.treeSize));
    o.set("headHash", Value(c.headHash));
    o.set("merkleRoot", Value(c.merkleRoot));
    o.set("createdAtMs", Value(c.createdAtMs));
    o.set("previousCheckpointHash", Value(c.previousCheckpointHash));
    o.set("witnessId", Value(c.witnessId));
    o.set("witnessPublicKey", Value(c.witnessPublicKey));
    o.set("signature", Value(c.signature));
    o.set("checkpointHash", Value(c.checkpointHash));
    return o;
}

Checkpoint checkpointFrom(const Value& v) {
    Checkpoint c;
    c.treeSize = v.find("treeSize") ? v.find("treeSize")->asInt() : 0;
    c.headHash = v.getOptionalString("headHash");
    c.merkleRoot = v.getOptionalString("merkleRoot");
    c.createdAtMs = v.find("createdAtMs") ? v.find("createdAtMs")->asInt() : 0;
    c.previousCheckpointHash = v.getOptionalString("previousCheckpointHash");
    c.witnessId = v.getOptionalString("witnessId");
    c.witnessPublicKey = v.getOptionalString("witnessPublicKey");
    c.signature = v.getOptionalString("signature");
    c.checkpointHash = v.getOptionalString("checkpointHash");
    return c;
}
} // namespace

// ===========================================================================
// DirectoryWitness
// ===========================================================================
DirectoryWitness::DirectoryWitness(std::string witnessId, std::string directory, bool allowCreate)
    : m_id(std::move(witnessId)), m_dir(std::move(directory)) {
    const std::string keyPath = m_dir + "/witness.key";
    if (allowCreate) {
        securefs::createPrivateDirectories(m_dir);
    } else if (!fs::is_directory(m_dir)) {
        throw StorageException("Required witness state missing: directory of '" + m_id + "' (" + m_dir +
                               ") does not exist; TLX_REQUIRE_EXISTING_KEYS=1 forbids creating it.");
    }
    if (fs::exists(keyPath)) {
        m_key = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::loadFromFile(keyPath));
    } else if (!allowCreate) {
        throw StorageException("Required witness key missing: " + keyPath +
                               " (TLX_REQUIRE_EXISTING_KEYS=1 forbids generating a replacement).");
    } else {
        m_key = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::generate());
        m_key->saveToFile(keyPath);   // exclusive create, 0600
    }
    m_publicKey = m_key->publicKeyHex();
    // witness.pub is derived from witness.key. It is (re)written only when it is
    // missing or stale; in fail-closed mode a stale copy is reported instead.
    const std::string pubPath = m_dir + "/witness.pub";
    if (!fs::exists(pubPath)) {
        securefs::writeNewPrivateFile(pubPath, m_publicKey + "\n");
    } else if (securefs::readFirstLine(pubPath) != m_publicKey) {
        if (!allowCreate) {
            throw IntegrityException("witness.pub of '" + m_id + "' does not match witness.key; refusing to start.");
        }
        securefs::replacePrivateFileAtomic(pubPath, m_publicKey + "\n");
    }
}

std::string DirectoryWitness::logPath() const { return m_dir + "/witness-log.jsonl"; }

std::vector<Checkpoint> DirectoryWitness::history() const {
    std::vector<Checkpoint> out;
    std::ifstream in(logPath());
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        try {
            out.push_back(checkpointFrom(tetl::json::parse(line)));
        } catch (const std::exception&) {
            throw IntegrityException("Witness log of '" + m_id + "' is corrupted.");
        }
    }
    return out;
}

std::optional<Checkpoint> DirectoryWitness::latest() const {
    auto h = history();
    if (h.empty()) return std::nullopt;
    return h.back();
}

void DirectoryWitness::append(const Checkpoint& cp) const {
    // O_APPEND + fsync; created 0600 on first checkpoint.
    securefs::appendPrivateFile(logPath(), checkpointJson(cp).serialize() + "\n");
}

Checkpoint DirectoryWitness::cosign(const CheckpointRequest& req) {
    if (req.treeSize <= 0 || req.headHash.size() != 64 || req.merkleRoot.size() != 64) {
        throw ValidationException("Malformed checkpoint request.");
    }
    const auto last = latest();
    if (last) {
        if (req.treeSize < last->treeSize) {
            throw IntegrityException("Witness " + m_id + " refuses: tree size " + std::to_string(req.treeSize) +
                                     " is smaller than the witnessed size " + std::to_string(last->treeSize) +
                                     " (rollback).");
        }
        if (req.treeSize == last->treeSize) {
            if (req.merkleRoot != last->merkleRoot) {
                throw IntegrityException("Witness " + m_id + " refuses: different root for an already witnessed size (fork).");
            }
            return *last;   // idempotent re-request
        }
        if (!crypto::MerkleTree::verifyConsistency(static_cast<std::size_t>(last->treeSize),
                                                   static_cast<std::size_t>(req.treeSize), last->merkleRoot,
                                                   req.merkleRoot, req.consistencyProof)) {
            throw IntegrityException("Witness " + m_id +
                                     " refuses: consistency proof failed — the new history does not extend the "
                                     "witnessed history (rewrite or replacement).");
        }
    }
    Checkpoint cp;
    cp.treeSize = req.treeSize;
    cp.headHash = req.headHash;
    cp.merkleRoot = req.merkleRoot;
    cp.createdAtMs = req.createdAtMs;
    cp.previousCheckpointHash = last ? last->checkpointHash : std::string(64, '0');
    cp.witnessId = m_id;
    cp.witnessPublicKey = m_publicKey;
    cp.signature = m_key->signHex(cp.signingMessage());
    cp.checkpointHash = cp.computeCheckpointHash();
    append(cp);
    return cp;
}

// ===========================================================================
// WitnessCoordinator
// ===========================================================================
WitnessCoordinator::WitnessCoordinator(Store& store, std::vector<std::unique_ptr<CheckpointWitness>> witnesses,
                                       std::size_t quorum)
    : m_store(store), m_witnesses(std::move(witnesses)), m_quorum(quorum) {
    if (m_quorum == 0 || m_quorum > m_witnesses.size()) {
        throw ValidationException("Witness quorum must be between 1 and the number of witnesses.");
    }
}

std::optional<std::string> WitnessCoordinator::pinnedKey(const std::string& witnessId) const {
    for (const auto& w : m_witnesses) {
        if (w->id() == witnessId) return w->publicKeyHex();
    }
    return std::nullopt;
}

std::vector<Checkpoint> WitnessCoordinator::checkpointNow(std::int64_t nowMs) {
    ChainRepository chain(m_store);
    CheckpointRepository local(m_store);
    const auto head = chain.head();
    if (!head) throw ValidationException("The ledger chain is empty; nothing to checkpoint.");
    const auto hashes = chain.hashesUpTo(head->seq);
    const crypto::MerkleTree tree(hashes);

    std::vector<Checkpoint> signedCps;
    std::vector<std::string> refusals;
    for (const auto& w : m_witnesses) {
        CheckpointRequest req;
        req.treeSize = head->seq;
        req.headHash = head->hash;
        req.merkleRoot = tree.rootHex();
        req.createdAtMs = nowMs;
        if (const auto last = w->latest(); last && last->treeSize < head->seq) {
            req.consistencyProof = tree.consistencyProof(static_cast<std::size_t>(last->treeSize),
                                                         static_cast<std::size_t>(head->seq));
        }
        try {
            Checkpoint cp = w->cosign(req);
            if (!cp.signatureValid() || cp.witnessPublicKey != w->publicKeyHex()) {
                refusals.push_back(w->id() + ": returned an invalid signature");
                continue;
            }
            if (!local.contains(cp.checkpointHash)) local.insert(cp);   // idempotent re-request
            signedCps.push_back(cp);
        } catch (const TlxException& e) {
            refusals.push_back(w->id() + ": " + e.what());
        }
    }
    if (signedCps.size() < m_quorum) {
        std::string msg = "Checkpoint quorum not reached (" + std::to_string(signedCps.size()) + "/" +
                          std::to_string(m_quorum) + ").";
        for (const auto& r : refusals) msg += " " + r;
        throw IntegrityException(msg);
    }
    return signedCps;
}

std::vector<WitnessComparison> WitnessCoordinator::compareAll() const {
    ChainRepository chain(m_store);
    const auto head = chain.head();
    const std::int64_t liveSize = head ? head->seq : 0;
    std::vector<WitnessComparison> out;
    for (const auto& w : m_witnesses) {
        WitnessComparison c;
        c.witnessId = w->id();
        c.liveTreeSize = liveSize;
        std::optional<Checkpoint> cp;
        try {
            cp = w->latest();
        } catch (const TlxException& e) {
            c.status = "witness_unavailable";
            c.detail = e.what();
            out.push_back(c);
            continue;
        }
        if (!cp) {
            c.status = "no_checkpoint";
            c.detail = "Witness has not signed any checkpoint yet; rollback detection is not anchored.";
            out.push_back(c);
            continue;
        }
        c.witnessedTreeSize = cp->treeSize;
        if (cp->witnessPublicKey != w->publicKeyHex()) {
            c.status = "untrusted_key";
            c.detail = "Witness log entry is signed by an unexpected key.";
        } else if (!cp->signatureValid()) {
            c.status = "bad_signature";
            c.detail = "Witness checkpoint signature is invalid.";
        } else if (liveSize < cp->treeSize) {
            c.status = "rollback";
            c.detail = "The live ledger has " + std::to_string(liveSize) + " events but witness " + w->id() +
                       " signed a checkpoint over " + std::to_string(cp->treeSize) +
                       " — the database was truncated or replaced with an older snapshot.";
        } else {
            const auto hashes = chain.hashesUpTo(cp->treeSize);
            const crypto::MerkleTree tree(hashes);
            const std::string liveRoot = static_cast<std::int64_t>(hashes.size()) == cp->treeSize
                                             ? tree.rootHex()
                                             : std::string("incomplete");
            if (liveRoot != cp->merkleRoot) {
                c.status = "divergent";
                c.detail = "The first " + std::to_string(cp->treeSize) +
                           " events no longer hash to the root signed by witness " + w->id() +
                           " — history was rewritten (expected root " + cp->merkleRoot.substr(0, 16) +
                           "…, live " + liveRoot.substr(0, 16) + "…).";
            } else {
                c.status = "consistent";
                c.detail = "Live history extends the witnessed checkpoint at size " + std::to_string(cp->treeSize) +
                           (liveSize > cp->treeSize ? " (" + std::to_string(liveSize - cp->treeSize) +
                                                          " newer event(s) not yet witnessed)."
                                                    : ".");
            }
        }
        out.push_back(c);
    }
    return out;
}

} // namespace tlx

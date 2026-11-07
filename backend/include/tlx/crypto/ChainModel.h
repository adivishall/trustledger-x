#pragma once
// ===========================================================================
// TrustLedger X — crypto/ChainModel.h
//
// The pure data model + hash rules of the TrustLedger X event chain and its
// witness-signed checkpoints. Deliberately has NO database dependency so the
// independent auditor tool (tlx-verify) can recompute everything from an
// evidence package without linking SQLite or the server code.
//
// Event hash (seq is INCLUDED, unlike the legacy v1 chain, so reordering is
// caught directly by every record, not only by link checks):
//
//   hash = SHA-256( "TLX-EVT-v1" US seq US eventId US type US subject
//                   US SHA-256(payload) US createdAtMs US prevHash )
//
// Checkpoint signing message (Ed25519 by the WITNESS key, which is NOT held
// by the database host — see docs/SECURITY_ARCHITECTURE.md):
//
//   "TLX-CHECKPOINT-v1|treeSize|headHash|merkleRoot|createdAtMs|prevCheckpointHash|witnessId"
// ===========================================================================

#include <cstdint>
#include <string>

namespace tlx {

struct ChainEvent {
    std::int64_t seq{0};
    std::string eventId;
    std::string type;        // e.g. "txn.completed"
    std::string subjectId;   // e.g. transaction id
    std::string payload;     // canonical JSON (no PII)
    std::string payloadHash; // SHA-256(payload)
    std::string prevHash;
    std::string hash;
    std::int64_t createdAtMs{0};

    static std::string genesisHash() { return std::string(64, '0'); }
    static std::string computePayloadHash(const std::string& payload);
    static std::string computeHash(const ChainEvent& e);   // uses e.payloadHash
};

struct Checkpoint {
    std::int64_t id{0};
    std::int64_t treeSize{0};            // == seq of the last covered event
    std::string headHash;                // hash of event #treeSize
    std::string merkleRoot;              // RFC 9162 root over event hashes 1..treeSize
    std::int64_t createdAtMs{0};
    std::string previousCheckpointHash;  // chains checkpoints together
    std::string witnessId;
    std::string witnessPublicKey;
    std::string signature;
    std::string checkpointHash;          // SHA-256(message | signature)

    std::string signingMessage() const;
    std::string computeCheckpointHash() const;
    bool signatureValid() const noexcept;
};

} // namespace tlx

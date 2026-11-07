#pragma once
// ===========================================================================
// TETL — services/IntegrityService.h
//
//hash-chain walker + analyzer + trusted checkpoint manager.
//
// Walk semantics (Improvement 1):
//   seq N:  previousHash(N) must equal hash(N-1) (gen..\0 for N=1),
//           storedHash(N) must equal calculateRecordHash(rec(N)).
// Failures -> typed IntegrityFinding rows; the chain walk CONTINUES after a
// break (we trust seq ordering to re-synchronize, and every later record is
// checked as far as possible).
//
// Checkpoints: a "trusted" state (lastSeq, lastHash, digest of the log
// prefix) lives in TWO places:
//   1. the DB (copy)   2. data/checkpoint.trusted, an HMAC-protected file
// whose signature needs TETL_CHECKPOINT_HMAC_KEY. Verification FAILS with a
// checkpoint_mismatch finding when the chain disagrees with the trusted
// file: missing/truncated/rolled-back records relative to the checkpoint or
// a different hash at the same seq.
// Checkpoints are only written via the explicit CLI command — never auto.
// ===========================================================================

#include <cstdint>
#include <string>

#include "repositories/AuditRepository.h"

namespace tetl {

class Database;
class TransactionRepository;
class HashManager;
class EncryptionManager;

struct TrustedCheckpointFile {
    TrustedCheckpoint state;
    std::string hmacHex;    // "" when no HMAC key configured -> weaker file, documented
    bool hasHmac{false};
};

class IntegrityService {
public:
    IntegrityService(Database& db, TransactionRepository& txns,
                     const HashManager& hasher, const EncryptionManager& crypto,
                     const std::string& dataDir);

    // Walks the whole chain, records the report + findings + alerts + audit
    // events. Thread-safe on its own locks? Each run is serialized by a
    // service-level mutex upstream (HTTP layer calls it sequentially).
    IntegrityReport runVerification(const std::string& requestedBy);

    std::optional<IntegrityReport> latestReport() const;
    std::vector<IntegrityReport> reportSummaries(std::int64_t limit) const;
    std::optional<IntegrityReport> reportById(std::int64_t id) const;

    // ------- checkpoint file ------------------------------------------------
    // Writes BOTH the DB copy and data/checkpoint.trusted (HMAC-signed when a
    // key is available). Called ONLY by the CLI `checkpoint create`.
    void createCheckpoint(const std::string& byActor);

    // Loads and re-validates the trusted file against itself (bad file =>
    // std::runtime_error with explanation).
    TrustedCheckpointFile loadTrustedCheckpoint() const; // optional->missing file => optional?
    bool trustedCheckpointExists() const noexcept;

    // Compare chain state to the trusted checkpoint file (not the DB copy!).
    struct CheckpointComparison {
        std::string status;          // no_checkpoint | ok | truncated | mismatch
        std::string detailHuman;
        std::int64_t checkpointLastSeq{0};
        std::string  checkpointLastHash;
    };
    CheckpointComparison compareCheckpoint() const;

private:
    Database* m_db;
    TransactionRepository* m_txns;
    const HashManager* m_hasher;
    const EncryptionManager* m_crypto;
    std::string m_dataDir;
};

} // namespace tetl

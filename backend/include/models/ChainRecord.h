#pragma once

#include <cstdint>
// ===========================================================================
// TETL — models/ChainRecord.h
//
// The physical record stored in SQLite. Sensitive fields (customer name +
// description) live in ONE AES-256-GCM envelope so a record is a single
// ciphertext object; the envelope is exactly the encrypted bytes of
// "<name> \x1E ... \x1F <description>" (name and description separated by the
// ASCII unit separator 0x1F, which input validation forbids in user text —
// so the split back is unambiguous).
//
// Integrity decision (documented in docs/ARCHITECTURE.md): the hash chain is
// computed over the ENCRYPTED envelope + non-sensitive metadata. Therefore
//   (a) verification never needs to decrypt (no plaintext exposure during
//       integrity runs), and
//   (b) any at-rest tampering with ciphertext, nonce, tag, amount, id or
//       timestamp breaks the chain.
// The downside — an attacker who rewrites both ciphertext and every chained
// hash is only caught by the trusted checkpoint — is described in
// docs/SECURITY.md.
// ===========================================================================

#include "models/Transaction.h"
#include "services/EncryptionManager.h"

namespace tetl {

class HashManager;

struct ChainRecord {
    std::int64_t seq{0};                 // DB rowid / chain position
    std::string  txnId;                  // user-unique transaction id
    TransactionType type{TransactionType::Credit};
    Money        amount{};
    std::string  encNonce;               // 12 raw bytes
    std::string  encTag;                 // 16 raw bytes
    std::string  encData;                // ciphertext (same length as plaintext)
    std::string  previousHash;           // 64 hex chars
    std::string  hash;                   // 64 hex chars (stored)
    std::string  createdAtIso;           // UTC
    RecordStatus status{RecordStatus::Committed};
    bool         isSample{false};        // seeded by the explicit demo-seeder
    std::string  legacySource;           // original legacy type when migrated, "" otherwise

    bool operator==(const ChainRecord& other) const noexcept;
};

// Single GCM envelope over "name \x1F description".
struct EncryptedFieldsEnvelope {
    std::string nonce;   // 12 bytes
    std::string tag;     // 16 bytes
    std::string data;    // ciphertext bytes
};

EncryptedFieldsEnvelope encryptFields(const std::string& name,
                                      const std::string& description,
                                      const EncryptionManager& crypto);

// Throws std::runtime_error on authentication failure / malformed envelope.
void decryptFields(const EncryptedFieldsEnvelope& env,
                   const EncryptionManager& crypto,
                   std::string& nameOut,
                   std::string& descriptionOut);

// Deterministic byte-serialization committed to the chain (stored form):
//   "TETL-REC-v1" \x1F seq \x1F txnId \x1F type \x1F amount \x1F
//   b64(nonce) \x1F b64(tag) \x1F b64(data) \x1F createdAt
std::string canonicalStoredString(const ChainRecord& rec);

// Chain input: canonical stored string + previous hash unit separator.
std::string chainHashInput(const ChainRecord& rec);

// Recompute the hash a record *should* carry given its stored contents and
// its stored previousHash. Used by the verifier.
std::string calculateRecordHash(const ChainRecord& rec, const HashManager& hasher);

// b64 helpers (standard alphabet, padding).
std::string base64Encode(const std::string& raw);
std::string base64Decode(const std::string& b64); // throws std::invalid_argument

} // namespace tetl

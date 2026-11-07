#pragma once
// ===========================================================================
// TETL — services/EncryptionManager.h
//
// AES-256-GCM authenticated encryption (OpenSSL EVP).
//
// Design decisions:
//  * Confidentiality of sensitive columns (customer name, description) at
//    rest; the GCM authentication tag also detects any modification of the
//    ciphertext when it is decrypted.
//  * A fresh 12-byte nonce is generated per encryption from RAND_bytes.
//    With random 96-bit nonces the birthday bound stays far beyond the
//    record counts a college project will reach (~2^16 safe, documented).
//  * The key is NEVER in source code: it is loaded from hex env var
//    TETL_ENCRYPTION_KEY (or from a key file whose path is given via
//    TETL_ENCRYPTION_KEY_FILE). If missing, construction throws — the
//    server refuses to start rather than storing plaintext.
//  * The hash chain covers the ciphertext + nonce + tag, so integrity can
//    be verified without decrypting anything (decryption happens only for
//    display of records, as authorized reads).
// ===========================================================================

#include <string>

namespace tetl {

struct Ciphertext {
    std::string nonce;   // raw 12 bytes
    std::string tag;     // raw 16 bytes GCM tag
    std::string data;    // raw ciphertext (same length as plaintext)
};

class EncryptionManager {
public:
    // `keyHex` must decode to exactly 32 bytes. Ownership of the material
    // stays with the caller; the manager keeps a copy in memory only.
    explicit EncryptionManager(const std::string& keyHex);

    // Loads TETL_ENCRYPTION_KEY or TETL_ENCRYPTION_KEY_FILE; throws
    // std::runtime_error with actionable text when neither is usable.
    static EncryptionManager fromEnvironment();

    // Throws std::runtime_error on OpenSSL failure.
    Ciphertext encrypt(const std::string& plaintext) const;

    // Throws std::runtime_error("authentication failed...") when the tag
    // does not verify (tampering or wrong key), and on malformed input.
    // Never returns partial data on failure.
    std::string decrypt(const Ciphertext& c) const;

    // Human-readable demonstration helper used by tools: safe hex form of
    // the ciphertext for console display (never the key).
    static std::string describe(const Ciphertext& c);

private:
    std::string m_key; // 32 raw bytes
};

} // namespace tetl

#pragma once
// ===========================================================================
// TrustLedger X — crypto/Crypto.h
//
// Thin, RAII-safe wrappers over OpenSSL 3 primitives used by the platform:
//
//   sha256Raw / sha256Hex    — SHA-256 (hash chains, digests, manifests)
//   hmacSha256Hex            — HMAC-SHA-256 (session token hashing)
//   Ed25519KeyPair           — digital signatures for approvals, devices,
//                              checkpoint witnesses and evidence packages
//   Ed25519 verify (static)  — verification with ONLY a public key, so the
//                              independent auditor tool needs no secrets
//   PasswordHasher           — PBKDF2-HMAC-SHA-256 with per-user salt
//   SecretBox                — AES-256-GCM wrap of a private key under a
//                              password-derived key (reuses the original
//                              project's EncryptionManager)
//
// Memory/ownership: EVP_PKEY is held in std::unique_ptr with a custom
// deleter, so no OpenSSL object can leak on an exception path. Secret bytes
// live in SecureBytes, which wipes its buffer on destruction.
// ===========================================================================

#include <cstdint>
#include <memory>
#include <string>

struct evp_pkey_st;   // OpenSSL's EVP_PKEY, forward-declared to keep headers light

namespace tlx::crypto {

std::string sha256Raw(const std::string& data);
std::string sha256Hex(const std::string& data);
std::string hmacSha256Hex(const std::string& key, const std::string& data);
bool constantTimeEquals(const std::string& a, const std::string& b) noexcept;

// Owns secret bytes and zeroes them on destruction (RAII). Move-only.
class SecureBytes {
public:
    SecureBytes() = default;
    explicit SecureBytes(std::string bytes) : m_bytes(std::move(bytes)) {}
    ~SecureBytes() { wipe(); }
    SecureBytes(const SecureBytes&) = delete;
    SecureBytes& operator=(const SecureBytes&) = delete;
    SecureBytes(SecureBytes&& o) noexcept : m_bytes(std::move(o.m_bytes)) { o.wipe(); }
    SecureBytes& operator=(SecureBytes&& o) noexcept {
        if (this != &o) { wipe(); m_bytes = std::move(o.m_bytes); o.wipe(); }
        return *this;
    }
    const std::string& bytes() const noexcept { return m_bytes; }
    bool empty() const noexcept { return m_bytes.empty(); }

private:
    void wipe() noexcept;
    std::string m_bytes;
};

class Ed25519KeyPair {
public:
    static Ed25519KeyPair generate();
    // 32-byte raw private seed (hex) -> key pair.
    static Ed25519KeyPair fromPrivateHex(const std::string& privateHex);
    static Ed25519KeyPair fromSeed(const SecureBytes& seed);          // 32 raw bytes
    static Ed25519KeyPair loadFromFile(const std::string& path);   // file holds hex seed
    void saveToFile(const std::string& path) const;                // mode 0600

    ~Ed25519KeyPair();
    Ed25519KeyPair(Ed25519KeyPair&&) noexcept;
    Ed25519KeyPair& operator=(Ed25519KeyPair&&) noexcept;
    Ed25519KeyPair(const Ed25519KeyPair&) = delete;               // never copy secrets
    Ed25519KeyPair& operator=(const Ed25519KeyPair&) = delete;

    std::string publicKeyHex() const;          // 64 hex chars
    SecureBytes privateSeed() const;           // 32 raw bytes
    std::string keyId() const;                 // first 16 hex of SHA-256(pub)
    std::string signHex(const std::string& message) const;   // 128 hex chars

    // Verification needs only public data — used by tlx-verify.
    static bool verifyHex(const std::string& publicKeyHex, const std::string& message,
                          const std::string& signatureHex) noexcept;
    static std::string keyIdFor(const std::string& publicKeyHex);

private:
    struct PkeyDeleter { void operator()(evp_pkey_st* p) const noexcept; };
    explicit Ed25519KeyPair(std::unique_ptr<evp_pkey_st, PkeyDeleter> key) : m_key(std::move(key)) {}
    std::unique_ptr<evp_pkey_st, PkeyDeleter> m_key;
};

class PasswordHasher {
public:
    static constexpr int kIterations = 120'000;   // OWASP-style PBKDF2-SHA256 work factor (demo-tuned)
    // Returns "pbkdf2-sha256$iter$saltHex$hashHex".
    static std::string hash(const std::string& password);
    static bool verify(const std::string& password, const std::string& encoded) noexcept;
    // Derives a 32-byte key for SecretBox (separate salt from the password hash).
    static SecureBytes deriveKey(const std::string& password, const std::string& saltHex, int iterations);
};

// AES-256-GCM sealing of small secrets (e.g. a user's signing seed) under a
// 32-byte key. Output: "nonceHex:tagHex:cipherHex".
class SecretBox {
public:
    static std::string seal(const SecureBytes& key, const std::string& plaintext);
    static SecureBytes open(const SecureBytes& key, const std::string& sealed);   // throws CryptographicException
};

} // namespace tlx::crypto

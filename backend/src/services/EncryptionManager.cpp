// TETL — services/EncryptionManager.cpp
#include "services/EncryptionManager.h"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstdlib>
#include <fstream>
#include <stdexcept>

#include "util/Hex.h"

namespace tetl {

namespace {

constexpr int kKeyLen = 32;   // AES-256
constexpr int kNonceLen = 12; // GCM standard IV size
constexpr int kTagLen = 16;

class AeadGuard {
public:
    AeadGuard() : m_ctx(EVP_CIPHER_CTX_new()) {
        if (!m_ctx) throw std::runtime_error("OpenSSL: unable to allocate cipher context");
    }
    ~AeadGuard() { if (m_ctx) EVP_CIPHER_CTX_free(m_ctx); }
    AeadGuard(const AeadGuard&) = delete;
    AeadGuard& operator=(const AeadGuard&) = delete;
    EVP_CIPHER_CTX* get() const { return m_ctx; }
private:
    EVP_CIPHER_CTX* m_ctx;
};

std::string loadKeyHexFromEnv() {
    const char* direct = std::getenv("TETL_ENCRYPTION_KEY");
    if (direct && *direct) {
        return std::string(direct);
    }
    const char* keyFile = std::getenv("TETL_ENCRYPTION_KEY_FILE");
    if (keyFile && *keyFile) {
        std::ifstream in(keyFile);
        if (!in) {
            throw std::runtime_error(
                "TETL_ENCRYPTION_KEY_FILE points to an unreadable file. "
                "Fix the path or regenerate keys with scripts/generate_keys.sh.");
        }
        std::string line;
        std::getline(in, line);
        return line;
    }
    throw std::runtime_error(
        "No encryption key configured. Set TETL_ENCRYPTION_KEY to a 64-character "
        "hex value (32 bytes) — see README 'Key setup'. Refusing to start with "
        "plaintext storage.");
}

} // namespace

EncryptionManager::EncryptionManager(const std::string& keyHex) {
    try {
        m_key = fromHex(keyHex);
    } catch (const std::exception&) {
        throw std::runtime_error("Encryption key is not valid hex.");
    }
    if (m_key.size() != kKeyLen) {
        throw std::runtime_error(
            "Encryption key must decode to exactly 32 bytes (64 hex characters).");
    }
}

EncryptionManager EncryptionManager::fromEnvironment() {
    return EncryptionManager(loadKeyHexFromEnv());
}

Ciphertext EncryptionManager::encrypt(const std::string& plaintext) const {
    Ciphertext out;
    out.nonce.resize(kNonceLen);
    if (RAND_bytes(reinterpret_cast<unsigned char*>(out.nonce.data()), kNonceLen) != 1) {
        throw std::runtime_error("OpenSSL: RAND_bytes failed (nonce generation)");
    }

    AeadGuard ctx;
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) {
        throw std::runtime_error("OpenSSL: EncryptInit(aes-256-gcm) failed");
    }
    // Empty IV/asi flags: set IV length first, then key and IV.
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, kNonceLen, nullptr) != 1) {
        throw std::runtime_error("OpenSSL: setting GCM IV length failed");
    }
    if (EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr,
                           reinterpret_cast<const unsigned char*>(m_key.data()),
                           reinterpret_cast<const unsigned char*>(out.nonce.data())) != 1) {
        throw std::runtime_error("OpenSSL: EncryptInit key/iv failed");
    }

    out.data.resize(plaintext.size());
    int len = 0;
    if (EVP_EncryptUpdate(ctx.get(),
                          reinterpret_cast<unsigned char*>(out.data.data()), &len,
                          reinterpret_cast<const unsigned char*>(plaintext.data()),
                          static_cast<int>(plaintext.size())) != 1) {
        throw std::runtime_error("OpenSSL: EncryptUpdate failed");
    }
    if (static_cast<std::size_t>(len) != plaintext.size()) {
        throw std::runtime_error("OpenSSL: unexpected ciphertext length");
    }

    int finalLen = 0;
    if (EVP_EncryptFinal_ex(ctx.get(),
                            reinterpret_cast<unsigned char*>(out.data.data()) + len,
                            &finalLen) != 1 || finalLen != 0) {
        throw std::runtime_error("OpenSSL: EncryptFinal failed (GCM encrypt supports only 0 padding bytes)");
    }

    out.tag.resize(kTagLen);
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, kTagLen, out.tag.data()) != 1) {
        throw std::runtime_error("OpenSSL: reading GCM tag failed");
    }
    return out;
}

std::string EncryptionManager::decrypt(const Ciphertext& c) const {
    if (c.nonce.size() != static_cast<std::size_t>(kNonceLen)) {
        throw std::runtime_error("authentication failed: malformed nonce");
    }
    if (c.tag.size() != static_cast<std::size_t>(kTagLen)) {
        throw std::runtime_error("authentication failed: malformed GCM tag");
    }

    AeadGuard ctx;
    if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) {
        throw std::runtime_error("OpenSSL: DecryptInit failed");
    }
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, kNonceLen, nullptr) != 1) {
        throw std::runtime_error("OpenSSL: setting GCM IV length failed");
    }
    if (EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr,
                           reinterpret_cast<const unsigned char*>(m_key.data()),
                           reinterpret_cast<const unsigned char*>(c.nonce.data())) != 1) {
        throw std::runtime_error("OpenSSL: DecryptInit key/iv failed");
    }

    std::string plaintext(c.data.size(), '\0');
    int len = 0;
    if (!c.data.empty()) {
        if (EVP_DecryptUpdate(ctx.get(),
                              reinterpret_cast<unsigned char*>(plaintext.data()), &len,
                              reinterpret_cast<const unsigned char*>(c.data.data()),
                              static_cast<int>(c.data.size())) != 1) {
            throw std::runtime_error("authentication failed: decryption failed");
        }
    }

    // Tag must be verified BEFORE trusting any output byte.
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, kTagLen, const_cast<char*>(c.tag.data())) != 1) {
        throw std::runtime_error("OpenSSL: setting GCM tag failed");
    }
    int finalLen = 0;
    if (EVP_DecryptFinal_ex(ctx.get(),
                            reinterpret_cast<unsigned char*>(plaintext.data()) + len,
                            &finalLen) != 1) {
        throw std::runtime_error("authentication failed: ciphertext or tag modified, or wrong key");
    }
    plaintext.resize(static_cast<std::size_t>(len) + finalLen);
    return plaintext;
}

std::string EncryptionManager::describe(const Ciphertext& c) {
    return "nonce=" + toHex(c.nonce) + " tag=" + toHex(c.tag) +
           " data=" + toHex(c.data);
}

} // namespace tetl

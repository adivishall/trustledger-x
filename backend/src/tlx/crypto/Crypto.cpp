// TrustLedger X — crypto/Crypto.cpp
#include "tlx/crypto/Crypto.h"

#include "services/EncryptionManager.h"
#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/core/SecureFiles.h"
#include "util/Hex.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace tlx::crypto {

std::string sha256Raw(const std::string& data) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (EVP_Digest(data.data(), data.size(), md, &len, EVP_sha256(), nullptr) != 1) {
        throw CryptographicException("SHA-256 digest failed.");
    }
    return std::string(reinterpret_cast<const char*>(md), len);
}

std::string sha256Hex(const std::string& data) { return tetl::toHex(sha256Raw(data)); }

std::string hmacSha256Hex(const std::string& key, const std::string& data) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char*>(data.data()), data.size(), md, &len)) {
        throw CryptographicException("HMAC-SHA-256 failed.");
    }
    return tetl::toHex(md, len);
}

bool constantTimeEquals(const std::string& a, const std::string& b) noexcept {
    if (a.size() != b.size()) return false;
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

void SecureBytes::wipe() noexcept {
    if (!m_bytes.empty()) OPENSSL_cleanse(m_bytes.data(), m_bytes.size());
    m_bytes.clear();
}

// ---------------------------------------------------------------------------
// Ed25519
// ---------------------------------------------------------------------------
void Ed25519KeyPair::PkeyDeleter::operator()(evp_pkey_st* p) const noexcept { EVP_PKEY_free(p); }

Ed25519KeyPair::~Ed25519KeyPair() = default;
Ed25519KeyPair::Ed25519KeyPair(Ed25519KeyPair&&) noexcept = default;
Ed25519KeyPair& Ed25519KeyPair::operator=(Ed25519KeyPair&&) noexcept = default;

Ed25519KeyPair Ed25519KeyPair::generate() {
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(
        EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr), &EVP_PKEY_CTX_free);
    EVP_PKEY* raw = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) != 1 || EVP_PKEY_keygen(ctx.get(), &raw) != 1) {
        throw CryptographicException("Ed25519 key generation failed.");
    }
    return Ed25519KeyPair(std::unique_ptr<evp_pkey_st, PkeyDeleter>(raw));
}

Ed25519KeyPair Ed25519KeyPair::fromSeed(const SecureBytes& seed) {
    if (seed.bytes().size() != 32) throw CryptographicException("Ed25519 private key must be 32 bytes.");
    EVP_PKEY* raw = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(seed.bytes().data()), 32);
    if (!raw) throw CryptographicException("Invalid Ed25519 private key.");
    return Ed25519KeyPair(std::unique_ptr<evp_pkey_st, PkeyDeleter>(raw));
}

Ed25519KeyPair Ed25519KeyPair::fromPrivateHex(const std::string& privateHex) {
    std::string seed;
    try {
        seed = tetl::fromHex(privateHex);
    } catch (const std::exception&) {
        throw CryptographicException("Private key is not valid hex.");
    }
    const SecureBytes guard(std::move(seed));   // wiped when this scope ends
    return fromSeed(guard);
}

Ed25519KeyPair Ed25519KeyPair::loadFromFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw CryptographicException("Cannot read key file: " + path);
    std::string hex;
    std::getline(in, hex);
    while (!hex.empty() && (hex.back() == '\n' || hex.back() == '\r' || hex.back() == ' ')) hex.pop_back();
    if (!securefs::isHex64(hex)) {
        OPENSSL_cleanse(hex.data(), hex.size());
        throw CryptographicException("Key file " + path + " is malformed (expected 64 hex characters).");
    }
    Ed25519KeyPair kp = fromPrivateHex(hex);
    OPENSSL_cleanse(hex.data(), hex.size());
    return kp;
}

void Ed25519KeyPair::saveToFile(const std::string& path) const {
    // Exclusive create with mode 0600 from the first byte: an existing key
    // file is never overwritten (StorageException instead).
    const SecureBytes seed = privateSeed();
    std::string hex = tetl::toHex(seed.bytes()) + "\n";
    try {
        securefs::writeNewPrivateFile(path, hex);
    } catch (...) {
        OPENSSL_cleanse(hex.data(), hex.size());
        throw;
    }
    OPENSSL_cleanse(hex.data(), hex.size());
}

std::string Ed25519KeyPair::publicKeyHex() const {
    unsigned char pub[32];
    std::size_t len = sizeof(pub);
    if (EVP_PKEY_get_raw_public_key(m_key.get(), pub, &len) != 1 || len != 32) {
        throw CryptographicException("Unable to export Ed25519 public key.");
    }
    return tetl::toHex(pub, len);
}

SecureBytes Ed25519KeyPair::privateSeed() const {
    std::string seed(32, '\0');
    std::size_t len = seed.size();
    if (EVP_PKEY_get_raw_private_key(m_key.get(), reinterpret_cast<unsigned char*>(seed.data()), &len) != 1 ||
        len != 32) {
        throw CryptographicException("Unable to export Ed25519 private key.");
    }
    return SecureBytes(std::move(seed));
}

std::string Ed25519KeyPair::keyIdFor(const std::string& publicKeyHex) {
    return sha256Hex(publicKeyHex).substr(0, 16);
}

std::string Ed25519KeyPair::keyId() const { return keyIdFor(publicKeyHex()); }

std::string Ed25519KeyPair::signHex(const std::string& message) const {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    unsigned char sig[64];
    std::size_t sigLen = sizeof(sig);
    if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, m_key.get()) != 1 ||
        EVP_DigestSign(ctx.get(), sig, &sigLen, reinterpret_cast<const unsigned char*>(message.data()),
                       message.size()) != 1) {
        throw CryptographicException("Ed25519 signing failed.");
    }
    return tetl::toHex(sig, sigLen);
}

bool Ed25519KeyPair::verifyHex(const std::string& publicKeyHex, const std::string& message,
                               const std::string& signatureHex) noexcept {
    try {
        const std::string pub = tetl::fromHex(publicKeyHex);
        const std::string sig = tetl::fromHex(signatureHex);
        if (pub.size() != 32 || sig.size() != 64) return false;
        std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
            EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                                        reinterpret_cast<const unsigned char*>(pub.data()), 32),
            &EVP_PKEY_free);
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
        if (!key || !ctx || EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1) {
            return false;
        }
        return EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char*>(sig.data()), sig.size(),
                                reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1;
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// Passwords
// ---------------------------------------------------------------------------
SecureBytes PasswordHasher::deriveKey(const std::string& password, const std::string& saltHex, int iterations) {
    const std::string salt = tetl::fromHex(saltHex);
    std::string out(32, '\0');
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                          reinterpret_cast<const unsigned char*>(salt.data()), static_cast<int>(salt.size()),
                          iterations, EVP_sha256(), 32, reinterpret_cast<unsigned char*>(out.data())) != 1) {
        throw CryptographicException("PBKDF2 key derivation failed.");
    }
    return SecureBytes(std::move(out));
}

std::string PasswordHasher::hash(const std::string& password) {
    if (password.size() < 10) throw ValidationException("Password must be at least 10 characters.");
    const std::string saltHex = randomHex(16);
    const SecureBytes dk = deriveKey(password, saltHex, kIterations);
    std::ostringstream ss;
    ss << "pbkdf2-sha256$" << kIterations << "$" << saltHex << "$" << tetl::toHex(dk.bytes());
    return ss.str();
}

bool PasswordHasher::verify(const std::string& password, const std::string& encoded) noexcept {
    try {
        const std::size_t a = encoded.find('$');
        const std::size_t b = encoded.find('$', a + 1);
        const std::size_t c = encoded.find('$', b + 1);
        if (a == std::string::npos || b == std::string::npos || c == std::string::npos) return false;
        if (encoded.substr(0, a) != "pbkdf2-sha256") return false;
        const int iterations = std::stoi(encoded.substr(a + 1, b - a - 1));
        if (iterations < 10'000 || iterations > 5'000'000) return false;
        const std::string saltHex = encoded.substr(b + 1, c - b - 1);
        const std::string expected = encoded.substr(c + 1);
        const SecureBytes dk = deriveKey(password, saltHex, iterations);
        return constantTimeEquals(tetl::toHex(dk.bytes()), expected);
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// SecretBox (AES-256-GCM via the original EncryptionManager)
// ---------------------------------------------------------------------------
std::string SecretBox::seal(const SecureBytes& key, const std::string& plaintext) {
    const tetl::EncryptionManager em(tetl::toHex(key.bytes()));
    const tetl::Ciphertext c = em.encrypt(plaintext);
    return tetl::toHex(c.nonce) + ":" + tetl::toHex(c.tag) + ":" + tetl::toHex(c.data);
}

SecureBytes SecretBox::open(const SecureBytes& key, const std::string& sealed) {
    const std::size_t a = sealed.find(':');
    const std::size_t b = sealed.find(':', a == std::string::npos ? 0 : a + 1);
    if (a == std::string::npos || b == std::string::npos) throw CryptographicException("Malformed sealed secret.");
    try {
        const tetl::EncryptionManager em(tetl::toHex(key.bytes()));
        tetl::Ciphertext c{tetl::fromHex(sealed.substr(0, a)), tetl::fromHex(sealed.substr(a + 1, b - a - 1)),
                           tetl::fromHex(sealed.substr(b + 1))};
        return SecureBytes(em.decrypt(c));
    } catch (const std::exception&) {
        throw CryptographicException("Unable to unseal secret: wrong password or modified ciphertext.");
    }
}

} // namespace tlx::crypto

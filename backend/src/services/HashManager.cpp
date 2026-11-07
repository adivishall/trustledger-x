// TETL — services/HashManager.cpp
#include "services/HashManager.h"

#include <openssl/evp.h>

#include "util/Hex.h"

#include <array>
#include <stdexcept>

namespace tetl {

namespace {

// RAII wrapper so the EVP context is freed on every path (Improvement 5).
class MdCtxGuard {
public:
    MdCtxGuard() : m_ctx(EVP_MD_CTX_new()) {
        if (!m_ctx) throw std::runtime_error("OpenSSL: unable to allocate digest context");
    }
    ~MdCtxGuard() { if (m_ctx) EVP_MD_CTX_free(m_ctx); }
    MdCtxGuard(const MdCtxGuard&) = delete;
    MdCtxGuard& operator=(const MdCtxGuard&) = delete;
    EVP_MD_CTX* get() const { return m_ctx; }
private:
    EVP_MD_CTX* m_ctx;
};

} // namespace

std::string HashManager::generateHash(const std::string& data) const {
    MdCtxGuard ctx;
    if (EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("OpenSSL: DigestInit failed");
    }
    if (EVP_DigestUpdate(ctx.get(), data.data(), data.size()) != 1) {
        throw std::runtime_error("OpenSSL: DigestUpdate failed");
    }
    std::array<unsigned char, EVP_MAX_MD_SIZE> md{};
    unsigned int mdLen = 0;
    if (EVP_DigestFinal_ex(ctx.get(), md.data(), &mdLen) != 1 || mdLen != 32) {
        throw std::runtime_error("OpenSSL: DigestFinal failed");
    }
    return toHex(md.data(), mdLen);
}

std::string HashManager::genesisHash() noexcept {
    return std::string(64, '0');
}

bool HashManager::isWellFormedHash(const std::string& hash) noexcept {
    if (hash.size() != 64) return false;
    for (char c : hash) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!hex) return false;
    }
    return true;
}

} // namespace tetl

#pragma once
// ===========================================================================
// TrustLedger X — services/AuthService.h
//
// Authentication, sessions and per-user signing keys.
//
// Key handling (documented trade-off, see docs/SECURITY_ARCHITECTURE.md):
//   * Each user owns an Ed25519 key pair. The private seed is stored ONLY
//     sealed with AES-256-GCM under a key derived from the user's password
//     (PBKDF2, separate salt from the password hash). The server cannot sign
//     on a user's behalf while that user is logged out.
//   * At login the seed is unsealed into the in-memory Session (SecureBytes,
//     wiped on logout/expiry) and is never sent to the browser.
//   * Stronger alternative (future work): client-side WebCrypto Ed25519 keys
//     so the server never sees the private key at all.
//
// Bearer tokens: 32 random bytes; only SHA-256(token) is persisted.
// ===========================================================================

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>

#include "tlx/crypto/Crypto.h"
#include "tlx/domain/Security.h"

namespace tlx {

class Store;
class Clock;
class UserRepository;

struct Session {
    std::string tokenHash;
    std::string userId;
    std::int64_t expiresAtMs{0};
    std::unique_ptr<crypto::Ed25519KeyPair> signingKey;   // unlocked at login; may be null after restart
};

struct LoginResult {
    std::string token;
    User user;
    std::int64_t expiresAtMs;
};

class AuthService {
public:
    AuthService(Store& store, const Clock& clock);

    User createUser(const std::string& username, const std::string& displayName, const std::set<Role>& roles,
                    const std::string& password);
    LoginResult login(const std::string& username, const std::string& password);
    void logout(const std::string& token);

    // Resolves a bearer token. Throws AuthenticationException.
    User authenticate(const std::string& token) const;
    // Requires the permission; throws AuthorizationException.
    static void require(const User& user, Permission p);

    // Signs with the session's unlocked key. Throws AuthenticationException
    // when the key is locked (e.g. server restarted: sign in again).
    std::string sign(const std::string& token, const std::string& message, std::string& publicKeyOut) const;

    std::vector<User> users() const;
    void setUserActive(const std::string& userId, bool active);
    std::size_t activeSessions() const;

    static constexpr std::int64_t kSessionTtlMs = 8 * 3'600'000;

private:
    std::string hashToken(const std::string& token) const;

    const Clock& m_clock;
    std::unique_ptr<UserRepository> m_users;
    mutable std::mutex m_sessionsMutex;
    std::map<std::string, Session> m_sessions;   // tokenHash -> session
};

} // namespace tlx

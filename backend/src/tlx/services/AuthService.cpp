// TrustLedger X — services/AuthService.cpp
#include "tlx/services/AuthService.h"

#include "tlx/core/Clock.h"
#include "tlx/core/Errors.h"
#include "tlx/storage/Repositories.h"
#include "tlx/storage/Store.h"

namespace tlx {

AuthService::AuthService(Store& store, const Clock& clock)
    : m_clock(clock), m_users(std::make_unique<UserRepository>(store)) {}

std::string AuthService::hashToken(const std::string& token) const { return crypto::sha256Hex("TLX-SESSION|" + token); }

User AuthService::createUser(const std::string& username, const std::string& displayName, const std::set<Role>& roles,
                             const std::string& password) {
    User user(randomId("USR", 6), username, displayName.empty() ? username : displayName, roles);
    const std::string passwordHash = crypto::PasswordHasher::hash(password);
    const crypto::Ed25519KeyPair key = crypto::Ed25519KeyPair::generate();
    const std::string keySalt = randomHex(16);
    const crypto::SecureBytes wrapKey =
        crypto::PasswordHasher::deriveKey(password, keySalt, crypto::PasswordHasher::kIterations);
    const crypto::SecureBytes seed = key.privateSeed();
    user.setCredentials(passwordHash, key.publicKeyHex(), crypto::SecretBox::seal(wrapKey, seed.bytes()), keySalt);
    m_users->insert(user, m_clock.nowMillis());
    return user;
}

namespace {
// A real PBKDF2 hash of a throw-away password, computed once, so that
// verifying against an unknown user costs the same as against a real one.
const std::string& dummyPasswordHash() {
    static const std::string h = crypto::PasswordHasher::hash("tlx-timing-equaliser-" + randomHex(8));
    return h;
}
} // namespace

LoginCandidate AuthService::findLoginCandidate(const std::string& username) const {
    LoginCandidate c;
    if (!username.empty() && username.size() <= 128) c.user = m_users->findByUsername(username);
    return c;
}

std::optional<VerifiedCredentials> AuthService::verifyCredentials(const LoginCandidate& candidate,
                                                                  const std::string& password) const {
    const auto& user = candidate.user;
    // Same outcome and comparable work for unknown user, disabled user and wrong password.
    if (!user || !user->active()) {
        (void)crypto::PasswordHasher::verify(password, dummyPasswordHash());
        return std::nullopt;
    }
    if (!crypto::PasswordHasher::verify(password, user->passwordHash())) return std::nullopt;
    const crypto::SecureBytes wrapKey =
        crypto::PasswordHasher::deriveKey(password, user->keySalt(), crypto::PasswordHasher::kIterations);
    const crypto::SecureBytes seed = crypto::SecretBox::open(wrapKey, user->sealedSigningKey());
    auto key = std::make_unique<crypto::Ed25519KeyPair>(crypto::Ed25519KeyPair::fromSeed(seed));
    if (key->publicKeyHex() != user->signingPublicKey()) {
        throw CryptographicException("Stored signing key does not match the registered public key.");
    }
    VerifiedCredentials v;
    v.userId = user->id();
    v.passwordHash = user->passwordHash();
    v.signingKey = std::move(key);
    return v;
}

LoginResult AuthService::login(const std::string& username, const std::string& password) {
    auto verified = verifyCredentials(findLoginCandidate(username), password);
    // Same message for unknown user and wrong password (no user enumeration).
    if (!verified) throw AuthenticationException("Invalid username or password.");
    return completeLogin(std::move(*verified));
}

LoginResult AuthService::completeLogin(VerifiedCredentials verified) {
    const auto user = m_users->findById(verified.userId);
    if (!user || !user->active() || user->passwordHash() != verified.passwordHash) {
        throw AuthenticationException("Invalid username or password.");
    }
    const std::string token = randomHex(32);
    const std::int64_t now = m_clock.nowMillis();
    Session s;
    s.tokenHash = hashToken(token);
    s.userId = user->id();
    s.expiresAtMs = now + kSessionTtlMs;
    s.signingKey = std::move(verified.signingKey);
    m_users->purgeExpiredSessions(now);
    m_users->createSession(s.tokenHash, s.userId, now, s.expiresAtMs);
    {
        std::lock_guard<std::mutex> lock(m_sessionsMutex);
        m_sessions[s.tokenHash] = std::move(s);
    }
    return LoginResult{token, *user, now + kSessionTtlMs};
}

void AuthService::logout(const std::string& token) {
    const std::string h = hashToken(token);
    m_users->deleteSession(h);
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    m_sessions.erase(h);   // Session dtor -> key pair freed, seed wiped
}

User AuthService::authenticate(const std::string& token) const {
    if (token.empty()) throw AuthenticationException("Sign in required.");
    const auto userId = m_users->sessionUser(hashToken(token), m_clock.nowMillis());
    if (!userId) throw AuthenticationException("Session expired or invalid; sign in again.");
    auto user = m_users->findById(*userId);
    if (!user || !user->active()) throw AuthenticationException("Account disabled.");
    return *user;
}

void AuthService::require(const User& user, Permission p) {
    if (!user.can(p)) {
        throw AuthorizationException(std::string("Your role does not permit '") + toString(p) + "'.");
    }
}

std::string AuthService::sign(const std::string& token, const std::string& message, std::string& publicKeyOut) const {
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    const auto it = m_sessions.find(hashToken(token));
    if (it == m_sessions.end() || !it->second.signingKey || it->second.expiresAtMs <= m_clock.nowMillis()) {
        throw AuthenticationException("Your signing key is locked. Sign in again to sign approvals.");
    }
    publicKeyOut = it->second.signingKey->publicKeyHex();
    return it->second.signingKey->signHex(message);
}

std::vector<User> AuthService::users() const { return m_users->all(); }

void AuthService::setUserActive(const std::string& userId, bool active) {
    auto user = m_users->findById(userId);
    if (!user) throw NotFoundException("User not found.");
    user->setActive(active);
    m_users->update(*user);
}

std::size_t AuthService::activeSessions() const {
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    return m_sessions.size();
}

} // namespace tlx

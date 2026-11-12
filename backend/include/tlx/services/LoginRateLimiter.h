#pragma once
// ===========================================================================
// TrustLedger X — services/LoginRateLimiter.h
//
// Login abuse protection that does not depend on client IP addresses (the
// server is loopback-only, so every client is 127.0.0.1).
//
// Layer 1 — per account name (normalised username; unknown names are tracked
//   exactly like real ones, so the limiter never reveals whether a user
//   exists). `maxFailures` failed attempts inside `failureWindowMs` lock that
//   name for `baseLockoutMs`, doubling with each subsequent lockout, capped
//   at `maxLockoutMs`. The lock is ALWAYS temporary.
//   A successful login clears the record. Attempts that are in flight count
//   against the budget, so a burst of concurrent guesses cannot overshoot it.
// Layer 2 — global token bucket on login attempts (`globalBurst`, refilled at
//   `globalPerMinute`) plus a cap on concurrent password verifications. This
//   bounds the CPU spent on PBKDF2 no matter how many names are sprayed.
//
// Memory is bounded: at most `maxTrackedNames` records. When full, expired
// records are purged first, then the least-recently-seen record is evicted.
//
// The limiter never sleeps and never touches the platform mutex; callers get
// a decision plus a Retry-After hint and answer HTTP 429 immediately.
// ===========================================================================

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace tlx {

struct LoginRateLimitPolicy {
    int maxFailures = 5;
    std::int64_t failureWindowMs = 15 * 60'000;
    std::int64_t baseLockoutMs = 60'000;
    std::int64_t maxLockoutMs = 15 * 60'000;
    std::size_t maxTrackedNames = 4096;
    double globalBurst = 20;            // attempts that may arrive at once
    double globalPerMinute = 30;        // sustained attempts per minute (all names)
    int maxConcurrentVerifications = 4; // simultaneous PBKDF2 verifications
};

class LoginRateLimiter {
public:
    struct Decision {
        bool allowed{false};
        std::int64_t retryAfterMs{0};
        const char* reason{""};   // "account" | "global" | "concurrency" (for logs/tests; not sent to clients)
    };

    explicit LoginRateLimiter(LoginRateLimitPolicy policy = {});

    // Reserves one attempt for `username`. When allowed, the caller MUST call
    // exactly one of recordSuccess / recordFailure afterwards.
    Decision tryBegin(const std::string& username, std::int64_t nowMs);
    void recordSuccess(const std::string& username, std::int64_t nowMs);
    void recordFailure(const std::string& username, std::int64_t nowMs);

    std::size_t trackedNames() const;
    const LoginRateLimitPolicy& policy() const noexcept { return m_policy; }

    static std::string normalise(const std::string& username);

private:
    struct Entry {
        int failures{0};
        int inFlight{0};
        int lockouts{0};
        std::int64_t windowStartMs{0};
        std::int64_t blockedUntilMs{0};
        std::int64_t lastSeenMs{0};
    };

    bool expired(const Entry& e, std::int64_t nowMs) const;
    void makeRoom(std::int64_t nowMs);
    void finish(const std::string& key, std::int64_t nowMs, bool success);

    LoginRateLimitPolicy m_policy;
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, Entry> m_entries;
    double m_tokens;
    std::int64_t m_lastRefillMs{-1};
    int m_verifying{0};
};

} // namespace tlx

// TrustLedger X — services/LoginRateLimiter.cpp (see header for the policy)
#include "tlx/services/LoginRateLimiter.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace tlx {

LoginRateLimiter::LoginRateLimiter(LoginRateLimitPolicy policy)
    : m_policy(policy), m_tokens(policy.globalBurst) {
    if (m_policy.maxFailures < 1) m_policy.maxFailures = 1;
    if (m_policy.maxTrackedNames < 1) m_policy.maxTrackedNames = 1;
    if (m_policy.maxConcurrentVerifications < 1) m_policy.maxConcurrentVerifications = 1;
}

std::string LoginRateLimiter::normalise(const std::string& username) {
    std::string out;
    out.reserve(std::min<std::size_t>(username.size(), 128));
    for (char c : username) {
        if (out.size() >= 128) break;   // bound key size whatever the client sends
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) out.pop_back();
    std::size_t start = 0;
    while (start < out.size() && std::isspace(static_cast<unsigned char>(out[start]))) ++start;
    return out.substr(start);
}

bool LoginRateLimiter::expired(const Entry& e, std::int64_t nowMs) const {
    return e.inFlight == 0 && nowMs >= e.blockedUntilMs && nowMs - e.windowStartMs >= m_policy.failureWindowMs &&
           nowMs - e.lastSeenMs >= m_policy.failureWindowMs;
}

void LoginRateLimiter::makeRoom(std::int64_t nowMs) {
    if (m_entries.size() < m_policy.maxTrackedNames) return;
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        it = expired(it->second, nowMs) ? m_entries.erase(it) : std::next(it);
    }
    while (m_entries.size() >= m_policy.maxTrackedNames) {
        // Evict the least recently seen record that has no attempt in flight.
        auto victim = m_entries.end();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (it->second.inFlight > 0) continue;
            if (victim == m_entries.end() || it->second.lastSeenMs < victim->second.lastSeenMs) victim = it;
        }
        if (victim == m_entries.end()) break;   // everything in flight (bounded by the concurrency cap)
        m_entries.erase(victim);
    }
}

LoginRateLimiter::Decision LoginRateLimiter::tryBegin(const std::string& username, std::int64_t nowMs) {
    const std::string key = normalise(username);
    std::lock_guard<std::mutex> lock(m_mutex);

    // Layer 1: per-name budget (checked first so a locked name never consumes global tokens).
    auto it = m_entries.find(key);
    if (it != m_entries.end()) {
        Entry& e = it->second;
        if (nowMs - e.windowStartMs >= m_policy.failureWindowMs && nowMs >= e.blockedUntilMs) {
            e.failures = 0;   // the window decayed
            e.windowStartMs = nowMs;
        }
        if (nowMs < e.blockedUntilMs) return {false, e.blockedUntilMs - nowMs, "account"};
        if (e.failures + e.inFlight >= m_policy.maxFailures) {
            // Budget exhausted by attempts still in flight: ask the client to retry shortly.
            return {false, 1000, "account"};
        }
    }

    // Layer 2a: concurrency cap on password verification.
    if (m_verifying >= m_policy.maxConcurrentVerifications) return {false, 1000, "concurrency"};

    // Layer 2b: global token bucket.
    const double perMs = m_policy.globalPerMinute / 60'000.0;
    if (m_lastRefillMs < 0) m_lastRefillMs = nowMs;
    if (nowMs > m_lastRefillMs) {
        m_tokens = std::min(m_policy.globalBurst, m_tokens + static_cast<double>(nowMs - m_lastRefillMs) * perMs);
        m_lastRefillMs = nowMs;
    }
    if (m_tokens < 1.0) {
        const auto wait = perMs > 0 ? static_cast<std::int64_t>(std::ceil((1.0 - m_tokens) / perMs)) : 60'000;
        return {false, std::max<std::int64_t>(wait, 1000), "global"};
    }
    m_tokens -= 1.0;

    if (it == m_entries.end()) {
        makeRoom(nowMs);
        it = m_entries.emplace(key, Entry{}).first;
        it->second.windowStartMs = nowMs;
    }
    it->second.inFlight += 1;
    it->second.lastSeenMs = nowMs;
    ++m_verifying;
    return {true, 0, ""};
}

void LoginRateLimiter::finish(const std::string& key, std::int64_t nowMs, bool success) {
    if (m_verifying > 0) --m_verifying;
    auto it = m_entries.find(key);
    if (it == m_entries.end()) return;
    Entry& e = it->second;
    if (e.inFlight > 0) --e.inFlight;
    e.lastSeenMs = nowMs;
    if (success) {
        if (e.inFlight == 0) m_entries.erase(it);
        else e.failures = 0;
        return;
    }
    if (nowMs - e.windowStartMs >= m_policy.failureWindowMs) {
        e.failures = 0;
        e.windowStartMs = nowMs;
    }
    e.failures += 1;
    if (e.failures >= m_policy.maxFailures) {
        // Temporary lock, doubling with each lockout, never permanent.
        const int shift = std::min(e.lockouts, 10);
        const std::int64_t lock = std::min(m_policy.maxLockoutMs, m_policy.baseLockoutMs << shift);
        e.blockedUntilMs = nowMs + lock;
        e.lockouts += 1;
        e.failures = 0;
        e.windowStartMs = nowMs;
    }
}

void LoginRateLimiter::recordSuccess(const std::string& username, std::int64_t nowMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    finish(normalise(username), nowMs, true);
}

void LoginRateLimiter::recordFailure(const std::string& username, std::int64_t nowMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    finish(normalise(username), nowMs, false);
}

std::size_t LoginRateLimiter::trackedNames() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.size();
}

} // namespace tlx

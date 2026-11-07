#pragma once
// ===========================================================================
// TrustLedger X — core/Clock.h
//
// Clock is an interface so services never call the system clock directly
// (Dependency Injection). Production uses SystemClock; tests and the
// tamper/sync simulations use ManualClock to make results reproducible
// (e.g. "approval expired after 48 h" without waiting 48 h).
//
// Also: random identifiers from OpenSSL's CSPRNG and ISO-8601 helpers.
// ===========================================================================

#include <atomic>
#include <cstdint>
#include <string>

namespace tlx {

class Clock {
public:
    virtual ~Clock() = default;
    // Milliseconds since the Unix epoch (UTC).
    virtual std::int64_t nowMillis() const = 0;
    std::string nowIso() const;
};

class SystemClock final : public Clock {
public:
    std::int64_t nowMillis() const override;
};

class ManualClock final : public Clock {
public:
    explicit ManualClock(std::int64_t startMillis) : m_now(startMillis) {}
    std::int64_t nowMillis() const override { return m_now.load(); }
    void advanceMillis(std::int64_t delta) { m_now.fetch_add(delta); }
    void set(std::int64_t millis) { m_now.store(millis); }

private:
    std::atomic<std::int64_t> m_now;
};

// "2026-11-07T10:15:30.123Z"
std::string isoFromMillis(std::int64_t millis);
// Parses "YYYY-MM-DDTHH:MM:SS[.mmm]Z" (UTC); throws ValidationException.
std::int64_t millisFromIso(const std::string& iso);

// Cryptographically random identifiers, e.g. randomId("TXN") -> "TXN-9f3c...".
std::string randomHex(std::size_t bytes);
std::string randomId(const std::string& prefix, std::size_t bytes = 8);

constexpr std::int64_t kMillisPerHour = 3'600'000;
constexpr std::int64_t kMillisPerDay = 24 * kMillisPerHour;

} // namespace tlx

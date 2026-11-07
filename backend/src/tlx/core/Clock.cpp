// TrustLedger X — core/Clock.cpp
#include "tlx/core/Clock.h"

#include "tlx/core/Errors.h"
#include "util/Hex.h"

#include <openssl/rand.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

namespace tlx {

std::string Clock::nowIso() const { return isoFromMillis(nowMillis()); }

std::int64_t SystemClock::nowMillis() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

namespace {
// Days from civil date (Howard Hinnant's algorithm) — portable timegm().
std::int64_t daysFromCivil(std::int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}
} // namespace

std::string isoFromMillis(std::int64_t millis) {
    const std::time_t secs = static_cast<std::time_t>(millis / 1000);
    const int ms = static_cast<int>(((millis % 1000) + 1000) % 1000);
    std::tm tmv{};
#if defined(_WIN32)
    gmtime_s(&tmv, &secs);
#else
    gmtime_r(&secs, &tmv);
#endif
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tmv.tm_year + 1900,
                  tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms);
    return buf;
}

std::int64_t millisFromIso(const std::string& iso) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0, ms = 0;
    char z = 0;
    int consumed = 0;
    if (std::sscanf(iso.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &s, &consumed) != 6) {
        throw ValidationException("Timestamp must be ISO-8601 UTC, e.g. 2026-11-07T10:00:00Z.");
    }
    std::string rest = iso.substr(static_cast<std::size_t>(consumed));
    if (!rest.empty() && rest[0] == '.') {
        if (std::sscanf(rest.c_str(), ".%3d%c", &ms, &z) != 2 || z != 'Z') {
            throw ValidationException("Timestamp fraction must be milliseconds followed by Z.");
        }
    } else if (rest != "Z") {
        throw ValidationException("Timestamp must end with Z (UTC).");
    }
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60) {
        throw ValidationException("Timestamp has out-of-range fields.");
    }
    const std::int64_t days = daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d));
    return ((days * 24 + h) * 60 + mi) * 60'000LL + s * 1000LL + ms;
}

std::string randomHex(std::size_t bytes) {
    std::string raw(bytes, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(raw.data()), static_cast<int>(bytes)) != 1) {
        throw CryptographicException("CSPRNG failure while generating an identifier.");
    }
    return tetl::toHex(raw);
}

std::string randomId(const std::string& prefix, std::size_t bytes) {
    return prefix + "-" + randomHex(bytes);
}

} // namespace tlx

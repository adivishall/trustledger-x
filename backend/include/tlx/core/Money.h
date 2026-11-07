#pragma once
// ===========================================================================
// TrustLedger X — core/Money.h
//
// Exact monetary value: integer MINOR units + currency. Never floating point.
//
// Syllabus mapping:
//   * Encapsulation   — the amount and currency are private and immutable;
//                       the only way to change a balance is arithmetic that
//                       returns a NEW Money (value semantics).
//   * Operator overloading — +, -, unary -, +=, -=, *(integer), ==, !=,
//                       <, >, <=, >=, and stream insertion <<.
//   * Function overloading — Money::parse(...) has three overloads for the
//                       three input shapes the system receives.
//   * Exceptions      — CurrencyMismatchException on INR + USD, and
//                       ValidationException on overflow / bad input.
//
// Currency precision rules (ISO 4217 minor units):
//   INR/USD/EUR/GBP = 2 decimals, JPY = 0 decimals, KWD = 3 decimals.
// "1.005 INR" is REJECTED (too many decimals) rather than rounded, because
// silently rounding money is a correctness bug.
// ===========================================================================

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

#include "tlx/core/Result.h"

namespace tlx {

enum class Currency { INR, USD, EUR, GBP, JPY, KWD };

struct CurrencyInfo {
    Currency currency;
    const char* code;        // ISO 4217
    int minorDigits;         // decimals
    std::int64_t minorPerMajor;
    const char* symbol;
};

const CurrencyInfo& currencyInfo(Currency c) noexcept;
const char* currencyCode(Currency c) noexcept;
std::optional<Currency> currencyFromCode(const std::string& code) noexcept;
std::vector<Currency> supportedCurrencies();

class Money {
public:
    // Default: zero rupees. Needed so Money can live in std containers.
    Money() noexcept = default;

    // Named constructors make the unit explicit at every call site.
    static Money fromMinor(std::int64_t minorUnits, Currency c) noexcept;
    static Money zero(Currency c) noexcept { return fromMinor(0, c); }

    // ---- function overloading: three input shapes ------------------------
    // (1) decimal text in a known currency: parse("1250.50", Currency::INR)
    static Money parse(const std::string& decimalText, Currency c);
    // (2) self-describing text: parse("USD 12.34") or parse("12.34 USD")
    static Money parse(const std::string& textWithCode);
    // (3) separate major/minor parts: parse(1250, 50, Currency::INR)
    static Money parse(std::int64_t major, std::int64_t minor, Currency c);

    // Non-throwing variant for bulk imports (Result<T,E> template in use).
    static Result<Money> tryParse(const std::string& decimalText, Currency c) noexcept;

    // ---- observers -------------------------------------------------------
    std::int64_t minorUnits() const noexcept { return m_minor; }
    Currency currency() const noexcept { return m_currency; }
    bool isZero() const noexcept { return m_minor == 0; }
    bool isPositive() const noexcept { return m_minor > 0; }
    bool isNegative() const noexcept { return m_minor < 0; }

    std::string toDecimalString() const;   // "1250.50", "-3.000", "500"
    std::string format() const;            // "INR 1,250.50"

    // ---- operator overloading (checked) ----------------------------------
    Money operator+(const Money& rhs) const;
    Money operator-(const Money& rhs) const;
    Money operator-() const;
    Money operator*(std::int64_t factor) const;
    Money& operator+=(const Money& rhs);
    Money& operator-=(const Money& rhs);

    // Equality across currencies is simply false (they are different values).
    bool operator==(const Money& rhs) const noexcept {
        return m_currency == rhs.m_currency && m_minor == rhs.m_minor;
    }
    bool operator!=(const Money& rhs) const noexcept { return !(*this == rhs); }
    // ORDERING across currencies is meaningless -> CurrencyMismatchException.
    bool operator<(const Money& rhs) const;
    bool operator>(const Money& rhs) const { return rhs < *this; }
    bool operator<=(const Money& rhs) const { return !(rhs < *this); }
    bool operator>=(const Money& rhs) const { return !(*this < rhs); }

    friend std::ostream& operator<<(std::ostream& os, const Money& m);

private:
    Money(std::int64_t minor, Currency c) noexcept : m_minor(minor), m_currency(c) {}
    void requireSameCurrency(const Money& rhs, const char* op) const;

    std::int64_t m_minor{0};
    Currency m_currency{Currency::INR};
};

// Commutative scalar multiplication: 3 * money.
inline Money operator*(std::int64_t factor, const Money& m) { return m * factor; }

} // namespace tlx

// TrustLedger X — core/Money.cpp
#include "tlx/core/Money.h"

#include "tlx/core/Errors.h"

#include <array>
#include <cctype>
#include <limits>
#include <ostream>

namespace tlx {

namespace {

constexpr std::array<CurrencyInfo, 6> kCurrencies{{
    {Currency::INR, "INR", 2, 100, "₹"},
    {Currency::USD, "USD", 2, 100, "$"},
    {Currency::EUR, "EUR", 2, 100, "€"},
    {Currency::GBP, "GBP", 2, 100, "£"},
    {Currency::JPY, "JPY", 0, 1, "¥"},
    {Currency::KWD, "KWD", 3, 1000, "KD"},
}};

// Upper bound for parsed input: 10^15 minor units (e.g. Rs 10 trillion).
// Arithmetic itself is checked against the full int64 range.
constexpr std::int64_t kMaxParsedMinor = 1'000'000'000'000'000LL;

std::int64_t checkedAdd(std::int64_t a, std::int64_t b) {
    std::int64_t out = 0;
#if defined(__GNUC__) || defined(__clang__)
    if (__builtin_add_overflow(a, b, &out)) throw ValidationException("Monetary overflow in addition.");
#else
    if ((b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) ||
        (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b)) {
        throw ValidationException("Monetary overflow in addition.");
    }
    out = a + b;
#endif
    return out;
}

std::int64_t checkedMul(std::int64_t a, std::int64_t b) {
    std::int64_t out = 0;
#if defined(__GNUC__) || defined(__clang__)
    if (__builtin_mul_overflow(a, b, &out)) throw ValidationException("Monetary overflow in multiplication.");
#else
    if (a != 0 && (b > std::numeric_limits<std::int64_t>::max() / a ||
                   b < std::numeric_limits<std::int64_t>::min() / a)) {
        throw ValidationException("Monetary overflow in multiplication.");
    }
    out = a * b;
#endif
    return out;
}

std::string trim(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

// Core parser shared by all overloads. Returns an error message instead of
// throwing so tryParse() can be noexcept.
std::optional<std::string> parseDecimal(const std::string& raw, Currency c, std::int64_t& outMinor) {
    const CurrencyInfo& info = currencyInfo(c);
    std::string s = trim(raw);
    if (s.empty()) return std::string("Amount is required.");
    bool negative = false;
    if (s[0] == '-') { negative = true; s.erase(0, 1); }
    if (s.find_first_of("eE+,_ ") != std::string::npos) {
        return std::string("Amount must be a plain decimal number such as 1250.50.");
    }
    const std::size_t dot = s.find('.');
    std::string whole = dot == std::string::npos ? s : s.substr(0, dot);
    std::string frac = dot == std::string::npos ? "" : s.substr(dot + 1);
    if (whole.empty()) whole = "0";
    if (!allDigits(whole) || (dot != std::string::npos && !frac.empty() && !allDigits(frac))) {
        return std::string("Amount must be a plain decimal number such as 1250.50.");
    }
    if (dot != std::string::npos && frac.empty()) {
        return std::string("Amount has a trailing decimal point.");
    }
    if (static_cast<int>(frac.size()) > info.minorDigits) {
        return std::string(info.code) + " supports at most " + std::to_string(info.minorDigits) +
               " decimal place(s); refusing to round.";
    }
    if (whole.size() > 16) return std::string("Amount is too large.");
    while (static_cast<int>(frac.size()) < info.minorDigits) frac.push_back('0');
    try {
        const std::int64_t major = std::stoll(whole);
        const std::int64_t minor = frac.empty() ? 0 : std::stoll(frac);
        const std::int64_t total = checkedAdd(checkedMul(major, info.minorPerMajor), minor);
        if (total > kMaxParsedMinor) return std::string("Amount exceeds the supported maximum.");
        outMinor = negative ? -total : total;
    } catch (const std::exception&) {
        return std::string("Amount is too large.");
    }
    return std::nullopt;
}

} // namespace

const CurrencyInfo& currencyInfo(Currency c) noexcept {
    for (const auto& info : kCurrencies) {
        if (info.currency == c) return info;
    }
    return kCurrencies[0];
}

const char* currencyCode(Currency c) noexcept { return currencyInfo(c).code; }

std::optional<Currency> currencyFromCode(const std::string& code) noexcept {
    std::string upper;
    for (char ch : code) upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    for (const auto& info : kCurrencies) {
        if (upper == info.code) return info.currency;
    }
    return std::nullopt;
}

std::vector<Currency> supportedCurrencies() {
    std::vector<Currency> out;
    for (const auto& info : kCurrencies) out.push_back(info.currency);
    return out;
}

Money Money::fromMinor(std::int64_t minorUnits, Currency c) noexcept { return Money(minorUnits, c); }

Money Money::parse(const std::string& decimalText, Currency c) {
    std::int64_t minor = 0;
    if (auto err = parseDecimal(decimalText, c, minor)) throw ValidationException(*err);
    return Money(minor, c);
}

Money Money::parse(const std::string& textWithCode) {
    const std::string s = trim(textWithCode);
    // Accept "USD 12.34" or "12.34 USD".
    const std::size_t sp = s.find(' ');
    if (sp == std::string::npos) {
        throw ValidationException("Amount must include a currency code, e.g. 'INR 1250.50'.");
    }
    const std::string a = trim(s.substr(0, sp));
    const std::string b = trim(s.substr(sp + 1));
    if (auto c = currencyFromCode(a)) return parse(b, *c);
    if (auto c = currencyFromCode(b)) return parse(a, *c);
    throw ValidationException("Unknown or unsupported currency in '" + s + "'.");
}

Money Money::parse(std::int64_t major, std::int64_t minor, Currency c) {
    const CurrencyInfo& info = currencyInfo(c);
    if (minor < 0 || minor >= info.minorPerMajor) {
        throw ValidationException(std::string("Minor part out of range for ") + info.code + ".");
    }
    if (major < 0) throw ValidationException("Use unary minus on the result for negative amounts.");
    return Money(checkedAdd(checkedMul(major, info.minorPerMajor), minor), c);
}

Result<Money> Money::tryParse(const std::string& decimalText, Currency c) noexcept {
    std::int64_t minor = 0;
    try {
        if (auto err = parseDecimal(decimalText, c, minor)) {
            return makeErr(Error{"invalid_amount", *err});
        }
    } catch (...) {
        return makeErr(Error{"invalid_amount", "Amount could not be parsed."});
    }
    return Money(minor, c);
}

std::string Money::toDecimalString() const {
    const CurrencyInfo& info = currencyInfo(m_currency);
    // Careful with INT64_MIN: work in unsigned magnitude.
    const bool neg = m_minor < 0;
    const unsigned long long mag = neg ? 0ULL - static_cast<unsigned long long>(m_minor)
                                       : static_cast<unsigned long long>(m_minor);
    const unsigned long long per = static_cast<unsigned long long>(info.minorPerMajor);
    std::string out = (neg ? "-" : "") + std::to_string(mag / per);
    if (info.minorDigits > 0) {
        std::string frac = std::to_string(mag % per);
        while (static_cast<int>(frac.size()) < info.minorDigits) frac.insert(frac.begin(), '0');
        out += "." + frac;
    }
    return out;
}

std::string Money::format() const {
    std::string dec = toDecimalString();
    const bool neg = !dec.empty() && dec[0] == '-';
    if (neg) dec.erase(0, 1);
    const std::size_t dot = dec.find('.');
    std::string whole = dot == std::string::npos ? dec : dec.substr(0, dot);
    const std::string frac = dot == std::string::npos ? "" : dec.substr(dot);
    std::string grouped;
    int count = 0;
    for (auto it = whole.rbegin(); it != whole.rend(); ++it) {
        if (count == 3) { grouped.insert(grouped.begin(), ','); count = 0; }
        grouped.insert(grouped.begin(), *it);
        ++count;
    }
    return std::string(currencyCode(m_currency)) + " " + (neg ? "-" : "") + grouped + frac;
}

void Money::requireSameCurrency(const Money& rhs, const char* op) const {
    if (m_currency != rhs.m_currency) {
        throw CurrencyMismatchException(std::string("Cannot ") + op + " " + currencyCode(m_currency) +
                                        " and " + currencyCode(rhs.m_currency) + " without an explicit FX conversion.");
    }
}

Money Money::operator+(const Money& rhs) const {
    requireSameCurrency(rhs, "add");
    return Money(checkedAdd(m_minor, rhs.m_minor), m_currency);
}

Money Money::operator-(const Money& rhs) const {
    requireSameCurrency(rhs, "subtract");
    if (rhs.m_minor == std::numeric_limits<std::int64_t>::min()) {
        throw ValidationException("Monetary overflow in subtraction.");
    }
    return Money(checkedAdd(m_minor, -rhs.m_minor), m_currency);
}

Money Money::operator-() const {
    if (m_minor == std::numeric_limits<std::int64_t>::min()) {
        throw ValidationException("Monetary overflow in negation.");
    }
    return Money(-m_minor, m_currency);
}

Money Money::operator*(std::int64_t factor) const { return Money(checkedMul(m_minor, factor), m_currency); }

Money& Money::operator+=(const Money& rhs) { return *this = *this + rhs; }
Money& Money::operator-=(const Money& rhs) { return *this = *this - rhs; }

bool Money::operator<(const Money& rhs) const {
    requireSameCurrency(rhs, "compare");
    return m_minor < rhs.m_minor;
}

std::ostream& operator<<(std::ostream& os, const Money& m) { return os << m.format(); }

} // namespace tlx

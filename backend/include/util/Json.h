#pragma once
// ===========================================================================
// TETL — util/Json.h
//
// Minimal, dependency-free JSON value type with a strict recursive-descent
// parser and a serializer. Keeps the backend free of external JSON deps so
// a college build on Windows/macOS/Linux needs nothing beyond CMake + OpenSSL
// + SQLite.
//
// Supported: null, bools, numbers (integer or double), strings (UTF-8 escape
// handling incl. \uXXXX), arrays and objects. Object key order is preserved.
// Distinguishes NULL (absent key) from JSON null.
// ===========================================================================

#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace tetl::json {

enum class Kind { Null, Boolean, Integer, Real, String, Array, Object };

class Value {
public:
    Value() : m_kind(Kind::Null) {}
    explicit Value(bool b) : m_kind(Kind::Boolean), m_bool(b) {}
    // One constrained constructor for EVERY integral type except bool.
    // Previously separate int / int64_t overloads made `Value(std::stoll(x))`
    // ambiguous on LP64 Linux, where int64_t is `long` but stoll returns
    // `long long` (audit finding C-2). SFINAE removes the ambiguity for all
    // platforms instead of patching individual call sites.
    template <typename I,
              std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool>, int> = 0>
    explicit Value(I i) : m_kind(Kind::Integer), m_int(static_cast<std::int64_t>(i)) {}
    explicit Value(double d) : m_kind(Kind::Real), m_real(d) {}
    explicit Value(const char* s) : m_kind(Kind::String), m_str(s) {}
    explicit Value(std::string s) : m_kind(Kind::String), m_str(std::move(s)) {}

    static Value object();
    static Value array();

    Kind kind() const noexcept { return m_kind; }
    bool isNull() const noexcept { return m_kind == Kind::Null; }
    bool isObject() const noexcept { return m_kind == Kind::Object; }
    bool isArray() const noexcept { return m_kind == Kind::Array; }
    bool isString() const noexcept { return m_kind == Kind::String; }
    bool isInteger() const noexcept { return m_kind == Kind::Integer; }
    bool isNumber() const noexcept { return m_kind == Kind::Integer || m_kind == Kind::Real; }

    bool        asBool(bool fallback = false) const noexcept;
    std::int64_t asInt(std::int64_t fallback = 0) const noexcept;
    double      asDouble(double fallback = 0.0) const noexcept;
    const std::string& asString() const { return m_str; }

    // Object helpers
    void set(const std::string& key, Value v);
    const Value* find(const std::string& key) const noexcept;
    // Strict typed getters that throw on wrong type (HTTP input validation)
    std::string getString(const std::string& key) const;          // required string
    std::int64_t getInt(const std::string& key) const;            // required int
    std::string getOptionalString(const std::string& key) const;  // optional string ("" default)
    bool has(const std::string& key) const noexcept { return find(key) != nullptr; }

    const std::vector<std::pair<std::string, Value>>& members() const { return m_members; }
    Value& front() { return m_array.front(); }
    Value& at(std::size_t i) { return m_array.at(i); }
    const Value& at(std::size_t i) const { return m_array.at(i); }
    std::size_t size() const { return m_array.size(); }
    void pushBack(Value v) { m_array.push_back(std::move(v)); }

    // Serialization (compact, UTF-8, escapes control chars)
    std::string serialize() const;

private:
    Kind m_kind;
    bool m_bool{false};
    std::int64_t m_int{0};
    double m_real{0.0};
    std::string m_str;
    std::vector<Value> m_array;
    std::vector<std::pair<std::string, Value>> m_members;
};

// Strict parse: throws std::runtime_error with position info on bad input.
Value parse(const std::string& text);

} // namespace tetl::json

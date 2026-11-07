// TETL — util/Json.cpp
#include "util/Json.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace tetl::json {

namespace {

void serializeString(const std::string& s, std::string& out) {
    out.push_back('"');
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        switch (uc) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (uc < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", uc);
                    out += buf;
                } else {
                    out.push_back(c);
                }
        }
    }
    out.push_back('"');
}

class Parser {
public:
    explicit Parser(const std::string& text) : m_text(text) {}

    Value run() {
        m_pos = 0;
        skipWs();
        Value v = parseValue(0);
        skipWs();
        if (m_pos != m_text.size()) fail("trailing characters after JSON value");
        return v;
    }

private:
    static constexpr int kMaxDepth = 64;

    [[noreturn]] void fail(const std::string& msg) const {
        throw std::runtime_error("JSON parse error at offset " +
                                 std::to_string(m_pos) + ": " + msg);
    }

    void skipWs() {
        while (m_pos < m_text.size() &&
               (m_text[m_pos] == ' ' || m_text[m_pos] == '\t' ||
                m_text[m_pos] == '\n' || m_text[m_pos] == '\r')) {
            ++m_pos;
        }
    }

    char peek() const { return m_pos < m_text.size() ? m_text[m_pos] : '\0'; }

    Value parseValue(int depth) {
        if (depth > kMaxDepth) fail("nesting too deep");
        switch (peek()) {
            case '{': return parseObject(depth);
            case '[': return parseArray(depth);
            case '"': return Value(parseString());
            case 't': expectWord("true");  return Value(true);
            case 'f': expectWord("false"); return Value(false);
            case 'n': expectWord("null");  return Value();
            default:  return parseNumber();
        }
    }

    void expectWord(const char* word) {
        std::size_t len = 0;
        for (const char* p = word; *p; ++p, ++len) {}
        if (m_text.compare(m_pos, len, word) != 0) fail(std::string("expected ") + word);
        m_pos += len;
    }

    std::string parseString() {
        ++m_pos; // opening quote
        std::string out;
        while (m_pos < m_text.size()) {
            char c = m_text[m_pos];
            if (c == '"') { ++m_pos; return out; }
            if (static_cast<unsigned char>(c) < 0x20) fail("unescaped control character in string");
            if (c == '\\') {
                ++m_pos;
                if (m_pos >= m_text.size()) fail("bad escape sequence");
                char e = m_text[m_pos++];
                switch (e) {
                    case '"':  out.push_back('"');  break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/');  break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        unsigned cp = parseHex4();
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (m_pos + 1 < m_text.size() && m_text[m_pos] == '\\' &&
                                m_text[m_pos + 1] == 'u') {
                                m_pos += 2;
                                unsigned low = parseHex4();
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                                } else {
                                    out.append(utf8(cp));
                                    cp = 0xFFFD;
                                }
                            } else {
                                cp = 0xFFFD; // lone surrogate placeholder
                            }
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp = 0xFFFD;
                        }
                        out.append(utf8(cp));
                        break;
                    }
                    default: fail("unknown escape sequence");
                }
            } else {
                out.push_back(c);
                ++m_pos;
            }
        }
        fail("unterminated string");
    }

    unsigned parseHex4() {
        if (m_pos + 4 > m_text.size()) fail("bad \\u escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = m_text[m_pos++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else fail("bad \\u escape digit");
        }
        return v;
    }

    static std::string utf8(unsigned cp) {
        std::string s;
        if (cp < 0x80) {
            s.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            s.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            s.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        return s;
    }

    Value parseNumber() {
        std::size_t start = m_pos;
        bool isDouble = false;
        if (peek() == '-') ++m_pos;
        while (m_pos < m_text.size()) {
            char c = m_text[m_pos];
            if (c >= '0' && c <= '9') { ++m_pos; }
            else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') { isDouble = isDouble || c == '.' || c == 'e' || c == 'E'; ++m_pos; }
            else break;
        }
        std::string num = m_text.substr(start, m_pos - start);
        if (num.empty() || num == "-") fail("bad number");
        if (!isDouble) {
            try {
                std::size_t used = 0;
                long long v = std::stoll(num, &used);
                if (num.find('.') != std::string::npos || num.find('e') != std::string::npos || num.find('E') != std::string::npos) {
                    // integer-looking with exponent markers -> fall through to double
                } else if (used == num.size()) {
                    return Value(static_cast<std::int64_t>(v));
                }
            } catch (...) {
                // fall through to double
            }
        }
        try {
            return Value(std::stod(num));
        } catch (...) {
            fail("bad number");
        }
    }

    Value parseArray(int depth) {
        ++m_pos;
        Value arr = Value::array();
        skipWs();
        if (peek() == ']') { ++m_pos; return arr; }
        while (true) {
            skipWs();
            arr.pushBack(parseValue(depth + 1));
            skipWs();
            if (peek() == ',') { ++m_pos; continue; }
            if (peek() == ']') { ++m_pos; return arr; }
            fail("expected ',' or ']'");
        }
    }

    Value parseObject(int depth) {
        ++m_pos;
        Value obj = Value::object();
        skipWs();
        if (peek() == '}') { ++m_pos; return obj; }
        while (true) {
            skipWs();
            if (peek() != '"') fail("expected object key string");
            std::string key = parseString();
            skipWs();
            if (peek() != ':') fail("expected ':'");
            ++m_pos;
            skipWs();
            Value v = parseValue(depth + 1);
            obj.set(std::move(key), std::move(v));
            skipWs();
            if (peek() == ',') { ++m_pos; continue; }
            if (peek() == '}') { ++m_pos; return obj; }
            fail("expected ',' or '}'");
        }
    }

    const std::string& m_text;
    std::size_t m_pos{0};
};

} // namespace

Value Value::object() { Value v; v.m_kind = Kind::Object; return v; }
Value Value::array()  { Value v; v.m_kind = Kind::Array;  return v; }

bool Value::asBool(bool fallback) const noexcept {
    return m_kind == Kind::Boolean ? m_bool : fallback;
}

std::int64_t Value::asInt(std::int64_t fallback) const noexcept {
    if (m_kind == Kind::Integer) return m_int;
    if (m_kind == Kind::Real) return static_cast<std::int64_t>(m_real);
    return fallback;
}

double Value::asDouble(double fallback) const noexcept {
    if (m_kind == Kind::Integer) return static_cast<double>(m_int);
    if (m_kind == Kind::Real) return m_real;
    return fallback;
}

void Value::set(const std::string& key, Value v) {
    m_kind = Kind::Object;
    for (auto& kv : m_members) {
        if (kv.first == key) { kv.second = std::move(v); return; }
    }
    m_members.emplace_back(key, std::move(v));
}

const Value* Value::find(const std::string& key) const noexcept {
    if (m_kind != Kind::Object) return nullptr;
    for (const auto& kv : m_members) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

std::string Value::getString(const std::string& key) const {
    const Value* v = find(key);
    if (!v) throw std::runtime_error("missing field: " + key);
    if (!v->isString()) throw std::runtime_error("field must be a string: " + key);
    return v->asString();
}

std::int64_t Value::getInt(const std::string& key) const {
    const Value* v = find(key);
    if (!v) throw std::runtime_error("missing field: " + key);
    if (!v->isInteger()) throw std::runtime_error("field must be an integer: " + key);
    return v->asInt();
}

std::string Value::getOptionalString(const std::string& key) const {
    const Value* v = find(key);
    if (!v) return "";
    if (v->isNull()) return "";
    if (!v->isString()) throw std::runtime_error("field must be a string: " + key);
    return v->asString();
}

std::string Value::serialize() const {
    std::string out;
    switch (m_kind) {
        case Kind::Null:    out += "null"; break;
        case Kind::Boolean: out += m_bool ? "true" : "false"; break;
        case Kind::Integer: {
            char buf[24];
            std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(m_int));
            out += buf;
            break;
        }
        case Kind::Real: {
            char buf[40];
            std::snprintf(buf, sizeof(buf), "%.6g", m_real);
            out += buf;
            break;
        }
        case Kind::String:  serializeString(m_str, out); break;
        case Kind::Array: {
            out.push_back('[');
            for (std::size_t i = 0; i < m_array.size(); ++i) {
                if (i) out.push_back(',');
                out += m_array[i].serialize();
            }
            out.push_back(']');
            break;
        }
        case Kind::Object: {
            out.push_back('{');
            for (std::size_t i = 0; i < m_members.size(); ++i) {
                if (i) out.push_back(',');
                serializeString(m_members[i].first, out);
                out.push_back(':');
                out += m_members[i].second.serialize();
            }
            out.push_back('}');
            break;
        }
    }
    return out;
}

Value parse(const std::string& text) {
    Parser p(text);
    return p.run();
}

} // namespace tetl::json

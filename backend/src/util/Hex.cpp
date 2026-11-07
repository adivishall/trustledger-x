// TETL — util/Hex.cpp
#include "util/Hex.h"

#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace tetl {

static const char* kHexDigits = "0123456789abcdef";

std::string toHex(const unsigned char* data, std::size_t len) {
    std::string out;
    out.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(kHexDigits[(data[i] >> 4) & 0x0F]);
        out.push_back(kHexDigits[data[i] & 0x0F]);
    }
    return out;
}

std::string toHex(const std::string& rawBytes) {
    return toHex(reinterpret_cast<const unsigned char*>(rawBytes.data()), rawBytes.size());
}

static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string fromHex(const std::string& hex) {
    if (hex.size() % 2 != 0) {
        throw std::invalid_argument("hex string must have even length");
    }
    std::string out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        int hi = hexVal(hex[i]);
        int lo = hexVal(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            throw std::invalid_argument("hex string contains non-hex characters");
        }
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

// b64 helpers live here too to keep the header surface small -----------------
static const char* kB64Chars =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::string& raw) {
    std::string out;
    out.reserve(((raw.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= raw.size()) {
        unsigned v = (static_cast<unsigned char>(raw[i]) << 16) |
                     (static_cast<unsigned char>(raw[i+1]) << 8) |
                     static_cast<unsigned char>(raw[i+2]);
        out.push_back(kB64Chars[(v >> 18) & 63]);
        out.push_back(kB64Chars[(v >> 12) & 63]);
        out.push_back(kB64Chars[(v >> 6) & 63]);
        out.push_back(kB64Chars[v & 63]);
        i += 3;
    }
    std::size_t rem = raw.size() - i;
    if (rem == 1) {
        unsigned v = static_cast<unsigned char>(raw[i]) << 16;
        out.push_back(kB64Chars[(v >> 18) & 63]);
        out.push_back(kB64Chars[(v >> 12) & 63]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        unsigned v = (static_cast<unsigned char>(raw[i]) << 16) |
                     (static_cast<unsigned char>(raw[i+1]) << 8);
        out.push_back(kB64Chars[(v >> 18) & 63]);
        out.push_back(kB64Chars[(v >> 12) & 63]);
        out.push_back(kB64Chars[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

std::string base64Decode(const std::string& b64) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string cleaned;
    cleaned.reserve(b64.size());
    for (char c : b64) {
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        cleaned.push_back(c);
    }
    while (!cleaned.empty() && cleaned.back() == '=') cleaned.pop_back();
    std::string out;
    out.reserve((cleaned.size() / 4) * 3 + 3);
    unsigned buf = 0;
    int bits = 0;
    for (char c : cleaned) {
        int v = val(c);
        if (v < 0) throw std::invalid_argument("invalid base64 character");
        buf = (buf << 6) | static_cast<unsigned>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buf >> bits) & 0xFF));
        }
    }
    if (bits >= 6) throw std::invalid_argument("invalid base64 length");
    return out;
}

} // namespace tetl

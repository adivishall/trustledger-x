#pragma once
// ===========================================================================
// TETL — services/HashManager.h
//
// Preserved from the original project: SHA-256 over a canonical input string
// plus the well-known all-zero genesis hash. Modernized with const-correct
// interfaces and OpenSSL 3 EVP API (the old low-level SHA256() call is
// deprecated in OpenSSL 3.x).
//
// Security note: this produces an UNKEYED SHA-256 digest. It detects
// modification, truncation-reordering when combined with chain links and a
// trusted checkpoint, but an attacker with write access to the whole log can
// recompute every hash. See docs/SECURITY.md for the checkpoint mechanism
// that defends against wholesale rewriting.
// ===========================================================================

#include <string>

namespace tetl {

class HashManager {
public:
    // SHA-256 hex digest (64 lowercase hex chars) of `data`.
    std::string generateHash(const std::string& data) const; //nolint(readability-identifier-naming) — name preserved from original code for continuity

    // Chain genesis: 64 zeros, identical to the original implementation.
    static std::string genesisHash() noexcept;

    // True when `hash` is exactly 64 hex chars.
    static bool isWellFormedHash(const std::string& hash) noexcept;
};

} // namespace tetl

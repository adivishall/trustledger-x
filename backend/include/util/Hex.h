#pragma once
// ===========================================================================
// TETL — util/Hex.h
// ===========================================================================
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace tetl {

std::string toHex(const unsigned char* data, std::size_t len);
std::string toHex(const std::string& rawBytes);

// Strict decode: throws std::invalid_argument when the string is not valid
// lowercase-or-uppercase hex of even length.
std::string fromHex(const std::string& hex);

} // namespace tetl

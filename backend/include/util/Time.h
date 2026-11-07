#pragma once
// ===========================================================================
// TETL — util/Time.h
// ===========================================================================
#include <cstdint>
#include <string>

namespace tetl {

// Current UTC time as ISO-8601 with second precision, e.g. "2026-10-27T09:12:45Z"
std::string timestampIso8601();

bool isValidDateIso(const std::string& date);

// Milliseconds from epoch for latency display.
std::int64_t nowMillis();

} // namespace tetl

#pragma once

#include <cstddef>
#include <cstdint>

// The lab also hosts a production server, so the test tools only ever target
// the explicit 7900-7999 range. Rejecting more than four digits keeps the
// parse overflow-free.
inline bool ParseLabPort(const char* text, std::uint16_t& out) {
    if (text == nullptr) {
        return false;
    }
    std::size_t digits = 0;
    std::uint32_t value = 0;
    for (const char* p = text; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        if (++digits > 4) {
            return false;
        }
        value = value * 10 + static_cast<std::uint32_t>(*p - '0');
    }
    if (digits == 0 || value < 7900 || value > 7999) {
        return false;
    }
    out = static_cast<std::uint16_t>(value);
    return true;
}

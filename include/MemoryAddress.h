#pragma once

#include <cctype>
#include <cstdint>
#include <sstream>
#include <string>

// Emulated process memory addresses are hexadecimal values (e.g. 0x500).

// Parses "0x500" / "0X500" / "500" as hexadecimal. Returns false on malformed input or overflow.
inline bool parseHexAddress(const std::string& token, std::uint64_t& outAddress) {
    std::size_t start = 0;
    if (token.size() >= 2 && token[0] == '0' && (token[1] == 'x' || token[1] == 'X')) {
        start = 2;
    }
    if (start >= token.size()) return false;

    std::uint64_t value = 0;
    for (std::size_t i = start; i < token.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(token[i]);
        if (!std::isxdigit(c)) return false;
        if (value > (UINT64_MAX >> 4)) return false;   // would overflow
        const int digit = std::isdigit(c) ? (c - '0') : (std::toupper(c) - 'A' + 10);
        value = (value << 4) | static_cast<std::uint64_t>(digit);
    }
    outAddress = value;
    return true;
}

// Formats an address as "0x" followed by uppercase hex digits, e.g. 1280 -> "0x500".
inline std::string formatHexAddress(std::uint64_t address) {
    std::ostringstream ss;
    ss << "0x" << std::uppercase << std::hex << address;
    return ss.str();
}

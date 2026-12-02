#pragma once

#include <charconv>
#include <cstdint>

namespace text_format {

inline char* CopyText(char* out, const char* end, const char* text) {
    while (out != end && *text != '\0') {
        *out++ = *text++;
    }
    return out;
}

inline void FormatPlayerLabel(char (&out)[320], const char* name, unsigned int id) {
    char suffix[14] = {' ', '('};
    char* const last = std::to_chars(suffix + 2, suffix + sizeof(suffix) - 2, id).ptr;
    *last = ')';
    last[1] = '\0';

    const char* const end = out + sizeof(out) - 1;
    char* const nameEnd = CopyText(out, end, name);
    *CopyText(nameEnd, end, suffix) = '\0';
}

inline void FormatColorEmbed(char* out, std::uint32_t color, bool hasAlpha = false) {
    constexpr char kHex[] = "0123456789ABCDEF";
    *out++ = '{';
    for (int shift = hasAlpha ? 28 : 20; shift >= 0; shift -= 4) {
        *out++ = kHex[(color >> shift) & 0xFu];
    }
    *out++ = '}';
    *out = '\0';
}

}  // namespace text_format

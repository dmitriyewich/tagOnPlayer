#pragma once

namespace player_tag {

inline float ToReportedVital(float value, bool passenger) {
    // Outgoing vital fields retain the low byte of the truncated value.
    // At 2^31 and above the spacing of float values is already at least 256.
    if (!(value > 0.0f && value < 2147483648.0f)) {
        return 0.0f;
    }

    const unsigned int syncByte = static_cast<unsigned int>(value) & 0xFFu;
    // The server forwards full bytes for passengers and four bits for foot/driver sync.
    if (passenger) {
        return static_cast<float>(syncByte);
    }

    return syncByte > 98u ? 100.0f : static_cast<float>(((syncByte + 6u) / 7u) * 7u);
}

}  // namespace player_tag

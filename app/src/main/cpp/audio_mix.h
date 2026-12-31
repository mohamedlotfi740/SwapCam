#pragma once
#include <cstdint>

namespace camswap {
inline int16_t mono(int16_t left, int16_t right) {
    return static_cast<int16_t>((static_cast<int32_t>(left) + right) / 2);
}
inline int16_t mix16(int16_t mic, int16_t video) {
    int32_t value = (3 * static_cast<int32_t>(mic) + 2 * static_cast<int32_t>(video)) / 5;
    return static_cast<int16_t>(value < -32768 ? -32768 : (value > 32767 ? 32767 : value));
}
inline float mix_float(float mic, float video) {
    float value = 0.6f * mic + 0.4f * video;
    return value < -1.f ? -1.f : (value > 1.f ? 1.f : value);
}
}

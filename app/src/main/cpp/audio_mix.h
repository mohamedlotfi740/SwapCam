#pragma once
#include <cstdint>
#include <cmath>

namespace camswap {
inline int16_t mono(int16_t left, int16_t right) {
    return static_cast<int16_t>((static_cast<int32_t>(left) + right) / 2);
}
inline int16_t mix16(int16_t mic, int16_t video, int m=60, int v=40) {
    int32_t value = (m * mic + v * video) / (m+v>100 ? m+v : 100);
    return static_cast<int16_t>(value < -32768 ? -32768 : (value > 32767 ? 32767 : value));
}
inline float mix_float(float mic, float video, int m=60, int v=40) {
    if (!std::isfinite(mic)) mic=0;
    float value = (m*mic+v*video)/(m+v>100 ? m+v : 100);
    return value < -1.f ? -1.f : (value > 1.f ? 1.f : value);
}
}

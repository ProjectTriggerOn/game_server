#pragma once

namespace sim {

struct Vec3 {
    float x, y, z;
};

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 v, float s) { return {v.x * s, v.y * s, v.z * s}; }

inline float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float LengthSq(Vec3 v) { return Dot(v, v); }

constexpr float PI = 3.14159265358979323846f;
constexpr float TWO_PI = 6.28318530717958647692f;

namespace detail {

// Cody-Waite split of pi/2. HALF_PI_HI = 3217/2048 has 12 significant bits,
// so qf * HI is exact for |x| <= 1000 rad (|q| <= 637); MID and LO add the rest.
constexpr float HALF_PI_HI = 1.57080078125f;
constexpr float HALF_PI_MID = -4.454454938240815e-06f;
constexpr float HALF_PI_LO = -1.6520118606422329e-13f;
constexpr float TWO_OVER_PI = 0.63661977236758134308f;

inline void SinCos(float x, float& outSin, float& outCos) {
    const float scaled = x * TWO_OVER_PI;
    const int q = static_cast<int>(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
    const float qf = static_cast<float>(q);
    const float r = ((x - qf * HALF_PI_HI) - qf * HALF_PI_MID) -
                    qf * HALF_PI_LO;

    const float s = r * r;
    const float sinR = r + r * s *
        (-0.16666666666666666f +
         s * (0.008333333333333333f +
              s * (-0.0001984126984126984f +
                   s * 2.7557319223985893e-06f)));
    const float cosR = 1.0f + s *
        (-0.5f +
         s * (0.041666666666666664f +
              s * (-0.001388888888888889f +
                   s * 2.48015873015873e-05f)));

    int quadrant = q % 4;
    if (quadrant < 0) {
        quadrant += 4;
    }
    switch (quadrant) {
    case 0: outSin = sinR;  outCos = cosR;  break;
    case 1: outSin = cosR;  outCos = -sinR; break;
    case 2: outSin = -sinR; outCos = -cosR; break;
    default: outSin = -cosR; outCos = sinR; break;
    }
}

} // namespace detail

inline float Sin(float x) {
    float s, c;
    detail::SinCos(x, s, c);
    return s;
}

inline float Cos(float x) {
    float s, c;
    detail::SinCos(x, s, c);
    return c;
}

} // namespace sim

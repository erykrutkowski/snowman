/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

/* The vector functions that recovered ARM64 code calls. They have the names
 * and the meaning of the Arm C Language Extensions, but use plain integers
 * with the same bits: uint64_t for a half of a register and an integer of 128
 * bits for a whole register. Lane zero is in the low bits. */

#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <type_traits>

namespace neon {

using Whole = unsigned __int128;
using Big = __int128;

template<unsigned size> struct Bits;
template<> struct Bits<1> { using Raw = uint8_t; };
template<> struct Bits<2> { using Raw = uint16_t; };
template<> struct Bits<4> { using Raw = uint32_t; };
template<> struct Bits<8> { using Raw = uint64_t; };

template<class T> T get(Whole value, unsigned lane) {
    using U = typename Bits<sizeof(T)>::Raw;
    return std::bit_cast<T>(static_cast<U>(value >> (lane * sizeof(T) * 8)));
}
template<class T, class R, class F> R make(F lane) {
    using U = typename Bits<sizeof(T)>::Raw;
    R result = 0;
    for (unsigned i = 0; i < sizeof(R) / sizeof(T); ++i) {
        result |= static_cast<R>(std::bit_cast<U>(static_cast<T>(lane(i)))) << (i * sizeof(T) * 8);
    }
    return result;
}
template<class T> constexpr unsigned width = sizeof(T) * 8;
template<class T> T saturate(Big value) {
    const Big low = std::numeric_limits<T>::min(), high = std::numeric_limits<T>::max();
    return static_cast<T>(value < low ? low : value > high ? high : value);
}
template<class T> using Wide = std::conditional_t<std::is_same_v<T, float>, double,
    std::conditional_t<sizeof(T) == 1, std::conditional_t<std::is_signed_v<T>, int16_t, uint16_t>,
    std::conditional_t<sizeof(T) == 2, std::conditional_t<std::is_signed_v<T>, int32_t, uint32_t>,
                                       std::conditional_t<std::is_signed_v<T>, int64_t, uint64_t>>>>;
template<class T> using Narrow = std::conditional_t<sizeof(T) == 2, std::conditional_t<std::is_signed_v<T>, int8_t, uint8_t>,
    std::conditional_t<sizeof(T) == 4, std::conditional_t<std::is_signed_v<T>, int16_t, uint16_t>,
                                       std::conditional_t<std::is_signed_v<T>, int32_t, uint32_t>>>;

/** Shift left by the signed number in the low byte. A negative number shifts right. */
template<class T> T shift(T value, int count, bool round, bool limit) {
    if (count < 0) {
        count = -count;
        if (count > 127) return !round && std::is_signed_v<T> && value < T(0) ? T(-1) : T(0);
        return static_cast<T>((static_cast<Big>(value) + (round ? Big(1) << (count - 1) : 0)) >> count);
    }
    if (count >= int(width<T>)) {
        if (!limit || !value) return 0;
        return saturate<T>(value < T(0) ? -(Big(1) << 100) : Big(1) << 100);
    }
    const Big result = static_cast<Big>(static_cast<Whole>(static_cast<Big>(value)) << count);
    return limit ? saturate<T>(result) : static_cast<T>(result);
}
template<class T> T right(Big value, int count, bool round) {
    return static_cast<T>((value + (round ? Big(1) << (count - 1) : 0)) >> count);
}
template<class T> T convert(double value) {
    if (std::isnan(value)) return 0;
    const double high = std::ldexp(1.0, int(width<T>) - std::is_signed_v<T>);
    if (value >= high) return std::numeric_limits<T>::max();
    if (value <= (std::is_signed_v<T> ? -high : 0.0)) return std::numeric_limits<T>::min();
    return static_cast<T>(value);
}
inline double nearest(double value) {
    const double floor = std::floor(value), rest = value - floor;
    if (rest != 0.5) return std::copysign(rest < 0.5 ? floor : floor + 1, value);
    return std::copysign(std::fmod(floor, 2) == 0 ? floor : floor + 1, value);
}
template<class T> T largest(T a, T b) {
    if constexpr (std::is_floating_point_v<T>) if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<T>::quiet_NaN();
    if (a == b) { if constexpr (std::is_floating_point_v<T>) return std::signbit(a) ? b : a; }
    return a > b ? a : b;
}
template<class T> T smallest(T a, T b) {
    if constexpr (std::is_floating_point_v<T>) if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<T>::quiet_NaN();
    if (a == b) { if constexpr (std::is_floating_point_v<T>) return std::signbit(a) ? a : b; }
    return a < b ? a : b;
}
template<class T> T largestNumber(T a, T b) { return std::isnan(a) ? b : std::isnan(b) ? a : largest(a, b); }
template<class T> T smallestNumber(T a, T b) { return std::isnan(a) ? b : std::isnan(b) ? a : smallest(a, b); }
template<class T> T absolute(T a, T b) {
    if constexpr (std::is_floating_point_v<T>) return std::fabs(a - b);
    else return static_cast<T>(a > b ? static_cast<Big>(a) - b : static_cast<Big>(b) - a);
}
template<class T> T doubled(T a, T b, bool round) {
    return saturate<T>((2 * static_cast<Big>(a) * b + (round ? Big(1) << (width<T> - 1) : 0)) >> width<T>);
}
inline float half(uint16_t bits) {
    const int exponent = bits >> 10 & 31, fraction = bits & 1023;
    const float value = exponent == 31 ? (fraction ? NAN : INFINITY) :
        std::ldexp(float(exponent ? fraction | 1024 : fraction), (exponent ? exponent : 1) - 25);
    return bits & 0x8000 ? -value : value;
}
inline uint16_t half(float value) {
    const uint16_t sign = std::signbit(value) ? 0x8000 : 0;
    value = std::fabs(value);
    if (std::isnan(value)) return sign | 0x7e00;
    if (value >= 65520.0f) return sign | 0x7c00;
    int exponent;
    std::frexp(value, &exponent);
    exponent = value == 0 || exponent < -13 ? -13 : exponent;
    return sign + uint16_t(nearest(std::ldexp(value, 11 - exponent))) + ((exponent + 13) << 10);
}

} // namespace neon

#define NEON_SIGNED(M, ...) M(s8, int8_t, __VA_ARGS__) M(s16, int16_t, __VA_ARGS__) M(s32, int32_t, __VA_ARGS__) M(s64, int64_t, __VA_ARGS__)
#define NEON_UNSIGNED(M, ...) M(u8, uint8_t, __VA_ARGS__) M(u16, uint16_t, __VA_ARGS__) M(u32, uint32_t, __VA_ARGS__) M(u64, uint64_t, __VA_ARGS__)
#define NEON_INTEGER(M, ...) NEON_SIGNED(M, __VA_ARGS__) NEON_UNSIGNED(M, __VA_ARGS__)
#define NEON_FLOAT(M, ...) M(f32, float, __VA_ARGS__) M(f64, double, __VA_ARGS__)
#define NEON_NARROW(M, ...) M(s8, int8_t, __VA_ARGS__) M(s16, int16_t, __VA_ARGS__) M(s32, int32_t, __VA_ARGS__) \
    M(u8, uint8_t, __VA_ARGS__) M(u16, uint16_t, __VA_ARGS__) M(u32, uint32_t, __VA_ARGS__)
#define NEON_WIDE(M, ...) M(s16, int16_t, __VA_ARGS__) M(s32, int32_t, __VA_ARGS__) M(s64, int64_t, __VA_ARGS__) \
    M(u16, uint16_t, __VA_ARGS__) M(u32, uint32_t, __VA_ARGS__) M(u64, uint64_t, __VA_ARGS__)

/* Functions of one, two and three halves. The element type is T. */
#define NEON_F1(suffix, type, name, value) inline uint64_t name##_##suffix(uint64_t x) { using T [[maybe_unused]] = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { [[maybe_unused]] const T a = neon::get<T>(x, i); return value; }); }
#define NEON_F2(suffix, type, name, value) inline uint64_t name##_##suffix(uint64_t x, uint64_t y) { using T = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { [[maybe_unused]] const T a = neon::get<T>(x, i), b = neon::get<T>(y, i); return value; }); }
#define NEON_F3(suffix, type, name, value) inline uint64_t name##_##suffix(uint64_t z, uint64_t x, uint64_t y) { using T = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { const T d = neon::get<T>(z, i), a = neon::get<T>(x, i), b = neon::get<T>(y, i); return value; }); }
/* The second operand is one element. */
#define NEON_L2(suffix, type, name, value) NEON_F2(suffix, type, name, value) \
    inline uint64_t name##_lane_##suffix(uint64_t x, uint64_t y, int lane) { using T = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { const T a = neon::get<T>(x, i), b = neon::get<T>(y, lane); return value; }); }
#define NEON_L3(suffix, type, name, value) NEON_F3(suffix, type, name, value) \
    inline uint64_t name##_lane_##suffix(uint64_t z, uint64_t x, uint64_t y, int lane) { using T = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { const T d = neon::get<T>(z, i), a = neon::get<T>(x, i), b = neon::get<T>(y, lane); return value; }); }
/* A shift by an immediate value. */
#define NEON_N1(suffix, type, name, value) inline uint64_t name##_n_##suffix(uint64_t x, int n) { using T = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { const T a = neon::get<T>(x, i); return value; }); }
#define NEON_N2(suffix, type, name, value) inline uint64_t name##_n_##suffix(uint64_t z, uint64_t x, int n) { using T = type; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { const T d = neon::get<T>(z, i), a = neon::get<T>(x, i); return value; }); }
/* Comparisons set all bits of an element. */
#define NEON_C1(suffix, type, name, value) inline uint64_t name##_##suffix(uint64_t x) { using T = type; using U = neon::Bits<sizeof(T)>::Raw; \
    return neon::make<U, uint64_t>([&](unsigned i) -> U { const T a = neon::get<T>(x, i); return value ? U(-1) : U(0); }); }
#define NEON_C2(suffix, type, name, value) inline uint64_t name##_##suffix(uint64_t x, uint64_t y) { using T = type; using U = neon::Bits<sizeof(T)>::Raw; \
    return neon::make<U, uint64_t>([&](unsigned i) -> U { const T a = neon::get<T>(x, i), b = neon::get<T>(y, i); return value ? U(-1) : U(0); }); }
/* Neighboring elements. */
#define NEON_P2(suffix, type, name, value) inline uint64_t name##_##suffix(uint64_t x, uint64_t y) { using T = type; \
    const neon::Whole both = neon::Whole(y) << 64 | x; \
    return neon::make<T, uint64_t>([&](unsigned i) -> T { const T a = neon::get<T>(both, 2 * i), b = neon::get<T>(both, 2 * i + 1); return value; }); }
/* All elements. */
#define NEON_A1(suffix, type, name, value) inline neon::Bits<sizeof(type)>::Raw name##_##suffix(uint64_t x) { using T = type; \
    T a = neon::get<T>(x, 0); for (unsigned i = 1; i < 8 / sizeof(T); ++i) { const T b = neon::get<T>(x, i); a = value; } \
    return std::bit_cast<neon::Bits<sizeof(T)>::Raw>(a); }
/* Results with wide elements. */
#define NEON_W1(suffix, type, name, value) inline neon::Whole name##_##suffix(uint64_t x, int n = 0) { using T = type; using W = neon::Wide<T>; \
    return neon::make<W, neon::Whole>([&](unsigned i) -> W { const W a = neon::get<T>(x, i); return value; }); }
#define NEON_W2(suffix, type, name, value) inline neon::Whole name##_##suffix(uint64_t x, uint64_t y) { using T = type; using W = neon::Wide<T>; \
    return neon::make<W, neon::Whole>([&](unsigned i) -> W { const neon::Big a = neon::get<T>(x, i), b = neon::get<T>(y, i); return value; }); }
#define NEON_X2(suffix, type, name, value) NEON_W2(suffix, type, name, value) \
    inline neon::Whole name##_lane_##suffix(uint64_t x, uint64_t y, int lane) { using T = type; using W = neon::Wide<T>; \
    return neon::make<W, neon::Whole>([&](unsigned i) -> W { const neon::Big a = neon::get<T>(x, i), b = neon::get<T>(y, lane); return value; }); }
#define NEON_X3(suffix, type, name, value) inline neon::Whole name##_##suffix(neon::Whole z, uint64_t x, uint64_t y) { using T = type; using W = neon::Wide<T>; \
    return neon::make<W, neon::Whole>([&](unsigned i) -> W { const neon::Big d = neon::get<W>(z, i), a = neon::get<T>(x, i), b = neon::get<T>(y, i); return value; }); } \
    inline neon::Whole name##_lane_##suffix(neon::Whole z, uint64_t x, uint64_t y, int lane) { using T = type; using W = neon::Wide<T>; \
    return neon::make<W, neon::Whole>([&](unsigned i) -> W { const neon::Big d = neon::get<W>(z, i), a = neon::get<T>(x, i), b = neon::get<T>(y, lane); return value; }); }
#define NEON_WW(suffix, type, name, value) inline neon::Whole name##_##suffix(neon::Whole x, uint64_t y) { using T = type; using W = neon::Wide<T>; \
    return neon::make<W, neon::Whole>([&](unsigned i) -> W { const neon::Big a = neon::get<W>(x, i), b = neon::get<T>(y, i); return value; }); }
/* Results with narrow elements. */
#define NEON_T1(suffix, type, name, result, value) inline uint64_t name##_##suffix(neon::Whole x, int n = 0) { using T = type; using R = result; \
    return neon::make<R, uint64_t>([&](unsigned i) -> R { const neon::Big a = neon::get<T>(x, i); return value; }); }
#define NEON_T2(suffix, type, name, value) inline uint64_t name##_##suffix(neon::Whole x, neon::Whole y) { using T = type; using R = neon::Narrow<T>; \
    return neon::make<R, uint64_t>([&](unsigned i) -> R { const neon::Whole a = neon::get<T>(x, i), b = neon::get<T>(y, i); return R(T(value) >> neon::width<R>); }); }

NEON_UNSIGNED(NEON_F2, vadd, T(a + b)) NEON_FLOAT(NEON_F2, vadd, a + b)
NEON_UNSIGNED(NEON_F2, vsub, T(a - b)) NEON_FLOAT(NEON_F2, vsub, a - b)
NEON_UNSIGNED(NEON_L2, vmul, T(uint64_t(a) * b)) NEON_FLOAT(NEON_L2, vmul, a * b)
NEON_FLOAT(NEON_L2, vmulx, (std::isinf(a) && b == 0) || (a == 0 && std::isinf(b)) ? std::copysign(T(2), std::signbit(a) != std::signbit(b) ? T(-1) : T(1)) : a * b)
NEON_FLOAT(NEON_F2, vdiv, a / b)
NEON_UNSIGNED(NEON_L3, vmla, T(d + uint64_t(a) * b)) NEON_UNSIGNED(NEON_L3, vmls, T(d - uint64_t(a) * b))
NEON_FLOAT(NEON_L3, vfma, std::fma(a, b, d)) NEON_FLOAT(NEON_L3, vfms, std::fma(-a, b, d))
NEON_INTEGER(NEON_F2, vhadd, T((neon::Big(a) + b) >> 1)) NEON_INTEGER(NEON_F2, vrhadd, T((neon::Big(a) + b + 1) >> 1))
NEON_INTEGER(NEON_F2, vhsub, T((neon::Big(a) - b) >> 1))
NEON_INTEGER(NEON_F2, vqadd, neon::saturate<T>(neon::Big(a) + b)) NEON_INTEGER(NEON_F2, vqsub, neon::saturate<T>(neon::Big(a) - b))
NEON_INTEGER(NEON_F2, vmax, neon::largest(a, b)) NEON_FLOAT(NEON_F2, vmax, neon::largest(a, b))
NEON_INTEGER(NEON_F2, vmin, neon::smallest(a, b)) NEON_FLOAT(NEON_F2, vmin, neon::smallest(a, b))
NEON_FLOAT(NEON_F2, vmaxnm, neon::largestNumber(a, b)) NEON_FLOAT(NEON_F2, vminnm, neon::smallestNumber(a, b))
NEON_INTEGER(NEON_F2, vabd, neon::absolute(a, b)) NEON_FLOAT(NEON_F2, vabd, neon::absolute(a, b))
NEON_INTEGER(NEON_F3, vaba, T(d + neon::absolute(a, b)))
NEON_FLOAT(NEON_F2, vrecps, std::fma(-a, b, T(2))) NEON_FLOAT(NEON_F2, vrsqrts, std::fma(-a, b, T(3)) / 2)
NEON_SIGNED(NEON_L2, vqdmulh, neon::doubled(a, b, false)) NEON_SIGNED(NEON_L2, vqrdmulh, neon::doubled(a, b, true))
NEON_SIGNED(NEON_L3, vqrdmlah, neon::saturate<T>(((neon::Big(d) << neon::width<T>) + 2 * neon::Big(a) * b + (neon::Big(1) << (neon::width<T> - 1))) >> neon::width<T>))
NEON_SIGNED(NEON_L3, vqrdmlsh, neon::saturate<T>(((neon::Big(d) << neon::width<T>) - 2 * neon::Big(a) * b + (neon::Big(1) << (neon::width<T> - 1))) >> neon::width<T>))
NEON_INTEGER(NEON_F2, vshl, neon::shift(a, int8_t(b), false, false)) NEON_INTEGER(NEON_F2, vrshl, neon::shift(a, int8_t(b), true, false))
NEON_INTEGER(NEON_F2, vqshl, neon::shift(a, int8_t(b), false, true)) NEON_INTEGER(NEON_F2, vqrshl, neon::shift(a, int8_t(b), true, true))

NEON_INTEGER(NEON_C2, vceq, a == b) NEON_FLOAT(NEON_C2, vceq, a == b) NEON_INTEGER(NEON_C2, vcgt, a > b) NEON_FLOAT(NEON_C2, vcgt, a > b)
NEON_INTEGER(NEON_C2, vcge, a >= b) NEON_FLOAT(NEON_C2, vcge, a >= b) NEON_UNSIGNED(NEON_C2, vtst, (a & b) != 0)
NEON_FLOAT(NEON_C2, vcage, std::fabs(a) >= std::fabs(b)) NEON_FLOAT(NEON_C2, vcagt, std::fabs(a) > std::fabs(b))
NEON_INTEGER(NEON_C1, vceqz, a == 0) NEON_FLOAT(NEON_C1, vceqz, a == 0) NEON_SIGNED(NEON_C1, vcgtz, a > 0) NEON_FLOAT(NEON_C1, vcgtz, a > 0)
NEON_SIGNED(NEON_C1, vcgez, a >= 0) NEON_FLOAT(NEON_C1, vcgez, a >= 0) NEON_SIGNED(NEON_C1, vclez, a <= 0) NEON_FLOAT(NEON_C1, vclez, a <= 0)
NEON_SIGNED(NEON_C1, vcltz, a < 0) NEON_FLOAT(NEON_C1, vcltz, a < 0)

NEON_UNSIGNED(NEON_P2, vpadd, T(a + b)) NEON_FLOAT(NEON_P2, vpadd, a + b)
NEON_INTEGER(NEON_P2, vpmax, neon::largest(a, b)) NEON_FLOAT(NEON_P2, vpmax, neon::largest(a, b))
NEON_INTEGER(NEON_P2, vpmin, neon::smallest(a, b)) NEON_FLOAT(NEON_P2, vpmin, neon::smallest(a, b))
NEON_FLOAT(NEON_P2, vpmaxnm, neon::largestNumber(a, b)) NEON_FLOAT(NEON_P2, vpminnm, neon::smallestNumber(a, b))

NEON_SIGNED(NEON_F1, vabs, T(a < 0 ? -neon::Big(a) : a)) NEON_FLOAT(NEON_F1, vabs, std::fabs(a))
NEON_SIGNED(NEON_F1, vneg, T(-neon::Big(a))) NEON_FLOAT(NEON_F1, vneg, -a)
NEON_SIGNED(NEON_F1, vqabs, neon::saturate<T>(a < 0 ? -neon::Big(a) : a)) NEON_SIGNED(NEON_F1, vqneg, neon::saturate<T>(-neon::Big(a)))
NEON_FLOAT(NEON_F1, vsqrt, std::sqrt(a)) NEON_FLOAT(NEON_F1, vrnd, std::trunc(a)) NEON_FLOAT(NEON_F1, vrndm, std::floor(a))
NEON_FLOAT(NEON_F1, vrndp, std::ceil(a)) NEON_FLOAT(NEON_F1, vrnda, std::round(a)) NEON_FLOAT(NEON_F1, vrndn, neon::nearest(a))
NEON_FLOAT(NEON_F1, vrndx, neon::nearest(a)) NEON_FLOAT(NEON_F1, vrndi, neon::nearest(a))
NEON_UNSIGNED(NEON_F1, vclz, std::countl_zero(a)) NEON_SIGNED(NEON_F1, vcls, std::countl_zero(std::make_unsigned_t<T>(a < 0 ? ~a : a)) - 1)
NEON_F1(u8, uint8_t, vcnt, std::popcount(a))
NEON_F1(u8, uint8_t, vrbit, T((a * 0x0202020202ULL & 0x010884422010ULL) % 1023))
NEON_SIGNED(NEON_F2, vuqadd, neon::saturate<T>(neon::Big(a) + std::make_unsigned_t<T>(b)))
NEON_UNSIGNED(NEON_F2, vsqadd, neon::saturate<T>(neon::Big(a) + std::make_signed_t<T>(b)))
/* The order of the elements inside a block of 16, 32 or 64 bits. */
#define NEON_REVERSE(suffix, type, bits) inline uint64_t vrev##bits##_##suffix(uint64_t x) { \
    return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(x, i ^ (bits / neon::width<type> - 1)); }); }
NEON_REVERSE(u8, uint8_t, 16) NEON_REVERSE(u8, uint8_t, 32) NEON_REVERSE(u16, uint16_t, 32)
NEON_REVERSE(u8, uint8_t, 64) NEON_REVERSE(u16, uint16_t, 64) NEON_REVERSE(u32, uint32_t, 64)

NEON_UNSIGNED(NEON_N1, vshl, neon::shift(a, n, false, false)) NEON_INTEGER(NEON_N1, vshr, neon::right<T>(a, n, false))
NEON_INTEGER(NEON_N1, vrshr, neon::right<T>(a, n, true)) NEON_INTEGER(NEON_N1, vqshl, neon::shift(a, n, false, true))
NEON_SIGNED(NEON_N1, vqshlu, T(a < 0 ? 0 : neon::shift(std::make_unsigned_t<T>(a), n, false, true)))
NEON_INTEGER(NEON_N2, vsra, T(d + neon::right<T>(a, n, false))) NEON_INTEGER(NEON_N2, vrsra, T(d + neon::right<T>(a, n, true)))
NEON_UNSIGNED(NEON_N2, vsri, n == int(neon::width<T>) ? d : T((d & ~(T(-1) >> n)) | a >> n))
NEON_UNSIGNED(NEON_N2, vsli, T((d & ~(T(-1) << n)) | T(a << n)))

NEON_UNSIGNED(NEON_A1, vaddv, T(a + b)) NEON_INTEGER(NEON_A1, vmaxv, neon::largest(a, b)) NEON_INTEGER(NEON_A1, vminv, neon::smallest(a, b))
NEON_FLOAT(NEON_A1, vmaxv, neon::largest(a, b)) NEON_FLOAT(NEON_A1, vminv, neon::smallest(a, b))
NEON_FLOAT(NEON_A1, vmaxnmv, neon::largestNumber(a, b)) NEON_FLOAT(NEON_A1, vminnmv, neon::smallestNumber(a, b))
#define NEON_LONG_SUM(suffix, type, unused) \
    inline neon::Bits<2 * sizeof(type)>::Raw vaddlv_##suffix(uint64_t x) { neon::Big sum = 0; \
        for (unsigned i = 0; i < 8 / sizeof(type); ++i) sum += neon::get<type>(x, i); return sum; } \
    inline uint64_t vpaddl_##suffix(uint64_t x) { using W = neon::Wide<type>; \
        return neon::make<W, uint64_t>([&](unsigned i) { return W(W(neon::get<type>(x, 2 * i)) + W(neon::get<type>(x, 2 * i + 1))); }); } \
    inline uint64_t vpadal_##suffix(uint64_t d, uint64_t x) { using W = neon::Wide<type>; \
        return neon::make<W, uint64_t>([&](unsigned i) { return W(neon::get<W>(d, i) + neon::get<W>(vpaddl_##suffix(x), i)); }); }
NEON_NARROW(NEON_LONG_SUM, )
#define NEON_DOT(suffix, type, wide) inline uint64_t vdot_##suffix(uint64_t d, uint64_t x, uint64_t y) { \
    return neon::make<wide, uint64_t>([&](unsigned i) { wide sum = neon::get<wide>(d, i); \
        for (unsigned k = 4 * i; k < 4 * i + 4; ++k) sum += wide(neon::get<type>(x, k)) * neon::get<type>(y, k); return sum; }); } \
    inline uint64_t vdot_lane_##suffix(uint64_t d, uint64_t x, uint64_t y, int lane) { \
        const uint64_t group = neon::get<uint32_t>(y, lane); return vdot_##suffix(d, x, group << 32 | group); }
NEON_DOT(u32, uint8_t, uint32_t) NEON_DOT(s32, int8_t, int32_t)

NEON_NARROW(NEON_W1, vmovl, a) NEON_NARROW(NEON_W1, vshll_n, neon::shift(a, n, false, false))
NEON_NARROW(NEON_W2, vaddl, W(a + b)) NEON_NARROW(NEON_W2, vsubl, W(a - b)) NEON_NARROW(NEON_W2, vabdl, W(a > b ? a - b : b - a))
NEON_NARROW(NEON_X2, vmull, W(a * b)) NEON_NARROW(NEON_X3, vmlal, W(d + a * b)) NEON_NARROW(NEON_X3, vmlsl, W(d - a * b))
NEON_NARROW(NEON_X3, vabal, W(d + (a > b ? a - b : b - a)))
NEON_NARROW(NEON_X2, vqdmull, neon::saturate<W>(2 * a * b))
NEON_NARROW(NEON_X3, vqdmlal, neon::saturate<W>(d + neon::saturate<W>(2 * a * b)))
NEON_NARROW(NEON_X3, vqdmlsl, neon::saturate<W>(d - neon::saturate<W>(2 * a * b)))
NEON_NARROW(NEON_WW, vaddw, W(a + b)) NEON_NARROW(NEON_WW, vsubw, W(a - b))
NEON_WIDE(NEON_T1, vmovn, neon::Narrow<T>, R(a)) NEON_WIDE(NEON_T1, vshrn_n, neon::Narrow<T>, R(a >> n))
NEON_WIDE(NEON_T1, vrshrn_n, neon::Narrow<T>, neon::right<R>(a, n, true)) NEON_WIDE(NEON_T1, vqmovn, neon::Narrow<T>, neon::saturate<R>(a))
NEON_WIDE(NEON_T1, vqmovun, std::make_unsigned_t<neon::Narrow<T>>, neon::saturate<R>(a))
NEON_WIDE(NEON_T1, vqshrn_n, neon::Narrow<T>, neon::saturate<R>(a >> n))
NEON_WIDE(NEON_T1, vqrshrn_n, neon::Narrow<T>, neon::saturate<R>(neon::right<neon::Big>(a, n, true)))
NEON_WIDE(NEON_T1, vqshrun_n, std::make_unsigned_t<neon::Narrow<T>>, neon::saturate<R>(a >> n))
NEON_WIDE(NEON_T1, vqrshrun_n, std::make_unsigned_t<neon::Narrow<T>>, neon::saturate<R>(neon::right<neon::Big>(a, n, true)))
NEON_WIDE(NEON_T2, vaddhn, a + b) NEON_WIDE(NEON_T2, vsubhn, a - b)
NEON_WIDE(NEON_T2, vraddhn, a + b + (neon::Whole(1) << (neon::width<R> - 1))) NEON_WIDE(NEON_T2, vrsubhn, a - b + (neon::Whole(1) << (neon::width<R> - 1)))

/* Conversions between numbers and integers, also with a fixed point. */
#define NEON_TO_INTEGER(name, round) \
    inline uint64_t name##_s32_f32(uint64_t x) { return neon::make<int32_t, uint64_t>([&](unsigned i) { return neon::convert<int32_t>(round(neon::get<float>(x, i))); }); } \
    inline uint64_t name##_u32_f32(uint64_t x) { return neon::make<uint32_t, uint64_t>([&](unsigned i) { return neon::convert<uint32_t>(round(neon::get<float>(x, i))); }); } \
    inline uint64_t name##_s64_f64(uint64_t x) { return neon::convert<int64_t>(round(std::bit_cast<double>(x))); } \
    inline uint64_t name##_u64_f64(uint64_t x) { return neon::convert<uint64_t>(round(std::bit_cast<double>(x))); }
NEON_TO_INTEGER(vcvt, std::trunc) NEON_TO_INTEGER(vcvtm, std::floor) NEON_TO_INTEGER(vcvtp, std::ceil)
NEON_TO_INTEGER(vcvta, std::round) NEON_TO_INTEGER(vcvtn, neon::nearest)
#define NEON_FIXED(integer, itype, real, rtype) \
    inline uint64_t vcvt_n_##integer##_##real(uint64_t x, int n) { return neon::make<itype, uint64_t>([&](unsigned i) { \
        return neon::convert<itype>(std::trunc(std::ldexp(double(neon::get<rtype>(x, i)), n))); }); } \
    inline uint64_t vcvt_n_##real##_##integer(uint64_t x, int n) { return neon::make<rtype, uint64_t>([&](unsigned i) { \
        return std::ldexp(static_cast<rtype>(neon::get<itype>(x, i)), -n); }); } \
    inline uint64_t vcvt_##real##_##integer(uint64_t x) { return vcvt_n_##real##_##integer(x, 0); }
NEON_FIXED(s32, int32_t, f32, float) NEON_FIXED(u32, uint32_t, f32, float) NEON_FIXED(s64, int64_t, f64, double) NEON_FIXED(u64, uint64_t, f64, double)
inline uint64_t vcvt_f32_f64(neon::Whole x) { return neon::make<float, uint64_t>([&](unsigned i) { return float(neon::get<double>(x, i)); }); }
inline neon::Whole vcvt_f64_f32(uint64_t x) { return neon::make<double, neon::Whole>([&](unsigned i) { return double(neon::get<float>(x, i)); }); }
inline neon::Whole vcvt_f32_f16(uint64_t x) { return neon::make<float, neon::Whole>([&](unsigned i) { return neon::half(neon::get<uint16_t>(x, i)); }); }
inline uint64_t vcvt_f16_f32(neon::Whole x) { return neon::make<uint16_t, uint64_t>([&](unsigned i) { return neon::half(neon::get<float>(x, i)); }); }

/* Whole registers. */
#define NEON_COMBINE(suffix, type, unused) \
    inline neon::Whole vcombine_##suffix(uint64_t low, uint64_t high) { return neon::Whole(high) << 64 | low; } \
    inline uint64_t vget_low_##suffix(neon::Whole x) { return uint64_t(x); } \
    inline uint64_t vget_high_##suffix(neon::Whole x) { return uint64_t(x >> 64); }
NEON_INTEGER(NEON_COMBINE, ) NEON_FLOAT(NEON_COMBINE, )

/* Permutations. */
#define NEON_PERMUTE(suffix, type, unused) \
    inline uint64_t vuzp1_##suffix(uint64_t x, uint64_t y) { return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(vcombine_##suffix(x, y), 2 * i); }); } \
    inline uint64_t vuzp2_##suffix(uint64_t x, uint64_t y) { return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(vcombine_##suffix(x, y), 2 * i + 1); }); } \
    inline uint64_t vzip1_##suffix(uint64_t x, uint64_t y) { return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(i % 2 ? y : x, i / 2); }); } \
    inline uint64_t vzip2_##suffix(uint64_t x, uint64_t y) { return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(i % 2 ? y : x, i / 2 + 4 / sizeof(type)); }); } \
    inline uint64_t vtrn1_##suffix(uint64_t x, uint64_t y) { return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(i % 2 ? y : x, i & ~1u); }); } \
    inline uint64_t vtrn2_##suffix(uint64_t x, uint64_t y) { return neon::make<type, uint64_t>([&](unsigned i) { return neon::get<type>(i % 2 ? y : x, i | 1); }); } \
    template<int members> uint64_t deinterleave_##suffix(const uint64_t (&words)[members], int member) { type memory[members * 8 / sizeof(type)]; \
        std::memcpy(memory, words, sizeof memory); return neon::make<type, uint64_t>([&](unsigned i) { return memory[i * members + member]; }); } \
    template<int members> uint64_t interleave_##suffix(const uint64_t (&halves)[members], int word) { \
        return neon::make<type, uint64_t>([&](unsigned i) { const unsigned k = word * 8 / sizeof(type) + i; return neon::get<type>(halves[k % members], k / members); }); } \
    inline uint64_t __deinterleave3_##suffix(uint64_t a, uint64_t b, uint64_t c, int i) { return deinterleave_##suffix<3>({a, b, c}, i); } \
    inline uint64_t __deinterleave4_##suffix(uint64_t a, uint64_t b, uint64_t c, uint64_t d, int i) { return deinterleave_##suffix<4>({a, b, c, d}, i); } \
    inline uint64_t __interleave3_##suffix(uint64_t a, uint64_t b, uint64_t c, int i) { return interleave_##suffix<3>({a, b, c}, i); } \
    inline uint64_t __interleave4_##suffix(uint64_t a, uint64_t b, uint64_t c, uint64_t d, int i) { return interleave_##suffix<4>({a, b, c, d}, i); }
NEON_UNSIGNED(NEON_PERMUTE, )
namespace neon {
template<class... Tables> uint64_t look(uint64_t other, uint64_t index, Tables... tables) {
    const Whole all[] = {tables...};
    return make<uint8_t, uint64_t>([&](unsigned i) {
        const unsigned position = get<uint8_t>(index, i);
        return position < sizeof all ? get<uint8_t>(all[position / 16], position % 16) : get<uint8_t>(other, i);
    });
}
} // namespace neon
inline uint64_t vqtbl1_u8(neon::Whole a, uint64_t i) { return neon::look(0, i, a); }
inline uint64_t vqtbl2_u8(neon::Whole a, neon::Whole b, uint64_t i) { return neon::look(0, i, a, b); }
inline uint64_t vqtbl3_u8(neon::Whole a, neon::Whole b, neon::Whole c, uint64_t i) { return neon::look(0, i, a, b, c); }
inline uint64_t vqtbl4_u8(neon::Whole a, neon::Whole b, neon::Whole c, neon::Whole d, uint64_t i) { return neon::look(0, i, a, b, c, d); }
inline uint64_t vqtbx1_u8(uint64_t o, neon::Whole a, uint64_t i) { return neon::look(o, i, a); }
inline uint64_t vqtbx2_u8(uint64_t o, neon::Whole a, neon::Whole b, uint64_t i) { return neon::look(o, i, a, b); }
inline uint64_t vqtbx3_u8(uint64_t o, neon::Whole a, neon::Whole b, neon::Whole c, uint64_t i) { return neon::look(o, i, a, b, c); }
inline uint64_t vqtbx4_u8(uint64_t o, neon::Whole a, neon::Whole b, neon::Whole c, neon::Whole d, uint64_t i) { return neon::look(o, i, a, b, c, d); }

/* Polynomials over GF(2). */
inline neon::Whole vmull_p64(uint64_t x, uint64_t y) {
    neon::Whole result = 0;
    for (unsigned i = 0; i < 64; ++i) if (y >> i & 1) result ^= neon::Whole(x) << i;
    return result;
}
inline neon::Whole vmull_p8(uint64_t x, uint64_t y) {
    return neon::make<uint16_t, neon::Whole>([&](unsigned i) { return uint16_t(vmull_p64(neon::get<uint8_t>(x, i), neon::get<uint8_t>(y, i))); });
}
inline uint64_t vmul_p8(uint64_t x, uint64_t y) {
    return neon::make<uint8_t, uint64_t>([&](unsigned i) { return uint8_t(vmull_p64(neon::get<uint8_t>(x, i), neon::get<uint8_t>(y, i))); });
}

/* Checksums. The polynomials are reflected. */
namespace neon {
template<class T> uint32_t checksum(uint32_t value, T data, uint32_t polynomial) {
    for (unsigned i = 0; i < width<T>; ++i, data >>= 1) value = value >> 1 ^ ((value ^ uint32_t(data)) & 1 ? polynomial : 0);
    return value;
}
} // namespace neon
inline uint32_t __crc32b(uint32_t c, uint8_t d) { return neon::checksum<uint8_t>(c, d, 0xedb88320); }
inline uint32_t __crc32h(uint32_t c, uint16_t d) { return neon::checksum<uint16_t>(c, d, 0xedb88320); }
inline uint32_t __crc32w(uint32_t c, uint32_t d) { return neon::checksum<uint32_t>(c, d, 0xedb88320); }
inline uint32_t __crc32d(uint32_t c, uint64_t d) { return neon::checksum<uint64_t>(c, d, 0xedb88320); }
inline uint32_t __crc32cb(uint32_t c, uint8_t d) { return neon::checksum<uint8_t>(c, d, 0x82f63b78); }
inline uint32_t __crc32ch(uint32_t c, uint16_t d) { return neon::checksum<uint16_t>(c, d, 0x82f63b78); }
inline uint32_t __crc32cw(uint32_t c, uint32_t d) { return neon::checksum<uint32_t>(c, d, 0x82f63b78); }
inline uint32_t __crc32cd(uint32_t c, uint64_t d) { return neon::checksum<uint64_t>(c, d, 0x82f63b78); }

/* Functions of C23 that older libraries lack. */
#define roundeven neon::nearest
#define fmaximum neon::largest<double>
#define fminimum neon::smallest<double>
#define roundevenf(value) float(neon::nearest(value))
#define fmaximumf neon::largest<float>
#define fminimumf neon::smallest<float>

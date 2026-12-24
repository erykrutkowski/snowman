/* Only the fixed examples and their generated C++ run on the build host. */
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <type_traits>

// Clang has the bit-reversal builtins. Older host GCC versions need a shim.
template<class T> static T reverse_each_bit(T in) {
    T out = 0;
    for (unsigned i = 0; i < sizeof(T) * 8; ++i) {
        out = (out << 1) | (in & 1);
        in >>= 1;
    }
    return out;
}
#if !__has_builtin(__builtin_bitreverse32)
#define __builtin_bitreverse32(x) reverse_each_bit<uint32_t>(x)
#endif
#if !__has_builtin(__builtin_bitreverse64)
#define __builtin_bitreverse64(x) reverse_each_bit<uint64_t>(x)
#endif

namespace original {
#include "arm_numeric.c"
}
namespace recovered {
using int1_t = bool;
using uint1_t = bool;
#ifdef TEST_A64
using int128_t = __int128_t;
using uint128_t = __uint128_t;
#endif
#include "numeric.cpp"
}

static void check(const char *what, uint64_t expected, uint64_t actual) {
    if (expected != actual) {
        std::fprintf(stderr, "%s expected 0x%llx, got 0x%llx\n", what,
                     (unsigned long long)expected, (unsigned long long)actual);
        std::exit(1);
    }
}

static void integers(uint64_t a, uint64_t b) {
    uint32_t x = a, y = b;
#define WORD(expr) check(#expr, uint32_t(original::expr), uint32_t(recovered::expr))
    WORD(swap_bytes(x));
    WORD(swap_short(x));
    WORD(swap_signed(x));
    WORD(swap_pairs(x));
    WORD(trailing(x));
    WORD(reverse_bits(x));
    WORD(insert_field(x, y));
    WORD(clear_field(x));
    WORD(add_u8(x, y));
    WORD(add_u16(x, y));
    WORD(add_s8(x, y));
    WORD(add_s16(x, y));
    WORD(tenth(x));
    WORD(below(x, y));
    WORD(below_byte(x, y));
    WORD(between(x, y));
#undef WORD
    // Neither undefined operation may be evaluated by the reference C.
    uint32_t result = !y ? 0 : (x == 0x80000000 && y == UINT32_MAX) ? x :
        uint32_t(original::signed_quotient(int32_t(x), int32_t(y)));
    check("signed_quotient", result, uint32_t(recovered::signed_quotient(int32_t(x), int32_t(y))));
    check("quotient", y ? original::quotient(x, y) : 0, uint32_t(recovered::quotient(x, y)));
    check("umod", y ? original::umod(x, y) : x, uint32_t(recovered::umod(x, y)));
#ifdef TEST_A64
#define WIDE(expr) check(#expr, original::expr, recovered::expr)
    WIDE(swap_wide(a));
    WIDE(widen_product(x));
    WIDE(widen_signed(int32_t(x)));
    WIDE(below_wide(int64_t(a)));
    WIDE(sign_bits(int32_t(x)));
    WIDE(wide_sign_bits(int64_t(a)));
    WIDE(trailing_wide(a));
    WIDE(reverse_wide(a));
    WIDE(tenth_wide(a));
    WIDE(swap_pairs_wide(a));
    WIDE(high_unsigned(a, b));
    WIDE(high_signed(int64_t(a), int64_t(b)));
#undef WIDE
    check("d_shl", a << 63, recovered::d_shl(a));
    check("d_sshr", uint64_t(int64_t(a) >> 11), recovered::d_sshr(a));
    check("d_ushr", a >> 9, recovered::d_ushr(a));
    check("d_sign", a >> 63 ? UINT64_MAX : 0, recovered::d_sign(a));
    check("d_add", a + b, recovered::d_add(a, b));
    check("d_sub", b - a, recovered::d_sub(a, b));
    check("d_ssra", a + uint64_t(int64_t(b) >> 13), recovered::d_ssra(a, b));
    check("d_usra", a + (b >> 7), recovered::d_usra(a, b));
    check("d_mask", UINT64_C(0xff0000ff00ff00ff), recovered::d_mask());
    // Reinterpret all bits, including the payload of a signaling NaN.
    check("word_as_float", x, std::bit_cast<uint32_t>(recovered::word_as_float(x)));
    check("float_as_word", x, recovered::float_as_word(std::bit_cast<float>(x)));
    check("wide_as_double", a, std::bit_cast<uint64_t>(recovered::wide_as_double(a)));
    check("double_as_wide", a, recovered::double_as_wide(std::bit_cast<double>(a)));
    check("negate_f", std::bit_cast<uint32_t>(original::negate_f(std::bit_cast<float>(x))),
          std::bit_cast<uint32_t>(recovered::negate_f(std::bit_cast<float>(x))));
#endif
    check("from_signed", std::bit_cast<uint32_t>(original::from_signed(int32_t(x))),
          std::bit_cast<uint32_t>(recovered::from_signed(int32_t(x))));
    check("from_unsigned", std::bit_cast<uint32_t>(original::from_unsigned(x)),
          std::bit_cast<uint32_t>(recovered::from_unsigned(x)));
}

template<class T> static void floating(const char *what, T expected, T actual) {
    // NaN propagation may select different payloads. Compare all other
    // results bit for bit, including both signs of zero and infinity.
    if (std::isnan(expected) && std::isnan(actual)) return;
    using Bits = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
    check(what, std::bit_cast<Bits>(expected), std::bit_cast<Bits>(actual));
}

// Compare the machine result even where the source C cast is undefined.
// Truncate independently before clipping against the integer endpoints.
template<class T> static T expectedInteger(long double value) {
    if (std::isnan(value)) return 0;
    value = std::trunc(value);
    if (value >= std::numeric_limits<T>::max()) return std::numeric_limits<T>::max();
    if (value <= std::numeric_limits<T>::lowest()) return std::numeric_limits<T>::lowest();
    return static_cast<T>(value);
}

static void conversions(double a) {
    float x = a;
#define CONVERT(type, expr, input) check(#expr, expectedInteger<type>(input), type(recovered::expr(input)))
    CONVERT(int32_t, to_signed_f, x);
    CONVERT(uint32_t, to_unsigned_f, x);
    CONVERT(int32_t, to_signed_d, a);
    CONVERT(uint32_t, to_unsigned_d, a);
#ifdef TEST_A64
    CONVERT(int64_t, to_long_f, x);
    CONVERT(uint64_t, to_wide_f, x);
    CONVERT(int64_t, to_long_d, a);
    CONVERT(uint64_t, to_wide_d, a);
    // Derive each direction from the signed fraction, independently of
    // the floor, ceil and round functions used in the generated source.
#define DIRECTIONS(type, suffix, arg) do { \
    const long double v = arg; \
    const long double whole = std::trunc(v); \
    const long double fraction = std::isfinite(v) ? v - whole : 0; \
    check("floor_" #suffix, expectedInteger<type>(whole - (fraction < 0)), \
          type(recovered::floor_##suffix(arg))); \
    check("ceil_" #suffix, expectedInteger<type>(whole + (fraction > 0)), \
          type(recovered::ceil_##suffix(arg))); \
    check("round_" #suffix, expectedInteger<type>(whole + (fraction >= 0.5L) - (fraction <= -0.5L)), \
          type(recovered::round_##suffix(arg))); \
} while (false)
    DIRECTIONS(int32_t, i32_f, x);
    DIRECTIONS(uint32_t, u32_f, x);
    DIRECTIONS(int64_t, i64_f, x);
    DIRECTIONS(uint64_t, u64_f, x);
    DIRECTIONS(int32_t, i32_d, a);
    DIRECTIONS(uint32_t, u32_d, a);
    DIRECTIONS(int64_t, i64_d, a);
    DIRECTIONS(uint64_t, u64_d, a);
#undef DIRECTIONS
#endif
#undef CONVERT
}

static void scalars(double a, double b, double c) {
    float x = a, y = b, z = c;
    conversions(a);
#define FP(expr) floating(#expr, original::expr, recovered::expr)
    FP(add_f(x, y));
    FP(sub_f(x, y));
    FP(mul_f(x, y));
    FP(div_f(x, y));
    FP(root_f(x));
    FP(scale_f(x));
    FP(offset_f(x));
    FP(affine_f(x, y, z));
    FP(add_d(a, b));
    FP(pass_d(a));
    FP(diff_d(a, b, c));
    FP(widen(x));
    FP(narrow(a));
#ifdef TEST_A64
    FP(floor_f(x));
    FP(floor_d(a));
    FP(ceil_f(x));
    FP(ceil_d(a));
    FP(trunc_f(x));
    FP(trunc_d(a));
    FP(round_f(x));
    FP(round_d(a));
    FP(abs_f(x));
    FP(choose_f(x, y));
    FP(fused_f(x, y, z));
    FP(fused_sub(a, b, c));
    FP(fused_neg(a, b, c));
    FP(fused_diff(a, b, c));
    float values[] = {x, y, z};
    for (int i = -1; i <= 1; ++i) FP(index_f(values + 1, i));
#endif
#undef FP
#define PRED(expr) check(#expr, original::expr, recovered::expr)
    PRED(below_f(x, y));
    PRED(above_f(x, y));
    PRED(le_f(x, y));
    PRED(equal_zero(x));
#ifdef TEST_A64
    PRED(range_f(x, y));
    PRED(between_d(a, b, c));
    PRED(positive_f(x, y, z));
#endif
#undef PRED
}

int main() {
    const uint64_t words[] = {0, 1, 2, 3, 10, 31, 32, 63, 64, 0x80, 0x7fffffff, 0x80000000,
        UINT32_MAX, INT64_MAX, uint64_t(1) << 63, UINT64_MAX, 0x0123456789abcdefULL};
    for (auto a : words) for (auto b : words) integers(a, b);
    const double values[] = {0., -0., 1., -1., 2.5, -127.25, 0x1p-149, 0x1p-1074,
        0x1.fffffep127, 0x1.000002p0, 0x1.fffffcp-1, INFINITY, -INFINITY, NAN};
    for (double a : values) for (double b : values) for (double c : values) scalars(a, b, c);
    scalars(1. + 0x1p-52, 1. - 0x1p-52, 1.);
    for (double tie : {-2.5, -1.5, -0.5, 0.5, 1.5, 2.5}) {
        scalars(tie, 1., 1.);
        scalars(std::nextafter(tie, -INFINITY), 1., 1.);
        scalars(std::nextafter(tie, INFINITY), 1., 1.);
        scalars(std::nextafter(float(tie), -INFINITY), 1., 1.);
        scalars(std::nextafter(float(tie), INFINITY), 1., 1.);
    }
    const double limits[] = {-0x1p63, -0x1p31, -1., 0., 1., 0x1p31, 0x1p32, 0x1p63, 0x1p64};
    for (double limit : limits) {
        conversions(limit);
        conversions(std::nextafter(limit, -INFINITY));
        conversions(std::nextafter(limit, INFINITY));
        conversions(std::nextafter(float(limit), -INFINITY));
        conversions(std::nextafter(float(limit), INFINITY));
    }
    uint64_t state = 0x1968ae927361d045ULL;
    auto next = [&]() { return state = state * 6364136223846793005ULL + 1; };
    for (unsigned i = 0; i < 4096; ++i) {
        auto a = next(), b = next(), c = next();
        integers(a, b);
        scalars(std::bit_cast<float>(uint32_t(a)), std::bit_cast<float>(uint32_t(b)),
                std::bit_cast<float>(uint32_t(c)));
    }
}

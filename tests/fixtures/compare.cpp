#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <limits>

using uint1_t = bool;
using int1_t = bool;
using int128_t = __int128;
using uint128_t = unsigned __int128;
#include "folding.cpp"
#include "lanes.cpp"

namespace source {
#include "scalar_sse.cpp"
}
namespace recovered {
#include "recovered_sse.cpp"
}

template<class T> static bool equal_fp(T a, T b) {
    return (std::isnan(a) && std::isnan(b)) || !std::memcmp(&a, &b, sizeof(T));
}

static bool compare_fp(double a, double b) {
    const float x = a, y = b;
#define SAME(expr) equal_fp(source::expr, recovered::expr)
    return SAME(plus_f(x, y)) && SAME(plus_d(a, b)) &&
           SAME(minus_f(x, y)) && SAME(minus_d(a, b)) &&
           SAME(times_f(x, y)) && SAME(times_d(a, b)) &&
           SAME(ratio_f(x, y)) && SAME(ratio_d(a, b)) &&
           SAME(root_f(x)) && SAME(root_d(a)) && SAME(to_f(a)) && SAME(to_d(x));
#undef SAME
}

extern "C" {
unsigned long ref_masked(unsigned long);
unsigned long ref_bounded(unsigned long);
unsigned long ref_rotate_fields(unsigned long);
unsigned long ref_combine(unsigned long, unsigned long);
unsigned long ref_below(long);
unsigned long ref_widen(unsigned);
unsigned long ref_read_high();
unsigned long ref_extract_byte(unsigned long);
unsigned long ref_extract_bit(unsigned long);
unsigned long ref_clear_high(unsigned long);
unsigned long ref_vector_roundtrip();
unsigned long ref_scalar_single(unsigned long);
unsigned long ref_scalar_double(unsigned long);
unsigned long ref_sub_one(unsigned long, unsigned long);
unsigned long ref_add_one(unsigned long, unsigned long);
unsigned long ref_borrow_out(unsigned long, unsigned long);
unsigned long ref_carry_out(unsigned long, unsigned long);
unsigned long ref_sub_equal(unsigned long, unsigned long);
unsigned long ref_add_overflow(unsigned long, unsigned long);
unsigned long ref_sub_overflow(unsigned long, unsigned long);
unsigned long ref_high_signed(unsigned long, unsigned long);
unsigned long ref_high_unsigned(unsigned long, unsigned long);
unsigned long ref_low_signed(unsigned long, unsigned long);
unsigned long ref_low_unsigned(unsigned long, unsigned long);
unsigned long ref_square_high(unsigned long);
unsigned long ref_overflow_product(unsigned long, unsigned long);
unsigned long ref_carry_product(unsigned long, unsigned long);
unsigned long ref_high_signed32(unsigned long, unsigned long);
unsigned long ref_high_unsigned32(unsigned long, unsigned long);
unsigned long ref_high_signed16(unsigned long, unsigned long);
unsigned long ref_high_unsigned16(unsigned long, unsigned long);
unsigned long ref_low_signed16(unsigned long, unsigned long);
unsigned long ref_low_unsigned16(unsigned long, unsigned long);
unsigned long ref_signed_byte(unsigned long, unsigned long);
unsigned long ref_unsigned_byte(unsigned long, unsigned long);
unsigned long ref_overflow_byte(unsigned long, unsigned long);
unsigned long ref_carry_byte(unsigned long, unsigned long);
unsigned long ref_both_signed(unsigned long, unsigned long);
unsigned long ref_both_unsigned(unsigned long, unsigned long);
unsigned long ref_reverse_wide(unsigned long);
unsigned long ref_reverse_word(unsigned long);
}

// An optimizer can erase the only use of an argument. Both forms are legitimate.
template<class R> R evaluate(R (*fn)(), uint64_t) { return fn(); }
template<class R, class A> R evaluate(R (*fn)(A), uint64_t value) { return fn(value); }

static bool compare(uint64_t a, uint64_t b) {
    if (uint64_t(evaluate(masked, a)) != ref_masked(a) ||
        uint64_t(evaluate(bounded, a)) != ref_bounded(a) ||
        uint64_t(rotate_fields(a)) != ref_rotate_fields(a) ||
        uint64_t(extract_byte(a)) != ref_extract_byte(a) ||
        uint64_t(extract_bit(a)) != ref_extract_bit(a) ||
        uint64_t(clear_high(a)) != ref_clear_high(a) ||
        uint64_t(scalar_single(a)) != ref_scalar_single(a) ||
        uint64_t(scalar_double(a)) != ref_scalar_double(a) ||
        uint64_t(sub_one(a, b)) != ref_sub_one(a, b) ||
        uint64_t(add_one(a, b)) != ref_add_one(a, b) ||
        uint64_t(borrow_out(a, b)) != ref_borrow_out(a, b) ||
        uint64_t(carry_out(a, b)) != ref_carry_out(a, b) ||
        uint64_t(sub_equal(a, b)) != ref_sub_equal(a, b) ||
        uint64_t(add_overflow(a, b)) != ref_add_overflow(a, b) ||
        uint64_t(sub_overflow(a, b)) != ref_sub_overflow(a, b) ||
        uint64_t(high_signed(a, b)) != ref_high_signed(a, b) ||
        uint64_t(high_unsigned(a, b)) != ref_high_unsigned(a, b) ||
        uint64_t(low_signed(a, b)) != ref_low_signed(a, b) ||
        uint64_t(low_unsigned(a, b)) != ref_low_unsigned(a, b) ||
        uint64_t(square_high(a)) != ref_square_high(a) ||
        uint64_t(overflow_product(a, b)) != ref_overflow_product(a, b) ||
        uint64_t(carry_product(a, b)) != ref_carry_product(a, b) ||
        uint64_t(high_signed32(a, b)) != ref_high_signed32(a, b) ||
        uint64_t(high_unsigned32(a, b)) != ref_high_unsigned32(a, b) ||
        uint64_t(high_signed16(a, b)) != ref_high_signed16(a, b) ||
        uint64_t(high_unsigned16(a, b)) != ref_high_unsigned16(a, b) ||
        uint64_t(low_signed16(a, b)) != ref_low_signed16(a, b) ||
        uint64_t(low_unsigned16(a, b)) != ref_low_unsigned16(a, b) ||
        uint64_t(signed_byte(a, b)) != ref_signed_byte(a, b) ||
        uint64_t(unsigned_byte(a, b)) != ref_unsigned_byte(a, b) ||
        uint64_t(overflow_byte(a, b)) != ref_overflow_byte(a, b) ||
        uint64_t(carry_byte(a, b)) != ref_carry_byte(a, b) ||
        uint64_t(both_signed(a, b)) != ref_both_signed(a, b) ||
        uint64_t(both_unsigned(a, b)) != ref_both_unsigned(a, b) ||
        uint64_t(reverse_wide(a)) != ref_reverse_wide(a) ||
        uint64_t(reverse_word(a)) != ref_reverse_word(a) ||
        uint64_t(combine(a, b)) != ref_combine(a, b) ||
        uint64_t(evaluate(below, a)) != ref_below(a) ||
        uint64_t(evaluate(widen, a)) != ref_widen(a)) {
        std::fprintf(stderr, "mismatch for %#lx and %#lx\n", (unsigned long)a, (unsigned long)b);
        return false;
    }
    return true;
}

int main() {
    static_assert(sizeof(unsigned long) == 8, "LP64 required");
    const double fp[] = {0., -0., 1., -1., 2.5, -127.25, std::numeric_limits<float>::denorm_min(),
                         std::numeric_limits<double>::denorm_min(), std::numeric_limits<float>::max(),
                         INFINITY, -INFINITY, NAN};
    for (double a : fp) for (double b : fp) {
        if (!compare_fp(a, b)) {
            std::fprintf(stderr, "scalar SSE mismatch for %a, %a\n", a, b);
            return 1;
        }
    }
    if (uint64_t(read_high()) != ref_read_high() ||
        uint64_t(vector_roundtrip()) != ref_vector_roundtrip()) {
        std::fputs("byte or vector transfer mismatch\n", stderr);
        return 1;
    }
    const uint64_t edges[] = {0, 1, 2, 15, 16, 127, 128, 255, 256, INT16_MAX, 32768, UINT16_MAX,
                              INT32_MAX, uint64_t(1) << 31, UINT32_MAX, INT64_MAX, uint64_t(1) << 63, UINT64_MAX};
    for (auto a : edges) {
        for (auto b : edges) {
            if (!compare(a, b)) return 1;
        }
    }
    uint64_t state = 0x5a17;
    for (int i = 0; i < 4096; ++i) {
        uint64_t previous = state;
        state = state * 6364136223846793005ULL + 1;
        if (!compare(previous, state) || !compare_fp(int64_t(previous) / 131072., int64_t(state) / 65536.)) return 1;
    }
    return 0;
}

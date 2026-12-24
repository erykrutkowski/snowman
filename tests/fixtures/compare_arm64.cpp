#include <stdint.h>
#include <bit>
#include <cstdio>

namespace original {
#include "arm64.c"
}
namespace recovered {
using uint1_t = bool;
using int1_t = bool;
#include "arm64.cpp"
#include "chain.cpp"
}

static bool checkCarry(uint64_t a, uint64_t b, uint32_t carry) {
    using namespace recovered;
    const uint32_t x = a, y = b;
    const uint32_t borrow = 1 - carry;
    const int64_t sum = int64_t(int32_t(x)) + int32_t(y) + carry;
    const int64_t diff = int64_t(int32_t(x)) - int32_t(y) - borrow;
    return sum64(a, b, carry) == a + b + carry && diff64(a, b, carry) == a - b - borrow &&
           sum32(x, y, carry) == uint32_t(sum) && diff32(x, y, carry) == uint32_t(diff) &&
           sum_c(a, b, carry) == (carry ? a >= UINT64_MAX - b : a > UINT64_MAX - b) &&
           diff_c(a, b, carry) == (borrow ? a > b : a >= b) &&
           sum_v(x, y, carry) == (sum > INT32_MAX || sum < INT32_MIN) &&
           diff_v(x, y, carry) == (diff > INT32_MAX || diff < INT32_MIN) &&
           sum_z(x, y, carry) == (uint32_t(sum) == 0) && diff_n(a, b, carry) == ((a - b - borrow) >> 63);
}

static bool check(uint64_t a, uint64_t b) {
    if (!checkCarry(a, b, 0) || !checkCarry(a, b, 1)) {
        std::fprintf(stderr, "carry chain mismatch for %#llx, %#llx\n", (unsigned long long)a, (unsigned long long)b);
        return false;
    }
#define CHECK(expr) do { \
    const uint64_t expected = original::expr; \
    const uint64_t actual = recovered::expr; \
    if (expected != actual) { \
        std::fprintf(stderr, "%s failed for (%llx, %llx), expected %llx, got %llx\n", \
                     #expr, (unsigned long long)a, (unsigned long long)b, \
                     (unsigned long long)expected, (unsigned long long)actual); \
        return false; \
    } \
} while (false)
    CHECK(mix(a, b));
    CHECK(clear_upper(a));
    CHECK(extract_byte(a));
    CHECK(alternating(a));
    CHECK(smaller(a, b));
    CHECK(stack_slot(a));
    CHECK(minimum(a, b));
    CHECK(maximum(a, b));
    CHECK(signed_max(int64_t(a), int64_t(b)));
    CHECK(smallmin(uint32_t(a), uint32_t(b)));
    CHECK(increase(a, b));
    CHECK(mask(a, b));
    CHECK(negate_if(a, b));
    CHECK(flip_if(a, b));
    CHECK(rotate(a));
    CHECK(combine(a, b));
    CHECK(signed_extract(int64_t(a)));
    CHECK(wide(int32_t(a)));
    CHECK(shift(a, b));
    CHECK(rotate_by(a, b));
    CHECK(arithmetic_shift(int64_t(a), b));
    CHECK(insert(a, b));
    CHECK(combine32(a, uint32_t(b)));
#undef CHECK
    return true;
}

int main() {
    if (uint64_t(recovered::pattern()) != original::pattern()) return 1;
    const uint64_t edges[] = {0, 1, 31, 32, 63, 64, 65, 255, 256, INT32_MAX, uint64_t(1) << 31, UINT32_MAX, uint64_t(1) << 32,
                              INT64_MAX, uint64_t(1) << 63, UINT64_MAX};
    for (auto a : edges) {
        for (auto b : edges) {
            if (!check(a, b)) return 1;
        }
    }
    uint64_t state = 0xa64;
    for (int i = 0; i < 4096; ++i) {
        auto previous = state;
        state = state * 6364136223846793005ULL + 1;
        if (!check(previous, state)) return 1;
    }
}

#include <stdint.h>
#include <cstdio>

namespace original {
#include "arm64.c"
}
namespace recovered {
#include "arm64.cpp"
}

static bool check(uint64_t a, uint64_t b) {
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
    const uint64_t edges[] = {0, 1, 31, 32, 63, 64, 65, 255, 256, UINT32_MAX, uint64_t(1) << 32,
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

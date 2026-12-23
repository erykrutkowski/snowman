#include <cstdint>
#include <cstdio>

namespace recovered {
using int1_t = bool;
using uint1_t = bool;
#include "chain.cpp"
}

static bool check(uint32_t x, uint32_t y) {
    for (uint32_t c = 0; c <= 1; ++c) {
        const uint64_t sum = uint64_t(x) + y + c;
        const int64_t sub = int64_t(x) - y - (1 - c);
        const int64_t ss = int64_t(int32_t(x)) + int32_t(y) + c;
        const int64_t sd = int64_t(int32_t(x)) - int32_t(y) - (1 - c);
#define CHECK(fn, expected) do { \
    if (uint32_t(recovered::fn(x, y, c)) != uint32_t(expected)) { \
        std::fprintf(stderr, #fn " mismatch for %#x, %#x, %u\n", x, y, c); \
        return false; \
    } \
} while (false)
        CHECK(carry_sum, sum);
        CHECK(borrow_diff, sub);
        CHECK(keep_carry, sum + y + c);
        CHECK(chain_carry, sum + y + (sum >> 32));
        CHECK(chain_borrow, sub - y - (sub < 0));
        CHECK(sum_overflow, ss > INT32_MAX || ss < INT32_MIN);
        CHECK(diff_overflow, sd > INT32_MAX || sd < INT32_MIN);
        CHECK(sum_zero, uint32_t(sum) == 0);
        CHECK(diff_negative, uint32_t(sub) >> 31);
#ifdef TEST_A32
        CHECK(reverse_borrow, y - x - (1 - c));
#endif
#undef CHECK
    }
    return true;
}

int main() {
    const uint32_t edges[] = {0, 1, 2, 255, 256, INT32_MAX, 1u << 31, UINT32_MAX - 1, UINT32_MAX};
    for (auto x : edges) for (auto y : edges) if (!check(x, y)) return 1;
    uint32_t x = 0x32164;
    for (int i = 0; i < 4096; ++i) {
        uint32_t y = 1664525u * x + 1013904223u;
        if (!check(x, y)) return 1;
        x = y;
    }
}

#include <stdint.h>
#include <cstdio>

namespace original {
#include "arm64.c"
}
namespace recovered {
#include "arm64.cpp"
}

static bool check(uint64_t a, uint64_t b) {
    return uint64_t(recovered::mix(a, b)) == original::mix(a, b) &&
           uint64_t(recovered::clear_upper(a)) == original::clear_upper(a) &&
           uint64_t(recovered::extract_byte(a)) == original::extract_byte(a) &&
           uint64_t(recovered::alternating(a)) == original::alternating(a) &&
           uint64_t(recovered::smaller(a, b)) == original::smaller(a, b) &&
           uint64_t(recovered::stack_slot(a)) == original::stack_slot(a);
}

int main() {
    if (uint64_t(recovered::pattern()) != original::pattern()) return 1;
    const uint64_t edges[] = {0, 1, 255, 256, UINT32_MAX, uint64_t(1) << 32,
                              INT64_MAX, uint64_t(1) << 63, UINT64_MAX};
    for (auto a : edges) {
        for (auto b : edges) {
            if (!check(a, b)) {
                std::fprintf(stderr, "mismatch for %llu and %llu\n", (unsigned long long)a, (unsigned long long)b);
                return 1;
            }
        }
    }
    uint64_t state = 0xa64;
    for (int i = 0; i < 4096; ++i) {
        auto previous = state;
        state = state * 6364136223846793005ULL + 1;
        if (!check(previous, state)) return 1;
    }
}

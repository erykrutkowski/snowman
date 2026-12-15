#include <cstdint>
#include <cstdio>

#include "folding.cpp"
#include "lanes.cpp"

extern "C" {
unsigned long ref_masked(unsigned long);
unsigned long ref_bounded(unsigned long);
unsigned long ref_rotate_fields(unsigned long);
unsigned long ref_combine(unsigned long, unsigned long);
unsigned long ref_read_high();
unsigned long ref_extract_byte(unsigned long);
unsigned long ref_extract_bit(unsigned long);
unsigned long ref_clear_high(unsigned long);
unsigned long ref_vector_roundtrip();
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
        uint64_t(combine(a, b)) != ref_combine(a, b)) {
        std::fprintf(stderr, "mismatch for %#lx and %#lx\n", (unsigned long)a, (unsigned long)b);
        return false;
    }
    return true;
}

int main() {
    static_assert(sizeof(unsigned long) == 8, "LP64 required");
    if (uint64_t(read_high()) != ref_read_high() ||
        uint64_t(vector_roundtrip()) != ref_vector_roundtrip()) {
        std::fputs("byte or vector transfer mismatch\n", stderr);
        return 1;
    }
    const uint64_t edges[] = {0, 1, 15, 16, 255, 256, INT64_MAX, uint64_t(1) << 63, UINT64_MAX};
    for (auto a : edges) {
        for (auto b : edges) {
            if (!compare(a, b)) return 1;
        }
    }
    uint64_t state = 0x5a17;
    for (int i = 0; i < 4096; ++i) {
        uint64_t previous = state;
        state = state * 6364136223846793005ULL + 1;
        if (!compare(previous, state)) return 1;
    }
    return 0;
}

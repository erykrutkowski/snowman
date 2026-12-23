// Only compile the fixed ADC/SBB instruction sequences from corpus.py.
#include <cstdint>
#include <cstdio>

using int1_t = bool;
using uint1_t = bool;
#include "flags.cpp"

#define CASE(name) extern "C" unsigned ref_##name(unsigned, unsigned);
#include "cases.inc"
#undef CASE

static bool compare(unsigned a, unsigned b) {
#define CASE(name) \
    if (unsigned(name(a, b)) != ref_##name(a, b)) { \
        std::fprintf(stderr, "%d-bit " #name " failed for %#x, %#x\n", BITS, a, b); \
        return false; \
    }
#include "cases.inc"
#undef CASE
    return true;
}

int main() {
#if BITS == 8
    for (unsigned a = 0; a < 256; ++a) {
        for (unsigned b = 0; b < 256; ++b) {
            if (!compare(a, b)) return 1;
        }
    }
#else
    const unsigned edges[] = {0, 1, 2, 255, 256, 32766, 32767, 32768, 32769, 65534, 65535};
    for (unsigned a : edges) {
        for (unsigned b : edges) {
            if (!compare(a, b)) return 1;
        }
    }
#endif
    return 0;
}

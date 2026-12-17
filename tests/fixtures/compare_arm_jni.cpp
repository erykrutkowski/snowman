/* Only include the fixed test source and its recovered host expressions. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace source {
#include "arm_jni.c"
}
namespace output {
#include "jni.cpp"
}

template<class T> void compare(const char *name, T actual, T expected) {
    if (actual != expected) {
        std::fprintf(stderr, "%s returned an unexpected value\n", name);
        std::exit(1);
    }
}

// Optimized A64 code with only FP reads cannot distinguish a prefix-free
// entry from one with two unused pointers. Exercise both supported shapes.
template<class T, class... A> T callFp(T (*fn)(A...), auto... args) {
    if constexpr (sizeof...(A) == sizeof...(args)) return fn(args...);
    else return fn(0, 0, args...);
}

int main() {
    const uint32_t values[] = {0, 1, 7, 37, 255, 0x7fffffffu, 0x80000000u, UINT32_MAX};
    for (auto x : values) for (auto y : values) {
#define WORD(expr) compare(#expr, uint32_t(output::expr), source::expr)
        WORD(Java_sample_Counter_skip(0, 0, x, y));
        WORD(Java_sample_Counter_pick__II(0, 0, x, y));
        WORD(Java_sample_Counter_tail__I_3BI(0, 0, x, 0, y));
        WORD(Java_sample_Counter_string__Ljava_lang_String_2I(0, 0, 0, y));
        WORD(Java_sample_Counter_arrays___3_3DI(0, 0, 0, y));
        WORD(Java_sample_Outer_00024Inner__1mix__II(0, 0, x, y));
        WORD(Java_sample_Counter_fast__II(x, y));
        WORD(Java_sample_Counter_third__III(x, y, x + y));
#undef WORD
        float a = int32_t(x) * 0.125f, b = int32_t(y) * 0.25f;
        compare("FI", output::Java_sample_Counter_add__FI(0, 0, a, int32_t(y)),
                source::Java_sample_Counter_add__FI(0, 0, a, int32_t(y)));
        compare("FF", callFp(output::Java_sample_Counter_last__FF, a, b),
                source::Java_sample_Counter_last__FF(0, 0, a, b));
        compare("D", callFp(output::Java_sample_Counter_scale__D, double(a)),
                source::Java_sample_Counter_scale__D(0, 0, double(a)));
    }
}

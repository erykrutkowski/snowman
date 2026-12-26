// Compare the recovered functions of arm_structure.c with the original ones,
// both their results and their calls.
#include <bit>
#include <cstdint>
#include <cstdio>
#include <type_traits>

static unsigned trace;

// Returns different small values, so that every path gets its turn.
static int record(int value) {
    trace = trace * 31 + static_cast<unsigned>(value) + 1;
    return static_cast<int>(trace >> 3 & 7);
}

namespace original {
#define HOST
static int step(int value) { return record(value); }
#include "arm_structure.c"
}
namespace recovered {
using uint1_t = bool;
using int1_t = bool;
static uint32_t step(uint64_t value) { return static_cast<uint32_t>(record(static_cast<int>(value))); }
#include "structure.cpp"
}

static bool failed = false;

template<class To, class From> static To convert(From value) {
    if constexpr (std::is_pointer_v<To>) return reinterpret_cast<To>(const_cast<int *>(value));
    else return static_cast<To>(value);
}
template<class R, class... P, class... A> static R call(R (*function)(P...), A... arguments) {
    return function(convert<P>(arguments)...);
}
template<class F, class G, class... A> static void compare(const char *name, F expected, G actual, A... arguments) {
    trace = 1;
    const auto a = expected(arguments...);
    const unsigned expectedTrace = trace;
    trace = 1;
    const auto b = call(actual, arguments...);
    bool same;
    if constexpr (std::is_pointer_v<decltype(a)>) same = reinterpret_cast<intptr_t>(a) == (intptr_t)b;
    else same = a == static_cast<int>(b);
    if ((!same || trace != expectedTrace) && !failed) {
        std::fprintf(stderr, "%s differs\n", name);
        failed = true;
    }
}
#define COMPARE(name, ...) compare(#name, original::name, recovered::name, __VA_ARGS__)

int main() {
    static const int list[] = {4, 8, 15, 16, 23, 42};
    for (int a = -3; a < 18; ++a) {
        COMPARE(known, a);
        COMPARE(numbers, a);
        for (int b = -3; b < 14; ++b) {
            COMPARE(both, a, b);
            COMPARE(either, a, b);
            COMPARE(nested, a * 3, b);
            COMPARE(chain, a, b);
            COMPARE(leave_loop, a, b);
            COMPARE(until, a, b);
            COMPARE(table, a, b);
            COMPARE(enter_loop, a, b);
            COMPARE(clean_up, a, b);
            for (int c = -3; c < 14; ++c) {
                COMPARE(mixed, a, b, c);
                COMPARE(guards, a, b, c);
            }
        }
    }
    for (int n = 0; n <= 6; ++n) {
        for (int value = 0; value < 50; ++value) COMPARE(find, list, n, value);
    }
    return failed;
}

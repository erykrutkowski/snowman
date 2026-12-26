// Compare the recovered functions of arm64_flow.c with the original ones.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <type_traits>
#include "neon.h"

namespace original {
#include "arm64_flow.c"
}
namespace recovered {
using uint1_t = bool;
using int1_t = bool;
using int128_t = __int128_t;
using uint128_t = __uint128_t;
#include "arm64_flow.cpp"
}

using Word = original::Word;

template<class T> static Word toWord(T value) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<Word>(value);
    else return static_cast<Word>(value);
}
template<class T> static T fromWord(Word value) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(value);
    else return static_cast<T>(value);
}
template<class R> static Word call(R (*function)(), Word, Word) { return toWord(function()); }
template<class R, class A> static Word call(R (*function)(A), Word a, Word) { return toWord(function(fromWord<A>(a))); }
template<class R, class A, class B> static Word call(R (*function)(A, B), Word a, Word b) {
    return toWord(function(fromWord<A>(a), fromWord<B>(b)));
}

static bool check(Word a, Word b) {
#define X(name) { \
        const Word expected = original::name(a, b), actual = call(recovered::name, a, b); \
        if (expected != actual) { \
            std::fprintf(stderr, #name "(%#llx, %#llx) is %#llx, expected %#llx\n", a, b, actual, expected); \
            return false; \
        } \
    }
#include "functions.inc"
#undef X
    return true;
}

int main() {
    const Word edges[] = {0, 1, 7, 8, 31, 32, 63, 255, 256, 0x7fff, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffd,
                          1ULL << 32, 0x0123456789abcdef, 0xfedcba9876543210, ~0ULL >> 1, 1ULL << 63, ~0ULL};
    for (Word a : edges) {
        for (Word b : edges) {
            if (!check(a, b)) return 1;
        }
    }
    Word state = 0xa64;
    for (int i = 0; i < 4096; ++i) {
        const Word previous = state;
        state = state * 6364136223846793005ULL + 1;
        if (!check(previous ^ previous >> 32, state ^ state >> 32)) return 1;
    }
}

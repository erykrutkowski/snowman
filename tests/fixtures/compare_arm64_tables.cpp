// Compare the recovered functions of arm64_tables.S with what they do.
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>

namespace recovered {
using uint1_t = bool;
using int1_t = bool;
#include "arm64_tables.cpp"
void abort() { std::abort(); }
}

using Word = uint64_t;

static Word rotate(Word x) { return std::rotr(x, 4); }

static Word interpret(Word x, Word operand, Word result) {
    for (Word i = 0; i < 16; ++i) {
        x = rotate(x);
        switch (x & 7) {
            case 0: result += operand; break;
            case 1: result ^= operand; break;
            case 2: result *= 3; break;
            case 3: result -= i; break;
            case 4: result = ~result; break;
        }
    }
    return result;
}

static Word spilled_table(Word a, Word b) { return b == ~Word(0) ? 7 : interpret(a, b, 0); }
static Word vector_table(Word a, Word b) { return interpret(a, b, 1); }
static Word masked_index(Word a, Word b) {
    Word result = a;
    if (!a) return a;
    for (Word i = 0; i < 48; ++i) {
        switch (a >> i & 7) {
            case 0: result += b; break;
            case 1: result ^= b; break;
            case 2: result *= 3; break;
            case 3: result -= i; break;
            case 4: result = ~result; break;
        }
    }
    return result;
}
static Word descending(Word a, Word b) { return rotate(a + b * (7 - (b & 7))); }
static Word tail_calls(Word a, Word b) { return a == b ? a + 1 : rotate(a + 12); }
static Word has_cold_part(Word a, Word b) { return b ? a / b : (a + 100) / 10; }
static Word after_constants(Word a, Word b) { return a ^ b; }

template<class T> static Word toWord(T value) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<Word>(value);
    else return static_cast<Word>(value);
}
template<class T> static T fromWord(Word value) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(value);
    else return static_cast<T>(value);
}
template<class R, class A, class B> static Word call(R (*function)(A, B), Word a, Word b) {
    return toWord(function(fromWord<A>(a), fromWord<B>(b)));
}

static bool check(Word a, Word b) {
#define CHECK(name) { \
        const Word expected = name(a, b), actual = call(recovered::name, a, b); \
        if (expected != actual) { \
            std::fprintf(stderr, #name "(%#llx, %#llx) is %#llx, expected %#llx\n", (unsigned long long)a, (unsigned long long)b, \
                         (unsigned long long)actual, (unsigned long long)expected); \
            return false; \
        } \
    }
    if (b != ~Word(0) || a == 0) CHECK(spilled_table) // Otherwise, it calls abort().
    CHECK(vector_table)
    CHECK(masked_index)
    CHECK(descending)
    CHECK(tail_calls)
    CHECK(has_cold_part)
    CHECK(after_constants)
    return true;
}

int main() {
    const Word edges[] = {0, 1, 2, 7, 0x1234567, 0x76543210, 0x0123456701234567, 0x4444333322221111, ~0ULL >> 1, 1ULL << 63, ~0ULL};
    for (Word a : edges) {
        for (Word b : edges) {
            if (!check(a, b)) return 1;
        }
    }
    Word state = 1;
    for (int i = 0; i < 4096; ++i) {
        const Word previous = state;
        state = state * 6364136223846793005ULL + 1;
        if (!check(state, previous) || !check(previous >> 32, state & 15)) return 1;
    }
}

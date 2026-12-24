/* Host-only comparison of trusted C examples and the unedited Snowman output. */
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace original {
#include "android_arm.c"
}
namespace recovered {
using int1_t = bool;
using uint1_t = bool;
#include "android.cpp"
}

template<class R, class T, class U> T argument(R (*)(T, U));

static void compare(const char *what, uint64_t expected, uint64_t actual, uint64_t a, uint64_t b) {
    if (expected != actual) {
        std::fprintf(stderr, "%s(%llx, %llx) expected %llx, got %llx\n", what,
                     (unsigned long long)a, (unsigned long long)b,
                     (unsigned long long)expected, (unsigned long long)actual);
        std::exit(1);
    }
}

static void check(uint64_t a, uint64_t b) {
    uint32_t x = a, y = b;
#define CHECK32(expr) compare(#expr, uint32_t(original::expr), uint32_t(recovered::expr), a, b)
    CHECK32(upper(x));
    CHECK32(extract(x));
    CHECK32(extract_signed(int32_t(x)));
    CHECK32(select_min(x, y));
    CHECK32(check(x, y));
    CHECK32(both(x, y));
    CHECK32(same(x, y));
    CHECK32(leading(x));
    CHECK32(left_by(x, y));
    CHECK32(right_by(x, y));
    CHECK32(signed_right(int32_t(x), y));
    CHECK32(rotate_by(x, y));
    CHECK32(escaped(x, y));
    CHECK32(initialized(x));
#undef CHECK32
    uint32_t expected = x, actual = x;
    compare("reload", original::reload(&expected, y),
            uint32_t(recovered::reload(reinterpret_cast<decltype(argument(recovered::reload))>(&actual), y)), a, b);
    compare("reloaded", expected, actual, a, b);
#ifdef TEST_A64
#define CHECK64(expr) compare(#expr, original::expr, recovered::expr, a, b)
    CHECK64(product(x, y));
    CHECK64(difference(x, y));
    CHECK64(signed_product(int32_t(x), int32_t(y)));
    CHECK64(either(a, b));
    CHECK64(within(a, b));
    CHECK64(negative(int64_t(a), int64_t(b)));
    CHECK64(greater(int64_t(a), int64_t(b)));
    CHECK64(leading64(a));
    // The ISA defines the two cases in which C integer division is undefined.
    const uint32_t signed32 = !y ? 0 : (int32_t(x) == INT32_MIN && int32_t(y) == -1)
        ? x : uint32_t(original::signed_div32(int32_t(x), int32_t(y)));
    compare("signed_div32", signed32, uint32_t(recovered::signed_div32(int32_t(x), int32_t(y))), a, b);
    compare("quotient32", y ? original::quotient32(x, y) : 0, uint32_t(recovered::quotient32(x, y)), a, b);
    if (b) {
        CHECK64(quotient(a, b));
        CHECK64(remainder64(a, b));
        if (int64_t(a) == INT64_MIN && int64_t(b) == -1) {
            compare("overflow", a, recovered::signed_div(int64_t(a), -1), a, b);
        } else {
            CHECK64(signed_div(int64_t(a), int64_t(b)));
        }
    } else {
        compare("udiv zero", 0, recovered::quotient(a, b), a, b);
        compare("sdiv zero", 0, recovered::signed_div(int64_t(a), 0), a, b);
        compare("msub zero", a, recovered::remainder64(a, b), a, b);
    }
#undef CHECK64
#endif
}

int main() {
    compare("answer", original::answer(), recovered::answer(), 0, 0);
    compare("pattern", original::pattern(), recovered::pattern(), 0, 0);
    const uint64_t edges[] = {0, 1, 2, 4, 5, 6, 9, 10, 11, 12, 31, 32, 63, 64, 65, 255, 256,
                              INT32_MAX, uint64_t(1) << 31, UINT32_MAX, uint64_t(1) << 32,
                              INT64_MAX, uint64_t(1) << 63, uint64_t(-11), uint64_t(-10),
                              uint64_t(-4), UINT64_MAX};
    for (auto a : edges) for (auto b : edges) check(a, b);
    uint64_t state = 0x32164;
    for (int i = 0; i < 4096; ++i) {
        auto previous = state;
        state = state * 6364136223846793005ULL + 1;
        check(previous, state);
    }

    int16_t halves[7] = {};
    for (int i = -3; i <= 3; ++i) recovered::store_half(halves + 3, i, 0x1ff80 + i);
    for (int i = -3; i <= 3; ++i) compare("store_half", uint16_t(0xff80 + i), uint16_t(halves[3+i]), i, 0);
#ifdef TEST_A64
    int32_t signed_words[] = {INT32_MIN, -11, 0, 12, INT32_MAX};
    int64_t wide[] = {INT64_MIN, 0, INT64_MAX};
    for (int i = -2; i <= 2; ++i) compare("read_signed", signed_words[i+2], recovered::read_signed(signed_words+2, i), i, 0);
    for (int i = -1; i <= 1; ++i) compare("read_wide", wide[i+1], recovered::read_wide(wide+1, i), i, 0);
    uint32_t words[] = {0, 42, UINT32_MAX};
#else
    int32_t words[] = {0, 42, -1};
#endif
    for (int i = 0; i < 3; ++i) compare("read_word", uint32_t(words[i]), uint32_t(recovered::read_word(words, i)), i, 0);
}

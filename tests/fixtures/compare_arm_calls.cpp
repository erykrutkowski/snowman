// Compare the recovered functions of arm_calls.c with the original ones. The
// formatted text depends on the number, the order and the types of arguments.
#include <bit>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <type_traits>

namespace original {
#define HOST
#include "arm_calls.c"
}
namespace recovered {
using uint1_t = bool;
using int1_t = bool;
// The recovered code passes all the arguments as they are.
template<class F, class... A> int snprintf(void *out, uint64_t n, F format, A... arguments) {
    return ::snprintf(static_cast<char *>(out), n, static_cast<const char *>(format), arguments...);
}
template<class F, class... A> int message(void *out, uint64_t n, F format, A... arguments) {
    return ::snprintf(static_cast<char *>(out), n, static_cast<const char *>(format), arguments...);
}
template<class... A> int sscanf(const void *text, const char *format, A... arguments) {
    return ::sscanf(static_cast<const char *>(text), format, arguments...);
}
template<class... A> int sum(int n, A... arguments) {
    return n == sizeof...(arguments) ? (static_cast<int>(arguments) + ...) : -1;
}
template<class... P> uint64_t strlen(const void *s) { return std::strlen(static_cast<const char *>(s)); }
template<class... P> int strcmp(const void *a, const void *b) {
    return std::strcmp(static_cast<const char *>(a), static_cast<const char *>(b));
}
template<class... P> int64_t strtol(const void *s, void *end, int base) {
    return std::strtol(static_cast<const char *>(s), static_cast<char **>(end), base);
}
using std::ldexp;
using std::malloc;
using std::memcpy;
using std::memset;
#include "calls.cpp"
}

template<class To, class From> static To convert(From value) {
    if constexpr (std::is_pointer_v<To>) return reinterpret_cast<To>(const_cast<char *>(reinterpret_cast<const char *>(value)));
    else return static_cast<To>(value);
}
// Integers and pointers come before floating-point parameters.
template<class R, class... P, class... A> static R call(R (*function)(P...), A... arguments) {
    return function(convert<P>(arguments)...);
}

static bool failed = false;
#define EXPECT(name, condition) \
    if (!(condition)) { \
        std::fprintf(stderr, #name " differs\n"); \
        failed = true; \
    }
#define UNWRAP(...) __VA_ARGS__
#define TEXT(name, arguments, registers) { \
        char expected[256] = {}, actual[256] = {}; \
        const int length = original::name(expected, sizeof expected, UNWRAP arguments); \
        const int result = static_cast<int>(call(recovered::name, actual, sizeof actual, UNWRAP registers)); \
        if (length != result || std::strcmp(expected, actual)) { \
            std::fprintf(stderr, #name ": \"%s\" (%d), expected \"%s\" (%d)\n", actual, result, expected, length); \
            failed = true; \
        } \
    }

static void check(int a, int b, int c, double x, double y) {
    const long wide = a * 0x100000001L + b;
    TEXT(mixed, (a, b, wide, x), (a, b, wide, x))
    TEXT(interleaved, (x, a, y, "text"), (a, "text", x, y))
    TEXT(on_stack, (a, b, c, b + 1), (a, b, c, b + 1))
    TEXT(doubles_on_stack, (x, y), (x, y))
    TEXT(sizes, (wide, b), (wide, b))
    TEXT(width, (a, x), (a, x))
    TEXT(shared, (a), (a))
    TEXT(messages, (a, x), (a, x))
    EXPECT(sums, original::sums(a, b) == static_cast<int>(call(recovered::sums, a, b)))
    EXPECT(scaled, original::scaled(x, c & 7) == call(recovered::scaled, c & 7, x))

    original::Table table = {(a & 7) + 1, (b & 7) + 1, 0, c, nullptr};
    char *expected = static_cast<char *>(original::make_data(&table)), *actual = convert<char *>(call(recovered::make_data, &table));
    EXPECT(make_data, std::memcmp(expected, actual, table.columns * table.rows) == 0)
    std::free(expected);
    std::free(actual);

    original::Body bodies[2][3];
    for (auto &list : bodies) {
        for (int i = 0; i < 3; ++i) list[i] = {i < 2 ? &list[i + 1] : nullptr, i ? &list[0] : nullptr, x + i, y * i};
    }
    original::push_all(bodies[0], y);
    call(recovered::push_all, &bodies[1][0], y);
    EXPECT(weigh, original::weigh(bodies[0]) == call(recovered::weigh, &bodies[1][0]))
    for (int i = 0; i < 3; ++i) {
        EXPECT(push_all, bodies[0][i].mass == bodies[1][i].mass && bodies[0][i].position == bodies[1][i].position)
    }

    double numbers[2][16] = {};
    const int length = a & 7;
    double *end = original::fill_twice(numbers[0], length);
    EXPECT(fill_twice, end - numbers[0] == convert<double *>(call(recovered::fill_twice, numbers[1], double(length))) - numbers[1])
    EXPECT(fill_twice, std::memcmp(numbers[0], numbers[1], sizeof numbers[0]) == 0)
    numbers[0][0] = x;
    EXPECT(add_up, original::add_up(numbers[0], length) == call(recovered::add_up, numbers[0], length))

    EXPECT(ninth, original::ninth(a, 2, 3, 4, 5, 6, 7, 8, wide) == call(recovered::ninth, a, 2, 3, 4, 5, 6, 7, 8, wide))
    char texts[2] = {};
    EXPECT(last_two, original::last_two(1, 2, 3, 4, 5, 6, 7, 8, b, &texts[0]) == call(recovered::last_two, 1, 2, 3, 4, 5, 6, 7, 8, b, &texts[1]))
    EXPECT(last_two, texts[0] == texts[1])
    EXPECT(captured, original::captured(a) == static_cast<long>(call(recovered::captured, a)))
    EXPECT(walk, original::walk(wide, b, length) == static_cast<long>(call(recovered::walk, wide, b, length)))

    char first[4] = "abc", second[4] = "abc";
    original::Table one = {0, 0, 4, c & 1, first}, two = {0, 0, 4, c & 1, second};
    for (int i = 0; i < 3; ++i) {
        EXPECT(appended, original::appended(&one, a + i) == static_cast<int>(call(recovered::appended, &two, a + i)))
        EXPECT(appended, one.used == two.used && !std::memcmp(first, second, sizeof first))
    }
}

int main() {
    const int numbers[] = {-100, -1, 0, 3, 4, 77, 101, 123456, -2147483647};
    const double reals[] = {0.0, -1.5, 3.14159, 1e10};
    for (int a : numbers) {
        for (int b : {-7, 0, 65535}) {
            for (double x : reals) check(a, b, a >> 2, x, 2.25f - b);
        }
    }
    for (const char *text : {"", "12 3.75", "x", "-4", "-123", "99bottles", "2147483648"}) {
        char first[32], second[32];
        EXPECT(scan, original::scan(text) == static_cast<int>(call(recovered::scan, text)))
        EXPECT(parse, original::parse(text) == static_cast<long>(call(recovered::parse, text)))
        EXPECT(copy, original::copy(first, text) == static_cast<original::Size>(call(recovered::copy, second, text)) && !std::strcmp(first, second))
        EXPECT(same, original::same(text, "-123") == static_cast<int>(call(recovered::same, text, "-123")))
    }
    return failed;
}

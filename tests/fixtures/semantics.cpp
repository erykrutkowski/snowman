/* Print a checksum of every fixture function over the same input vectors.
 * The target build calls the assembly. The host build calls recovered C++. */
#include <cstddef>
#include <cstdint>
#ifndef TEST_TARGET
#include <cstdio>
#endif

#ifdef TEST_A64
using Word = uint64_t;
static const Word VALUES[] = {0, 1, 2, 3, 5, 31, 32, 33, 63, 64, 65, 255, 256, 0x7fffffff, 0x80000000u, 0xffffffffu,
                              0x123456789abcdef0ull, 0xfedcba9876543210ull, 0x7fffffffffffffffull,
                              0x8000000000000000ull, 0xffffffffffffffffull, 0xffff800000008000ull};
#else
using Word = uint32_t;
static const Word VALUES[] = {0, 1, 2, 3, 4, 5, 6, 31, 32, 33, 64, 127, 128, 255, 256, 257, 0x7fff, 0x8000, 0xffff,
                              0x12345678, 0x7fffffff, 0x80000000u, 0x80000001u, 0xfedcba98u, 0xffff8000u, 0xffffffffu};
#endif

using Function = Word (*)(Word, Word, Word, Word);
struct Entry { const char *name; Function function; };
#include "entries.inc"

static char output[1 << 16];
static size_t used;

static void flush() {
#ifdef TEST_TARGET
    // The 32-bit Android libc refuses to start with a large process ID.
#ifdef __aarch64__
    register long number asm("x8") = 64;
    register long result asm("x0") = 1;
    register const char *data asm("x1") = output;
    register size_t size asm("x2") = used;
    asm volatile("svc #0" : "+r"(result) : "r"(number), "r"(data), "r"(size) : "memory");
#else
    // Clang can reserve R7 as the frame pointer.
    register long result asm("r0") = 1;
    register const char *data asm("r1") = output;
    register size_t size asm("r2") = used;
    asm volatile("push {r7}\n mov r7, #4\n svc #0\n pop {r7}" : "+r"(result) : "r"(data), "r"(size) : "memory");
#endif
#else
    std::fwrite(output, 1, used, stdout);
#endif
    used = 0;
}

static void text(const char *value) {
    while (*value) output[used++] = *value++;
}

static void hex(uint64_t value, char end) {
    for (int shift = 60; shift >= 0; shift -= 4) output[used++] = "0123456789abcdef"[(value >> shift) & 15];
    output[used++] = end;
    if (used > sizeof(output) - 512) flush();
}

static bool same(const char *a, const char *b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

/* An optional function name prints all inputs and results of that function. */
static void compare(const char *trace) {
    const size_t count = sizeof(VALUES) / sizeof(*VALUES);
    for (const Entry &entry : ENTRIES) {
        if (trace && !same(trace, entry.name)) continue;
        uint64_t sum = 14695981039346656037ull;
        for (size_t i = 0; i < count; ++i) for (size_t j = 0; j < count; ++j) for (size_t k = 0; k < count; ++k) {
            const Word a = VALUES[i], b = VALUES[j], c = VALUES[k], d = VALUES[(i + 3 * j + 7 * k) % count];
            const uint64_t result = entry.function(a, b, c, d);
            sum = (sum ^ result) * 1099511628211ull;
            if (trace) hex(a, ' '), hex(b, ' '), hex(c, ' '), hex(d, ' '), hex(result, '\n');
        }
        if (!trace) text(entry.name), text(" "), hex(sum, '\n');
    }
    flush();
}

#ifdef TEST_TARGET
extern "C" [[noreturn]] void start(long *stack) {
    compare(stack[0] > 1 ? reinterpret_cast<const char *>(stack[2]) : nullptr);
#ifdef __aarch64__
    asm volatile("mov x0, #0\n mov x8, #93\n svc #0");
#else
    asm volatile("mov r0, #0\n mov r7, #1\n svc #0");
#endif
    __builtin_unreachable();
}
asm(".globl _start\n.type _start, %function\n"
#ifdef __aarch64__
    "_start: mov x0, sp\n b start\n");
#elif defined(__thumb__)
    ".thumb_func\n_start: mov r0, sp\n b start\n");
#else
    "_start: mov r0, sp\n b start\n");
#endif
#else
int main(int argc, char **argv) {
    compare(argc > 1 ? argv[1] : nullptr);
}
#endif

/* Unused parameters and variable arguments. Both leave registers that are only stored. */
#include <stdarg.h>
#define EXPORT __attribute__((visibility("default")))

int vlog(const char *format, va_list arguments);

/* Unoptimized code stores each of them and never reads it again. */
EXPORT void ints(int a, int b, int c, int d, int e, int f, int g, int h) {}
EXPORT void words(long a, long b, long c, long d, long e, long f, long g, long h) {}
EXPORT long last(long a, long b, long c, long d, long e, long f, long g, long h) { return a + b + c + d + e + f + g; }
EXPORT long four(long a, long b, long c, long d) { return a; }

/* At -Oz, LLVM moves the common parts of these functions to others. */
#define LOG(name, sum, ...) \
    EXPORT int name(__VA_ARGS__, const char *format, ...) { \
        va_list arguments; \
        va_start(arguments, format); \
        int result = vlog(format, arguments) + sum; \
        va_end(arguments); \
        return result; \
    }
LOG(log2, a, int a)
LOG(log3, a + b, int a, int b)
LOG(log5, a + b + c + d, int a, int b, int c, int d)
LOG(log7, a + b + c + d + e + f, int a, int b, int c, int d, int e, int f)

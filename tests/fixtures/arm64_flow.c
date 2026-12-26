/* Control flow and memory accesses that compilers translate in unusual ways.
 * Freestanding like arm64.c. Each function takes and returns whole registers,
 * so one adapter can call the original and the recovered version. */
typedef unsigned long long Word;
typedef unsigned char Byte;
#define NOINLINE __attribute__((noinline))

/* A dense switch uses a table of offsets, with a check of the index. The
 * switches are large enough for a table at each level. */
Word dense(Word a, Word b) {
    switch ((unsigned)a & 31) {
        case 0: return b + 1;
        case 1: return b * 3;
        case 2: return b ^ 0x55;
        case 3: return b >> 3;
        case 4: return ~b;
        case 5: return b << 5;
        case 6: return b - 9;
        case 9: return b & 0xff00;
        case 10: return b | 7;
        case 11: return -b;
        case 12: return b + 100;
        case 13: return b * b;
        case 14: return b >> 32;
        case 15: return b ^ 0xff00ff;
        case 17: return b % 10;
        case 18: return b << 1 | 1;
        default: return 42;
    }
}

/* Without a default case the compiler leaves out the check. */
Word unchecked(Word a, Word b) {
    switch (a & 15) {
        case 0: b += 5; break;
        case 1: b *= 7; break;
        case 2: b ^= a; break;
        case 3: b = b >> 7 | b << 57; break;
        case 4: b -= a; break;
        case 5: b = ~b; break;
        case 6: b &= 0xffffff; break;
        case 7: b |= 1ULL << 40; break;
        case 8: b += a; break;
        case 9: b >>= 11; break;
        case 10: b = -b; break;
        case 11: b *= a; break;
        case 12: b ^= b >> 3; break;
        case 13: b &= a; break;
        case 14: b |= a; break;
        case 15: b -= 77; break;
        default: __builtin_unreachable();
    }
    return b * 3;
}

/* Cases with a common tail and a fallthrough. */
Word fallthrough(Word a, Word b) {
    Word result = b;
    switch (a % 17) {
        case 0: result += 3; /* fallthrough */
        case 1: result *= 5; /* fallthrough */
        case 2: result ^= 0x1234; break;
        case 4: result -= 8; break;
        case 5: result = result >> 2 | 1; /* fallthrough */
        case 6: result += a; break;
        case 7: if (b & 1) result = ~result; else result += 11; break;
        case 8: return 77;
        case 9: result = -result; break;
        case 10: result *= 11; /* fallthrough */
        case 11: result -= a; break;
        case 12: result ^= a << 3; break;
        case 13: result += a >> 60; break;
        case 14: result &= 0xfffff; break;
        case 15: result |= 0x8000; break;
    }
    return result + 1;
}

/* An interpreter keeps the address of the table in a register during the
 * loop, and repeats the check of the index at its end. */
Word interpreter(Word a, Word b) {
    Word x = b;
    for (int i = 0; i < 16; ++i) {
        switch (a >> (i * 4) & 15) {
            case 0: x += 1; break;
            case 1: x *= 3; break;
            case 2: x ^= x >> 7; break;
            case 3: x -= b; break;
            case 4: x = x << 9 | x >> 55; break;
            case 5: if (x & 1) continue; x /= 2; break;
            case 6: x += a; break;
            case 7: return x;
            case 8: x = ~x; break;
            case 9: x |= 0x10; break;
            case 10: x = x * x + 1; break;
            case 11: x -= 0x33; break;
            case 12: x ^= a; break;
            case 13: x >>= 1; break;
            default: x += 0x100000001ULL; break;
        }
        x ^= (Word)i;
    }
    return x;
}

/* Cases far apart become a tree of comparisons. */
Word sparse(Word a, Word b) {
    switch (a & 0xffff) {
        case 0: return b;
        case 31: return b + 2;
        case 32: return b + 4;
        case 255: return b * 9;
        case 256: return b ^ a;
        case 0x7fff: return b >> 1;
        case 0xffff: return b << 1;
    }
    return a + b;
}

/* A switch that only selects a value reads it from a table. */
Word lookup(Word a, Word b) {
    static const unsigned short values[8] = {3, 900, 17, 65535, 0, 42, 1000, 7};
    static const Word wide[4] = {1, 0x123456789abcdefULL, 77, ~0ULL};
    return values[a & 7] * (b | 1) + wide[b >> 62];
}

Word negative_table(Word a, Word b) {
    static const int values[16] = {-1, 5, -77, 1000000, -2147483647, 3, 9, -9, 11, 12, -13, 14, 15, -16, 17, 18};
    return (Word)(long long)values[a & 15] + b;
}

/* The compiler folds these to bit tests. */
Word is_separator(Word a, Word b) {
    const Byte c = (Byte)a;
    return (c == ' ' || c == ',' || c == '\t' || c == '\n' || c == ';' || c == ':') ? b : b + 1;
}

/* Arrays in the stack frame with a variable index. */
Word stack_array(Word a, Word b) {
    Byte bytes[64];
    for (int i = 0; i < 64; ++i) bytes[i] = (Byte)(a >> (i & 7) * 8) + i;
    Word sum = 0;
    for (int i = 0; i < 64; ++i) {
        const int j = (int)(b >> (i & 31)) & 63;
        const Byte t = bytes[i];
        bytes[i] = bytes[j];
        bytes[j] = t;
        sum = sum * 31 + bytes[(t ^ i) & 63];
    }
    return sum;
}

Word stack_words(Word a, Word b) {
    unsigned words[16];
    for (int i = 0; i < 16; ++i) words[i] = (unsigned)(a >> i) ^ (unsigned)b;
    for (int i = 15; i > 0; --i) words[i] += words[(words[i - 1] + b) & 15];
    return words[a & 15] | (Word)words[b & 15] << 32;
}

/* A loop with a counter that starts below zero. */
Word negative_counter(Word a, Word b) {
    Word x = a;
    for (long long i = -12; i < 12; i += 3) x = x * 5 + (Word)(i * (long long)(b & 0xff));
    return x;
}

Word countdown(Word a, Word b) {
    unsigned n = (unsigned)a & 63;
    Word x = b;
    while (n--) x = x >> 1 ^ (-(x & 1) & 0xd800000000000000ULL);
    return x;
}

/* SMULL, UMULL and the high half of a product. */
Word signed_product(Word a, Word b) { return (Word)((long long)(int)a * (int)b >> 7); }
Word mixed_product(Word a, Word b) { return (Word)(unsigned)a * (unsigned)b + (Word)((long long)(int)b * (int)(a >> 32)); }
Word high_product(Word a, Word b) { return (Word)((unsigned __int128)a * b >> 64) ^ (Word)((__int128)(long long)a * (long long)b >> 64); }
Word signed_division(Word a, Word b) {
    const long long x = (long long)a, y = (long long)(b >> 1 | 1);
    return (Word)(x / y ^ x % y) + (Word)((int)a / 7) + (Word)((int)b % 1000);
}

/* Fields that are not aligned. */
struct __attribute__((packed)) Packed {
    Byte tag;
    unsigned value;
    unsigned short length;
    Word wide;
    signed char last;
};
static NOINLINE void fill(struct Packed *packed, Word a, Word b) {
    packed->tag = (Byte)a;
    packed->value = (unsigned)(a >> 8);
    packed->length = (unsigned short)b;
    packed->wide = a * b;
    packed->last = (signed char)(b >> 16);
}
Word packed(Word a, Word b) {
    struct Packed local;
    fill(&local, a, b);
    return local.wide + local.tag * 3 + local.value + local.length + (Word)(long long)local.last;
}

/* A load has to stay before the next change of its index. */
Word chase(Word a, Word b) {
    static const Byte next[16] = {5, 9, 14, 0, 2, 11, 3, 8, 15, 4, 1, 13, 7, 10, 6, 12};
    Word i = a & 15, sum = 0;
    for (int n = (int)(b & 31); n >= 0; --n) {
        const Byte current = next[i];
        i = next[(i + n) & 15];
        sum = sum * 17 + current;
    }
    return sum + i;
}

/* The size of a local array is only visible in the call of memset(). Its last
 * element is accessed directly as well. */
NOINLINE void *memset(void *buffer, int value, __SIZE_TYPE__ size) {
    Byte *bytes = (Byte *)buffer;
    while (size) bytes[--size] = (Byte)value;
    return buffer;
}
static NOINLINE Word total(const Word *values) {
    Word result = 0;
    for (int i = 0; i < 8; ++i) result = result * 3 + values[i];
    return result;
}
Word cleared_array(Word a, Word b) {
    Word values[8];
    memset(values, 0, sizeof(values));
    values[7] = a;
    values[2] = b;
    return total(values) ^ values[7];
}

/* The callee returns both halves, and the caller uses them. */
struct Pair { Word first, second; };
static NOINLINE struct Pair divide(Word a, Word b) {
    struct Pair pair = {a / (b | 1), a % (b | 1)};
    return pair;
}
Word both_halves(Word a, Word b) {
    const struct Pair pair = divide(a, b >> 40);
    return pair.first ^ pair.second << 7;
}

/* Integers and numbers use different registers for their parameters. */
static NOINLINE double blend(int i, double x, Word w, float y) { return x * i + (double)(w & 0xffff) - y; }
Word parameters(Word a, Word b) {
    return (Word)(long long)blend((short)a, (double)(short)b, a >> 5, (float)(signed char)(b >> 16));
}

/* A search with several exits, and a nested loop. */
Word search(Word a, Word b) {
    for (unsigned i = 0; i < 8; ++i) {
        const Byte x = (Byte)(a >> i * 8);
        if (!x) return i;
        for (unsigned j = 0; j < 8; ++j) {
            const Byte y = (Byte)(b >> j * 8);
            if (y == 0xff) break;
            if (x == y) return 100 + i * 8 + j;
            if ((x ^ y) == 0x80) goto found;
        }
    }
    return 1000;
found:
    return 2000 + (a & 1);
}

/* Short circuits become conditional compares. */
Word conditions(Word a, Word b) {
    const int x = (int)a, y = (int)b;
    if ((x > 5 && y < 100) || (x == -3 && y != 7)) return 1;
    if (x < y && (a >> 32) >= 0x80000000u && !(b & 8)) return 2;
    return (x == y) + 3u;
}

/* A vectorized loop. */
Word checksum(Word a, Word b) {
    unsigned words[32], sum = 0;
    for (int i = 0; i < 32; ++i) words[i] = (unsigned)a * (unsigned)(i + 1) ^ (unsigned)b;
    for (int i = 0; i < 32; ++i) sum += words[i] >> 3;
    return sum;
}

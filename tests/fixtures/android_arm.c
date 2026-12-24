/* Compile freestanding for Android. Never run the foreign shared libraries. */
typedef unsigned U32;
typedef unsigned long long U64;
typedef long long I64;

U32 answer(void) { return 42; }
U32 pattern(void) { return 0x1234abcd; }
U32 upper(U32 x) { return x >> 2; }
U32 extract(U32 x) { return (x >> 14) & 255; }
int extract_signed(int x) { return (signed char)(x >> 12); }
U32 select_min(U32 x, U32 y) { return x < y ? x : y; }
U32 check(U32 x, U32 y) { return x < 10 && y > 5; }
U32 both(U32 x, U32 y) { return (x ^ (y << 2)) + 7; }
U32 same(U32 x, U32 y) { return x == y; }
U32 leading(U32 x) { return x ? __builtin_clz(x) : 32; }
U32 left_by(U32 x, U32 y) { return x << (y & 31); }
U32 right_by(U32 x, U32 y) { return x >> (y & 31); }
int signed_right(int x, U32 y) { return x >> (y & 31); }
U32 rotate_by(U32 x, U32 y) { return (x >> (y & 31)) | (x << ((0u - y) & 31)); }
U32 read_word(const U32 *base, U32 i) { return base[i]; }
void store_half(unsigned short *base, int i, U32 v) { base[i] = v; }

/* A callee can change a local variable and any other memory. */
__attribute__((noinline, visibility("hidden"))) void advance(U32 *p, U32 step) { *p ^= step; }
U32 escaped(U32 x, U32 y) {
    U32 v = x, first;
    advance(&v, y);
    first = v;
    advance(&v, 3);
    return v ^ first << 4;
}
U32 initialized(U32 x) {
    U32 v = 5;
    if (x & 1) advance(&v, x);
    return v;
}
U32 reload(U32 *p, U32 x) {
    U32 before = *p;
    advance(p, x);
    return before << 3 ^ *p;
}

#if defined(__aarch64__) || defined(TEST_A64)
U64 product(U32 x, U32 y) { return (U64)x * y; }
U64 difference(U32 x, U32 y) { return 44 - (U64)x * y; }
I64 signed_product(int x, int y) { return (I64)x * y; }
U64 either(U64 x, U64 y) { return x == 64 || y == 2; }
U64 within(U64 x, U64 y) { return x > 9 && y <= x; }
U64 negative(I64 x, I64 y) { return x != -4 && y != -11; }
U64 greater(I64 x, I64 y) { return x >= -10 && y > 10; }
U64 quotient(U64 x, U64 y) { return x / y; }
U32 quotient32(U32 x, U32 y) { return x / y; }
int signed_div32(int x, int y) { return x / y; }
I64 signed_div(I64 x, I64 y) { return x / y; }
U64 remainder64(U64 x, U64 y) { return x % y; }
U64 leading64(U64 x) { return x ? __builtin_clzll(x) : 64; }
I64 read_signed(const int *base, int i) { return base[i]; }
U64 read_wide(const U64 *base, int i) { return base[i]; }
#endif

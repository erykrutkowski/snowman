/* Freestanding functions. The host comparison also includes this file. */
typedef unsigned U;
typedef unsigned long long W;

U swap_bytes(U x) { return __builtin_bswap32(x); }
U swap_short(U x) { return __builtin_bswap16(x); }
int swap_signed(U x) { return (short)__builtin_bswap16(x); }
U swap_pairs(U x) { return ((x & 0x00ff00ff) << 8) | ((x & 0xff00ff00) >> 8); }
U trailing(U x) { return x ? __builtin_ctz(x) : 32; }
U reverse_bits(U x) { return __builtin_bitreverse32(x); }
U insert_field(U x, U y) { return (x & ~0x3f00u) | ((y << 8) & 0x3f00); }
U clear_field(U x) { return x & ~0x7fff0u; }
U add_u8(U x, U y) { return x + (unsigned char)y; }
U add_u16(U x, U y) { return x + (unsigned short)y; }
U add_s8(U x, U y) { return x + (signed char)y; }
U add_s16(U x, U y) { return x + (short)y; }
U tenth(U x) { return x / 10; }
/* The literals must stay negative in recovered comparisons. */
U below(int x, int y) { return x < -200 ? 7 : x > -5000 ? y : 3; }
U below_byte(U x, U y) { return (signed char)x == -112 || (short)y < -1000; }
U between(int x, int y) { return x >= -2000000000 && y <= -101; }
U quotient(U x, U y) { return x / y; }
int signed_quotient(int x, int y) { return x / y; }
U umod(U x, U y) { return x % y; }

float add_f(float x, float y) { return x + y; }
float sub_f(float x, float y) { return x - y; }
float mul_f(float x, float y) { return x * y; }
float div_f(float x, float y) { return x / y; }
float root_f(float x) { return __builtin_sqrtf(x); }
float scale_f(float x) { return x * 2.5f; }
float offset_f(float x) { return x + 1.25f; }
float affine_f(float x, float y, float z) { return x * y + z; }
float from_signed(int x) { return (float)x; }
float from_unsigned(U x) { return (float)x; }
int to_signed_f(float x) { return (int)x; }
U to_unsigned_f(float x) { return (U)x; }
int to_signed_d(double x) { return (int)x; }
U to_unsigned_d(double x) { return (U)x; }
int below_f(float x, float y) { return x < y; }
int above_f(float x, float y) { return x > y; }
int le_f(float x, float y) { return x <= y; }
int equal_zero(float x) { return x == 0; }
double add_d(double x, double y) { return x + y; }
/* Without hard-float, the argument stays in R0 and R1. */
__attribute__((noinline, visibility("hidden"))) double half_d(double x) { return x * 0.5; }
double pass_d(double x) { return half_d(x); }
double diff_d(double x, double y, double z) { return x * y - z; }
double widen(float x) { return (double)x; }
float narrow(double x) { return (float)x; }

#if defined(__aarch64__) || defined(TEST_A64)
float floor_f(float x) { return __builtin_floorf(x); }
double floor_d(double x) { return __builtin_floor(x); }
float ceil_f(float x) { return __builtin_ceilf(x); }
double ceil_d(double x) { return __builtin_ceil(x); }
float trunc_f(float x) { return __builtin_truncf(x); }
double trunc_d(double x) { return __builtin_trunc(x); }
float round_f(float x) { return __builtin_roundf(x); }
double round_d(double x) { return __builtin_round(x); }

// The machine conversion saturates outside the range of a C cast.
// Force each instruction and check against a separate host reference.
#if defined(__aarch64__) && !defined(TEST_A64)
// Route integer bit patterns through the scalar D-register encodings.
// The host compares the results with ordinary unsigned arithmetic.
#define SHIFT(name, op) \
    W name(W x) { W r; __asm__("fmov d16, %1\n" op "\nfmov %0, d16" \
        : "=r"(r) : "r"(x) : "v16"); return r; }
SHIFT(d_shl, "shl d16, d16, #63")
SHIFT(d_sshr, "sshr d16, d16, #11")
SHIFT(d_ushr, "ushr d16, d16, #9")
SHIFT(d_sign, "sshr d16, d16, #64")
#undef SHIFT
#define PAIR(name, op) \
    W name(W x, W y) { W r; __asm__("fmov d16, %1\nfmov d17, %2\n" op "\nfmov %0, d16" \
        : "=r"(r) : "r"(x), "r"(y) : "v16", "v17"); return r; }
PAIR(d_add, "add d16, d16, d17")
PAIR(d_sub, "sub d16, d17, d16")
PAIR(d_ssra, "ssra d16, d17, #13")
PAIR(d_usra, "usra d16, d17, #7")
#undef PAIR
W d_mask(void) {
    W r;
    __asm__("movi d16, #0xff0000ff00ff00ff\nfmov %0, d16" : "=r"(r) : : "v16");
    return r;
}

#define CONVERSION(type, name, input, instruction) \
    type name(input x) { type r; __asm__(instruction : "=r"(r) : "w"(x)); return r; }
#define CONVERSIONS(name, op) \
    CONVERSION(int,       name##_i32_f, float,  op "s %w0, %s1") \
    CONVERSION(U,         name##_u32_f, float,  op "u %w0, %s1") \
    CONVERSION(long long, name##_i64_f, float,  op "s %0, %s1")  \
    CONVERSION(W,         name##_u64_f, float,  op "u %0, %s1")  \
    CONVERSION(int,       name##_i32_d, double, op "s %w0, %d1") \
    CONVERSION(U,         name##_u32_d, double, op "u %w0, %d1") \
    CONVERSION(long long, name##_i64_d, double, op "s %0, %d1")  \
    CONVERSION(W,         name##_u64_d, double, op "u %0, %d1")
CONVERSIONS(floor, "fcvtm")
CONVERSIONS(ceil, "fcvtp")
CONVERSIONS(round, "fcvta")
#undef CONVERSIONS
#undef CONVERSION
#endif

// Clang sometimes implements __builtin_clrsb as EOR, CLZ, SUB. Force
// the single-instruction form only on the foreign side of this test.
U sign_bits(int x) {
#if defined(__aarch64__) && !defined(TEST_A64)
    U result;
    __asm__("cls %w0, %w1" : "=r"(result) : "r"(x));
    return result;
#else
    return __builtin_clrsb(x);
#endif
}
W wide_sign_bits(long long x) {
#if defined(__aarch64__) && !defined(TEST_A64)
    W result;
    __asm__("cls %0, %1" : "=r"(result) : "r"(x));
    return result;
#else
    return __builtin_clrsbll(x);
#endif
}
long long to_long_f(float x) { return (long long)x; }
W to_wide_f(float x) { return (W)x; }
long long to_long_d(double x) { return (long long)x; }
W to_wide_d(double x) { return (W)x; }
/* A small literal must not hide a widening conversion. */
W widen_product(U x) { return x * 100000UL; }
W widen_signed(int x) { return x * 3000L + 5; }
U below_wide(long long x) { return x < -3000000000LL || x > -200; }
W swap_wide(W x) { return __builtin_bswap64(x); }
W trailing_wide(W x) { return x ? __builtin_ctzll(x) : 64; }
W reverse_wide(W x) { return __builtin_bitreverse64(x); }
W tenth_wide(W x) { return x / 10; }
W swap_pairs_wide(W x) { return ((x & 0x00ff00ff00ff00ffULL) << 8) | ((x & 0xff00ff00ff00ff00ULL) >> 8); }
W high_unsigned(W x, W y) { return (W)(((__uint128_t)x * y) >> 64); }
long long high_signed(long long x, long long y) { return (long long)(((__int128_t)x * y) >> 64); }
int range_f(float x, float y) { return x >= 0.0f && x < y; }
int between_d(double x, double y, double z) { return x < y && y < z; }
int positive_f(float x, float y, float z) { return x > 0 && y > 0 && z > 0; }
float negate_f(float x) { return -x; }
float abs_f(float x) { return __builtin_fabsf(x); }
float index_f(const float *p, int i) { return p[i]; }
float choose_f(float x, float y) { return x < y ? x : y; }
float word_as_float(U x) { return __builtin_bit_cast(float, x); }
U float_as_word(float x) { return __builtin_bit_cast(U, x); }
double wide_as_double(W x) { return __builtin_bit_cast(double, x); }
W double_as_wide(double x) { return __builtin_bit_cast(W, x); }
float fused_f(float x, float y, float z) { return __builtin_fmaf(x, y, z); }
double fused_sub(double x, double y, double z) { return __builtin_fma(-x, y, z); }
double fused_neg(double x, double y, double z) { return __builtin_fma(-x, y, -z); }
double fused_diff(double x, double y, double z) { return __builtin_fma(x, y, -z); }
#endif

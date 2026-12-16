/* Freestanding so the same functions work with a cross-compiler and the host. */
typedef unsigned long long Word;

Word mix(Word a, Word b) { return (a ^ (b << 2)) + 7; }
Word pattern(void) { return 0x1234abcd11111111ULL; }
Word clear_upper(Word x) { return (unsigned)x; }
Word extract_byte(Word x) { return (x >> 8) & 255; }
Word alternating(Word x) { return x & 0x00ff00ff00ff00ffULL; }
Word smaller(Word x, Word y) { return x < y; }
Word minimum(Word x, Word y) { return x < y ? x : y; }
Word maximum(Word x, Word y) { return x > y ? x : y; }
long long signed_max(long long x, long long y) { return x > y ? x : y; }
unsigned smallmin(unsigned x, unsigned y) { return x < y ? x : y; }
Word increase(Word x, Word y) { return x < y ? x + 1 : y; }
Word mask(Word x, Word y) { return -(Word)(x == y); }
Word negate_if(Word x, Word y) { return x < y ? -x : x; }
Word flip_if(Word x, Word y) { return x < y ? ~y : x; }
Word rotate(Word x) { return (x >> 13) | (x << 51); }
Word combine(Word x, Word y) { return (x >> 13) | (y << 51); }
long long signed_extract(long long x) { return (signed char)(x >> 12); }
long long wide(int x) { return x; }
Word shift(Word x, Word y) { return x << (y & 63); }
Word rotate_by(Word x, Word y) { return (x >> (y & 63)) | (x << ((-y) & 63)); }
long long arithmetic_shift(long long x, Word y) { return x >> (y & 63); }
Word insert(Word x, Word y) { return (x & ~(255ULL << 12)) | ((y & 255) << 12); }
Word combine32(Word x, unsigned y) { return x + ((Word)y << 3); }

Word stack_slot(Word x) {
    volatile Word v = x;
    return v;
}

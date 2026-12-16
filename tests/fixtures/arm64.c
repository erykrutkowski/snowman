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

Word stack_slot(Word x) {
    volatile Word v = x;
    return v;
}

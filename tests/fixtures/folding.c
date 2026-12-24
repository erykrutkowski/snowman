/* Unsigned arithmetic makes wraparound well-defined. */
unsigned long masked(unsigned long x) {
    return ((x & ~15UL) + 5UL) & 15UL;
}

unsigned long bounded(unsigned long x) {
    return (x & 255UL) < 280UL;
}

unsigned long rotate_fields(unsigned long x) {
    return (x << 9) | (x >> 55);
}

unsigned long combine(unsigned long x, unsigned long y) {
    return (x ^ y) + 3UL;
}

/* A hexadecimal literal with its top bit set is unsigned in C++. */
unsigned long below(long x) {
    return (x < -200) | ((int)x < -5000) << 1 | (x > -3000000000L) << 2 | ((int)x >= -2000000000) << 3;
}

/* A small literal does not widen the other operand. */
unsigned long widen(unsigned x) {
    return x * 100000UL + (unsigned long)((int)x + 5L);
}

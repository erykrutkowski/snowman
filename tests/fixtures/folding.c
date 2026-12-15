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

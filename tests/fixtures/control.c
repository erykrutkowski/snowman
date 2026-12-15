struct Record {
    unsigned code;
    unsigned char tag;
    unsigned long count;
};

unsigned long accumulate(const struct Record *records, unsigned n) {
    unsigned long sum = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (records[i].tag == 0) continue;
        if (records[i].count > 1000) break;
        sum += records[i].count;
    }
    return sum;
}

unsigned dispatch(unsigned value) {
    switch (value) {
        case 0: return 7;
        case 1: return 11;
        case 2: return 5;
        case 4: return 3;
        case 9: return 6;
        default: return 0;
    }
}

__attribute__((noinline)) unsigned add_pair(unsigned a, unsigned b) {
    return a + b;
}

unsigned twice(unsigned x) {
    return add_pair(x, x);
}

const char *message(void) {
    return "quote \" slash \\ tab\tend";
}

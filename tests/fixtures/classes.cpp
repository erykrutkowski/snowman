namespace sample {
struct Counter {
    unsigned base;
    virtual unsigned add(unsigned value) const;
    unsigned add(unsigned x, unsigned y) const;
};

unsigned Counter::add(unsigned value) const {
    return base + value;
}

unsigned Counter::add(unsigned x, unsigned y) const {
    return base + x + y;
}

template<class T>
T smaller(T a, T b) {
    return a < b ? a : b;
}

template unsigned smaller<unsigned>(unsigned, unsigned);
} // namespace sample

extern "C" unsigned invoke(const sample::Counter *counter, unsigned x) {
    return counter->add(x);
}

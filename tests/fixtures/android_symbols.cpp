/* Freestanding symbol examples with the register layout of a JNI static method. */
namespace sample {
struct Counter {
    unsigned value;
    unsigned add(unsigned delta) const;
};
unsigned Counter::add(unsigned delta) const { return value + delta; }
}

extern "C" int Java_sample_Counter_lowByte(void *, void *, int a, int b) {
    return (a ^ b) & 255;
}

extern "C" int Java_sample_Counter_add(int a, int b) { return a + b; }
extern "C" int ordinary(int a) { return a + 1; }

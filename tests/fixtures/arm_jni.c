/* Freestanding JNI calling convention examples. No JDK or runtime required. */
typedef void *Ref;
typedef unsigned Word;

Word Java_sample_Counter_skip(Ref env, Ref self, Word first, Word second) {
    return second ^ 37;
}
Word Java_sample_Counter_pick__II(Ref env, Ref self, Word first, Word second) {
    return second ^ 11;
}
Word Java_sample_Counter_tail__I_3BI(Ref env, Ref self, Word x, Ref bytes, Word y) {
    return x ^ y;
}
Word Java_sample_Counter_string__Ljava_lang_String_2I(Ref env, Ref self, Ref text, Word index) {
    return index ^ 15;
}
Word Java_sample_Counter_arrays___3_3DI(Ref env, Ref self, Ref matrix, Word column) {
    return column ^ 23;
}
Word Java_sample_Outer_00024Inner__1mix__II(Ref env, Ref self, Word x, Word y) {
    return (x & y) ^ 55;
}
float Java_sample_Counter_add__FI(Ref env, Ref self, float x, int y) {
    return x + (float)y;
}
float Java_sample_Counter_last__FF(Ref env, Ref self, float x, float y) {
    return y + 1.0f;
}
double Java_sample_Counter_scale__D(Ref env, Ref self, double x) {
    return x * 2.5;
}
/* A primitive-only entry with the prefix-free layout of @CriticalNative. */
Word Java_sample_Counter_fast__II(Word x, Word y) {
    return x ^ y;
}
Word Java_sample_Counter_third__III(Word a, Word b, Word c) {
    return c ^ 19;
}

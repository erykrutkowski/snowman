/* Mismatched and invalid names must not manufacture JNI parameter layouts. */
#define CONTROL(name) unsigned name(unsigned a, unsigned b, unsigned c, unsigned d) { return d ^ 83; }
CONTROL(ordinary_gap)
CONTROL(Java_MissingMethod)
CONTROL(Java_demo_Bad_missing__Lbroken)
CONTROL(Java_demo_Bad_array___3V)
CONTROL(Java_demo_Bad_escape_00gh1__II)
CONTROL(Java_demo_Bad_short__I)
CONTROL(Java_demo_Bad_empty__)
CONTROL(Java_demo_Bad_array___3)
CONTROL(Java_demo_Bad_object__L_2)
CONTROL(Java_demo_Bad_conflicting__II)
extern __typeof__(Java_demo_Bad_conflicting__II) Java_demo_Bad_alias__DD
    __attribute__((alias("Java_demo_Bad_conflicting__II")));

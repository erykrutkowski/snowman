/* Only decompiled. Model pointer-table shapes independently of a JDK. */
typedef void *Ref;
typedef int (*One)(Ref *);
typedef int (*Two)(Ref *, Ref);
typedef int (*Three)(Ref *, Ref, Ref);
typedef int (*Four)(Ref *, Ref, Ref, int);

#ifndef NEGATIVE_CONTROLS
int Java_sample_Table_version(Ref *env, Ref owner) {
    return ((One *)*env)[4](env) + 1;
}

int Java_sample_Table_utf(Ref *env, Ref owner, Ref text) {
    return ((Two *)*env)[168](env, text) + 2;
}

int Java_sample_Table_same(Ref *env, Ref owner, Ref a, Ref b) {
    return ((Three *)*env)[24](env, a, b) + 3;
}

int Java_sample_Table_bind(Ref *env, Ref owner, Ref methods) {
    return ((Four *)*env)[215](env, owner, methods, 7) + 4;
}

#else
/* The same displacement is insufficient in each of these controls. */
int ordinary_table(Ref *env, Ref owner, Ref array) {
    return ((Two *)*env)[171](env, array) + 5;
}

int Java_sample_Control_source(Ref *env, Ref *other, Ref array) {
    return ((Two *)*other)[171](env, array) + 6;
}

int Java_sample_Control_receiver(Ref *env, Ref *other, Ref array) {
    return ((Two *)*env)[171](other, array) + 7;
}

int Java_sample_Control_single(Ref *env, Ref owner, Ref array) {
    return ((Two *)env)[171](env, array) + 8;
}

int Java_sample_Control_reserved(Ref *env, Ref owner, Ref array) {
    return ((Two *)*env)[2](env, array) + 9;
}

int Java_sample_Control_variadic(Ref *env, Ref owner, Ref array) {
    return ((Two *)*env)[34](env, array) + 10;
}

int Java_sample_Control_second(Ref *env, Ref owner, Ref array) {
    int first = ((Two *)*env)[2](env, owner);
    return first + ((Two *)*env)[171](env, array);
}
#endif

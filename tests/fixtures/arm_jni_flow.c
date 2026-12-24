/* Only decompiled. Interface pointers that reach a call in indirect ways. */
#define NOINLINE __attribute__((noinline))
#define CALL(pointer, index, result, ...) ((result (*)(__VA_ARGS__))(*(pointer))[index])
typedef void *Ref;
typedef long long Long;
typedef void ***Interface; /* JNIEnv * or JavaVM * */

int work(int);
Interface unknown(void);

static Interface machine;
static Ref type, method;

/* The environment comes from an output parameter and from a return value. */
NOINLINE static Interface environment(void) {
    Interface env = 0;
    int status = CALL(machine, 6, int, Interface, Interface *, int)(machine, &env, 0x10006);
    if (status == -2 && CALL(machine, 4, int, Interface, Interface *, Ref)(machine, &env, 0)) return 0;
    return env;
}

/* All callers pass the environment. */
NOINLINE static void raise_error(Interface env, const char *name, const char *text) {
    Ref found = CALL(env, 6, Ref, Interface, const char *)(env, name);
    if (found) CALL(env, 14, int, Interface, Ref, const char *)(env, found, text);
}

/* A method known only through a global variable. */
void on_event(int code, Long when, float value) {
    Interface env = environment();
    if (!env) return;
    CALL(env, 141, void, Interface, Ref, Ref, ...)(env, type, method, code, when, value);
    if (CALL(env, 228, unsigned char, Interface)(env)) CALL(env, 17, void, Interface)(env);
}

static int open_file(Interface env, Ref owner, Ref path) {
    const char *text = CALL(env, 169, const char *, Interface, Ref, unsigned char *)(env, path, 0);
    if (!text) {
        raise_error(env, "java/lang/OutOfMemoryError", "path");
        return -1;
    }
    int result = work(text[0]);
    CALL(env, 170, void, Interface, Ref, const char *)(env, path, text);
    return result;
}

double kept_x;
float kept_y;
Long kept_when;
int kept_kind;
static void place(Interface env, Ref owner, double x, float y, Long when, int kind) {
    kept_x = x;
    kept_y = y;
    kept_when = when;
    kept_kind = kind;
}

static Ref describe(Interface env, Ref owner) {
    return CALL(env, 167, Ref, Interface, const char *)(env, "flow");
}

static struct {
    const char *name, *type;
    void *function;
} methods[] = {
    {"openFile", "(Ljava/lang/String;)I", (void *)open_file},
    {"place", "(DFJI)V", (void *)place},
    {"describe", "()Ljava/lang/String;", (void *)describe},
    {"broken", "(DFJI", (void *)place},
};

int JNI_OnLoad(Interface vm, void *reserved) {
    Interface env;
    machine = vm;
    if (CALL(vm, 6, int, Interface, Interface *, int)(vm, &env, 0x10006)) return -1;
    Ref found = CALL(env, 6, Ref, Interface, const char *)(env, "sample/Flow");
    type = CALL(env, 21, Ref, Interface, Ref)(env, found);
    method = CALL(env, 113, Ref, Interface, Ref, const char *, const char *)(env, found, "onEvent", "(IJF)V");
    if (CALL(env, 215, int, Interface, Ref, void *, int)(env, found, methods, 4)) return -1;
    return 0x10006;
}

/* The same displacements without a proof that the pointer is right. */
NOINLINE static int either(Interface table, Ref array) {
    return CALL(table, 171, int, Interface, Ref)(table, array) + 1;
}
int Java_sample_Flow_mixed(Interface env, Ref owner, Ref array, Interface other) {
    return either(env, array) * either(other, array);
}
int Java_sample_Flow_replaced(Interface env, Ref owner, Ref array, int replace) {
    if (replace) env = unknown();
    return CALL(env, 171, int, Interface, Ref)(env, array) + 2;
}

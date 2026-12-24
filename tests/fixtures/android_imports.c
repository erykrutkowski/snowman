/* Imports, pointers in the GOT, tail calls and jump tables of a shared library. */
#define NOINLINE __attribute__((noinline))

int log_print(const char *format, ...);
int refill(int *buffer, int size);
__attribute__((noreturn)) void abort(void);

int convert(int x);
void notify(int code, int value);

int counter;
static int hidden_state[4];

NOINLINE void report(int x) {
    log_print("value %d", x);
    counter++;
}

int checked(int *p) {
    if (!p) abort();
    return p[1] + 5;
}

/* Nothing after a call of this function can be reached. */
NOINLINE static void fail(int code) {
    log_print("failed %d", code);
    abort();
}

int guarded(int *p, int n) {
    if (n < 0) fail(n);
    return p[n] * 2;
}

/* The argument of the first call is already in its register. */
void relay(int x) {
    notify(3, convert(x));
}

void relay_constant(void) {
    notify(4, convert(9));
}

int forward(int *p, int n) {
    return refill(p + 2, n * 3);
}

NOINLINE int local_target(int *p, int n) {
    p[n] = n;
    return p[0] - n;
}

int local_tail(int *p, int n) {
    p[1] = 9;
    return local_target(p, n + 1);
}

int *state(int i) {
    return &hidden_state[i & 3];
}

int choose(int x, int *p) {
    switch (x) {
        case 1: return p[3] * 3;
        case 2: report(2); return 10;
        case 3: return p[5] ^ 77;
        case 4: report(4); return 20;
        case 5: return p[7] - p[1];
        case 6: report(6); return 30;
        case 7: return p[2] / 16;
        case 8: report(8); return 40;
        case 9: return p[6] + 1234;
        case 10: report(10); return 50;
        case 11: return p[8] * p[9];
        default: return -1;
    }
}

/* Accesses of one address with different sizes. */
long long sizes(unsigned long long *p, unsigned long long v) {
    *(volatile unsigned long long *)p = v;
    *(volatile unsigned char *)p = 7;
    return *(volatile unsigned short *)p;
}

/* A branch to a function pointer is a call as well. */
struct ops {
    int (*first)(struct ops *, int);
    int (*second)(struct ops *, int);
};
int dispatch(struct ops *ops, int x) {
    return ops->second(ops, x + 7);
}
int apply(int (*function)(int), int x) {
    return function(x);
}

/* A pointer to a Thumb function is an odd number. */
void set_handler(void (*handler)(int));
void install(void) {
    set_handler(report);
}

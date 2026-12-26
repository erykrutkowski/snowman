/* Calls with variable arguments, calls of library functions, and results that
 * the program passes on or ignores. Freestanding, for A64 and 32-bit ARM. */
typedef __SIZE_TYPE__ Size;
#define NOINLINE __attribute__((noinline))

#ifndef HOST
int snprintf(char *, Size, const char *, ...);
int vsnprintf(char *, Size, const char *, __builtin_va_list);
int sscanf(const char *, const char *, ...);
void *malloc(Size);
void *memcpy(void *, const void *, Size);
void *memset(void *, int, Size);
Size strlen(const char *);
int strcmp(const char *, const char *);
long strtol(const char *, char **, int);
double ldexp(double, int);
#endif

/* The format string gives the number, the order and the types. */
int mixed(char *out, Size n, int a, unsigned b, long c, double d) {
    if (a > 3) return snprintf(out, n, "%d %u %ld %.3f", a, b, c, d);
    return a + b;
}
int interleaved(char *out, Size n, double x, int a, float y, const char *s) {
    return snprintf(out, n, "%g %d %.2f %s %c %%", x, a, y, s, a & 15 | 'A');
}
int on_stack(char *out, Size n, int a, int b, int c, int d) {
    return snprintf(out, n, "%d %d %d %d %d %d %d %d", a, b, c, d, a + b, c - d, a ^ c, b & d);
}
int doubles_on_stack(char *out, Size n, double a, double b) {
    return snprintf(out, n, "%g %g %g %g %g %g %g %g %g %g", a, b, a + b, a - b, a * 2, b * 2, a * 3, b * 3, a * 4, b * 4);
}
int sizes(char *out, Size n, long long a, unsigned b) {
    return snprintf(out, n, "%hhd %hu %lld %llx %zu %#x", (signed char)b, (unsigned short)b, a, a + 1, n, b);
}
int width(char *out, Size n, int a, double x) {
    return snprintf(out, n, "%*d %-*.*f|", 9, a, 12, 3, x);
}
int shared(char *out, Size n, int a) {
    const char *message = a > 0 ? "first %d" : "second %d";
    return snprintf(out, n, message, a);
}
int scan(const char *s) {
    int a;
    double b;
    if (sscanf(s, "%d %lf", &a, &b) != 2) return -1;
    return a * 100 + (int)b;
}

/* Variadic functions of the program. */
NOINLINE int message(char *out, Size n, const char *format, ...) {
    __builtin_va_list list;
    __builtin_va_start(list, format);
    int result = vsnprintf(out, n, format, list);
    __builtin_va_end(list);
    return result;
}
NOINLINE int sum(int n, ...) {
    __builtin_va_list list;
    int result = 0;
    __builtin_va_start(list, n);
    while (n-- > 0) result += __builtin_va_arg(list, int);
    __builtin_va_end(list);
    return result;
}
int messages(char *out, Size n, int a, double x) {
    if (a < 0) return message(out, n, "negative");
    if (a > 100) return message(out, n, "%g is too large", x);
    return message(out, n, "%d: %g", a, x);
}
int sums(int a, int b) {
    return a > b ? sum(3, a, b, 7) : sum(1, b);
}

/* A result goes to the next call, or nobody uses it. */
struct Table { int columns, rows, size, used; char *data; };
NOINLINE unsigned table_size(const struct Table *table) { return table->columns * table->rows; }
NOINLINE void *allocate(int n) { return malloc((Size)n); }
NOINLINE void clear(void *data, int value, int n) { memset(data, value, (Size)n); }
void *make_data(const struct Table *table) {
    void *data = allocate(table_size(table));
    if (data) clear(data, table->used, table_size(table));
    return data;
}
NOINLINE int flush(struct Table *table) {
    if (!table->data) return 0;
    memset(table->data, 0, table->used);
    table->used = 0;
    return 1;
}
NOINLINE void append(struct Table *table, char c) {
    if (table->used >= table->size) flush(table);
    table->data[table->used++] = c;
}
NOINLINE void append_twice(struct Table *table, char c) {
    append(table, c);
    append(table, c + 1);
}
int appended(struct Table *table, int c) {
    append_twice(table, c);
    append(table, c + 2);
    return table->used;
}

/* Library functions. */
Size copy(char *out, const char *s) {
    Size n = strlen(s);
    memcpy(out, s, n + 1);
    return n;
}
long parse(const char *s) {
    char *end;
    long value = strtol(s, &end, 10);
    return *end ? -1 : value;
}
int same(const char *a, const char *b) { return strcmp(a, b) == 0; }
double scaled(double x, int n) { return ldexp(x, n) + 1; }

/* The numbers in a structure with pointers are still numbers. */
struct Body {
    struct Body *next;
    struct Body *parent;
    double mass, position;
};
double weigh(struct Body *body) {
    double total = 0;
    while (body) {
        double moment = body->mass * body->position;
        if (body->parent) moment += body->parent->mass;
        body->position = moment;
        total += moment;
        body = body->next;
    }
    return total;
}
NOINLINE void push(struct Body *body, double way) { body->position += way; }
void push_all(struct Body *body, double way) {
    for (; body->next; body = body->next) push(body, way);
    body->mass = way;
}

/* The sum is the result, not the address that moves over the numbers. */
double add_up(const double *p, int n) {
    double total = 0;
    for (int i = 0; i < n; ++i) total += p[i];
    return total;
}
/* Here the caller needs the address. */
NOINLINE double *fill(double *p, double end) {
    double value = 0;
    do {
        *p++ = value;
        value += 1;
    } while (value < end);
    return p;
}
double *fill_twice(double *p, double end) {
    p = fill(p, end);
    *p = end;
    return fill(p + 1, end);
}

/* An argument on the stack proves the ignored ones before it. */
long ninth(long a, long b, long c, long d, long e, long f, long g, long h, long i) { return a * 3 - i; }
long last_two(long a, long b, long c, long d, long e, long f, long g, long h, long i, char *text) {
    *text = 'a' + (i & 15);
    return i - 1;
}
double ninth_number(double a, double b, double c, double d, double e, double f, double g, double h, double i) { return a - i; }

/* Other functions change the variables through addresses in the memory. */
struct Pair {
    int *first;
    long *second;
};
NOINLINE void change(struct Pair *pair) {
    *pair->first += 5;
    *pair->second *= 3;
}
long captured(int n) {
    int x = n + 1;
    long y = n * 2L;
    struct Pair pair = {&x, &y};
    change(&pair);
    return x * 100L + y;
}
/* A list of local variables. */
struct Item {
    struct Item *next;
    long number;
};
long walk(long a, long b, int n) {
    struct Item items[3] = {{&items[1], a}, {&items[2], b}, {&items[0], 5}};
    struct Item *item = items;
    long sum = 0;
    while (n-- > 0) {
        sum = sum * 3 + item->number;
        item->number += n;
        item = item->next;
    }
    return sum + items[1].number;
}

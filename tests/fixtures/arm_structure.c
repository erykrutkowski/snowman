/* Control flow that a compiler turns into jumps between small blocks. */
#ifndef HOST
int step(int value);
#endif
#define KEEP __attribute__((noinline))

KEEP int both(int a, int b) {
    int z = 1;
    if (a == 0 && b > 3) z = step(b);
    return z + a;
}

KEEP int either(int a, int b) {
    int z = 1;
    if (a == 0 || b > 3) z = step(b);
    return z + a;
}

KEEP int mixed(int a, int b, int c) {
    int z;
    if (a == 0 && (b > 3 || c < 5)) z = step(a);
    else z = step(b + 1);
    return z + c;
}

KEEP int nested(int a, int b) {
    int z = 1;
    if (a % 9 == 0) {
        if (b > 3) z = step(a - b);
    }
    return z + a;
}

KEEP int guards(int a, int b, int c) {
    if (a < 0) return -1;
    step(a);
    if (b < 0) return -2;
    step(b);
    if (c < 0) return -3;
    step(c);
    return a + b + c;
}

KEEP int chain(int a, int b) {
    if (a == 1) return step(b);
    if (a == 2) {
        if (b) step(1);
        else step(2);
    } else if (a == 3) {
        step(7);
    }
    return 5;
}

KEEP int leave_loop(int a, int b) {
    int z = 1;
    for (int i = 0; i < a; ++i) {
        if (i == b) continue;
        if (i == 7) break;
        z += step(i);
    }
    return z;
}

/* The compiler puts the result for a match after the loop. */
KEEP const int *find(const int *list, int n, int value) {
    while (n > 0) {
        if (*list == value) return list;
        ++list;
        --n;
        step(n);
    }
    return 0;
}

KEEP int until(int a, int b) {
    int z = 0;
    do {
        z += step(a);
        if (z & 1) a += 2;
        else ++a;
    } while (a < b && z < 1000);
    return z;
}

KEEP int table(int a, int b) {
    int z = b;
    switch (a) {
    case 0: z += step(1); break;
    case 1: z -= step(2); break;
    case 2: z ^= step(3); break;
    case 3: return step(4);
    case 4: z *= step(5); /* fall through */
    case 5: z += step(6); break;
    case 6: z |= step(8); break;
    case 7: z &= step(9); break;
    case 9: break;
    case 10: z += 3; break;
    case 11: z += step(10); break;
    case 12: z -= 20; break;
    case 13: z ^= step(11); break;
    case 14: z += step(12); break;
    case 15: z -= step(13); break;
    default: z = step(7);
    }
    return z;
}

/* Only one case can run. Without optimization, the others are still there. */
KEEP int known(int a) {
    int kind = 3, z = a;
    switch (kind) {
    case 0: z += step(10); break;
    case 1: z -= step(11); break;
    case 2: z ^= step(12); break;
    case 3: z |= step(13); break;
    case 4: z &= step(14); break;
    case 5: z *= step(15); break;
    case 6: z += step(16); break;
    case 7: z -= step(17); break;
    case 8: z ^= step(18); break;
    case 9: z |= step(19); break;
    case 10: z &= step(20); break;
    case 11: z *= step(21); break;
    case 12: z += step(22); break;
    case 13: z -= step(23); break;
    case 14: z ^= step(24); break;
    }
    if (kind == 4) z = step(25);
    return z;
}

/* The numbers are not the addresses of strings. */
KEEP int numbers(int a) {
    int y = 700;
    if (a > 1) y = y;
    if (a > 2) y = 800;
    return y + a;
}

/* A jump into a loop has no form without goto. */
KEEP int enter_loop(int a, int b) {
    int z = 0;
    if (a > b) goto middle;
    while (z < b) {
        z += step(a);
        if (z == 5) break;
    middle:
        if (a & 1 && step(z) > 3) z += 2;
        ++z;
    }
    return z;
}

/* Errors at several places share the end. */
KEEP int clean_up(int a, int b) {
    int result = -1;
    if (step(a) == 3) goto end;
    if (b > 2) {
        if (step(b) == 4) goto end;
        result = step(a + b);
    }
    if (result > 100) goto end;
    result += 2;
end:
    step(99);
    return result;
}

const char *const names[] = {
    "alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu", "nu",
    "xi", "omicron", "pi", "rho", "sigma", "tau", "upsilon", "phi", "chi", "psi", "omega", "a longer string",
    "another string that covers more small addresses", "and one more string, so that there is enough text here",
    "the last string goes on for a while because the numbers above must be inside of the constants of the library",
};

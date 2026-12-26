"""Decompile generated C programs and compare the recovered code with the original.

Every program is well defined C with loops, jumps, switches, calls and memory
accesses in random combinations. Clang builds it for ARM at several levels of
optimization. The recovered pseudocode and the original C then run on the build
host with the same inputs. The ARM code itself is never executed. With --numbers
the programs also use the bits of floating-point numbers as integers.
For arm and thumb, the C++ compiler must be able to build 32-bit x86 programs.

  random_programs.py nocode llvm-bin c++ out [--seeds=0-9] [--target=arm64,arm,thumb] [--levels=O0,O2] [--numbers]
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import random
import re
import subprocess
import sys

from corpus import command, FIXTURES
from images import run
from semantics import PRELUDE

TARGETS = {
    "arm64": ["--target=aarch64-linux-android24"],
    # Integer NEON instructions stay assembly on 32-bit ARM.
    "arm": ["--target=armv7a-linux-androideabi24", "-mcpu=cortex-a15", "-mfpu=vfpv3-d16", "-marm"],
    "thumb": ["--target=armv7a-linux-androideabi24", "-mcpu=cortex-a15", "-mfpu=vfpv3-d16", "-mthumb"],
}
LEVELS = ("O0", "O1", "O2", "O3", "Os", "Oz")
WORDS = ("uint32_t", "int32_t", "uint64_t", "int64_t")
SMALL = ("uint8_t", "int8_t", "uint16_t", "int16_t")
CONSTANTS = (0, 1, 2, 3, 7, 8, 15, 31, 100, 255, 256, 1000, 0xffff, 0x10000, 0x7fffffff, 0x80000000, 0xffffffff)
ELEMENTS = 16


class Program:
    """A set of functions f0, f1... Each one can call those before it."""

    def __init__(self, seed, wide=True, reals=True):
        self.random = random.Random(seed)
        self.types = WORDS if wide else WORDS[:2]
        self.reals = reals
        self.functions = []
        self.signatures = []
        for _ in range(6):
            self.function()

    def pick(self, *choices):
        return self.random.choice(choices)

    def chance(self, percent):
        return self.random.randrange(100) < percent

    # Expressions. Unsigned arithmetic, masked shifts and nonzero divisors
    # keep the C code free of undefined behavior.
    def value(self, depth=2):
        if depth <= 0 or self.chance(20):
            return self.leaf()
        kind = self.random.randrange(17)
        u = self.pick(*(t for t in self.types if t[0] == "u"))
        a = self.value(depth - 1)
        if kind < 6:
            return f"({u})(({u}){a} {self.pick('+', '-', '*', '&', '|', '^')} ({u}){self.value(depth - 1)})"
        if kind < 9:
            t = self.pick(*self.types)
            return f"({t})(({t}){a} {'<<' if t[0] == 'u' and self.chance(50) else '>>'} ({self.amount()} & {31 if '32' in t else 63}))"
        if kind == 9:
            return f"({u}){a} {self.pick('/', '%')} (({u}){self.leaf()} | 1)"
        if kind == 10:
            t = self.pick(*(t for t in self.types if t[0] == "i"))
            return f"({t}){a} {self.pick('/', '%')} ({t})(({self.leaf()} & 63) + {self.pick(1, 2, 3, 10)})"
        if kind == 11:
            return f"({self.condition(1)} ? ({u}){a} : ({u}){self.value(depth - 1)})"
        if kind == 12:
            return f"({self.pick(*SMALL, *self.types)}){a}"
        if kind == 13:
            return f"({u})~({u}){a}"
        if kind == 14:
            return f"(uint32_t)({self.condition(1)})"
        if kind == 15 and self.pointer:
            return f"p[{self.leaf()} & {ELEMENTS - 1}]"
        if kind == 16 and self.reals and self.real:
            return f"(int32_t)({self.number(1)} > {self.number(1)})"
        return a

    def leaf(self):
        if self.chance(25):
            return f"{self.pick(*CONSTANTS)}u"
        return self.pick(*self.locals)

    def amount(self):
        return str(self.random.randrange(32)) if self.chance(60) else self.leaf()

    def number(self, depth):
        if depth <= 0:
            return self.pick("r", "s", f"(double)(int32_t){self.leaf()}", "0.5", "-3.25", "1000.0")
        return f"({self.number(depth - 1)} {self.pick('+', '-', '*')} {self.number(depth - 1)})"

    def condition(self, depth=2):
        if depth > 1 and self.chance(35):
            return f"({self.condition(depth - 1)} {self.pick('&&', '||')} {self.condition(depth - 1)})"
        if self.chance(15):
            return f"({self.leaf()} & {1 << self.random.randrange(16)}u) {self.pick('==', '!=')} 0"
        t = self.pick(*self.types)
        return f"({t}){self.value(1)} {self.pick('<', '<=', '>', '>=', '==', '!=')} ({t}){self.leaf()}"

    # Statements. Every loop consumes the same limited fuel.
    def block(self, depth, loop, count=None):
        return "".join(self.statement(depth, loop) for _ in range(count or self.random.randrange(1, 4)))

    def statement(self, depth, loop):
        kind = self.random.randrange(24)
        if depth <= 0:
            kind = kind % 8 if kind < 20 else kind
        if kind < 5:
            v = self.pick(*self.locals)
            return f"{v} = {self.value()};\n"
        if kind == 5:
            return f"{self.pick(*self.locals)} {self.pick('+=', '-=', '^=', '|=', '&=')} {self.value(1)};\n"
        if kind == 6 and self.pointer:
            return f"p[{self.leaf()} & {ELEMENTS - 1}] = {self.value()};\n"
        if kind == 7 and self.reals and self.real:
            return f"{self.pick('r', 's')} = {self.number(2)};\n"
        if kind == 8 and self.buffer and self.chance(60):
            return f"u[{self.leaf()} & {ELEMENTS - 1}] = {self.value()};\n{self.pick(*self.locals)} += u[{self.random.randrange(ELEMENTS)}];\n"
        if kind == 8 and self.array:
            return f"t[{self.leaf()} & 7] = {self.value()};\n{self.pick(*self.locals)} ^= t[{self.leaf()} & 7];\n"
        if kind == 9 and self.signatures:
            return self.call()
        if kind < 13:
            other = f" else {{\n{self.block(depth - 1, loop)}}}" if self.chance(45) else ""
            return f"if ({self.condition()}) {{\n{self.block(depth - 1, loop)}}}{other}\n"
        if kind < 15:
            return f"while ({self.condition()} && fuel-- > 0) {{\n{self.block(depth - 1, True)}}}\n"
        if kind == 15:
            return f"do {{\n{self.block(depth - 1, True)}}} while ({self.condition()} && fuel-- > 0);\n"
        if kind == 16:
            i = f"i{depth}"
            body = self.block(depth - 1, True)
            return f"for (uint32_t {i} = 0; {i} < {self.random.randrange(2, ELEMENTS + 1)} && fuel-- > 0; ++{i}) {{\n{body}{self.pick(*self.locals)} += {i};\n}}\n"
        if kind < 19:
            # Compilers need a dozen cases for a table of jump targets.
            count = self.random.randrange(13, 20) if self.chance(30) else self.random.randrange(3, 10)
            text = f"switch ((uint32_t){self.leaf()}{self.pick('', f' % {count + 1}u', ' & 15')}) {{\n"
            for i in range(count):
                if not self.chance(12):
                    text += f"case {i}:\n"
                if self.chance(70):
                    text += self.block(depth - 1, loop, 1) + ("break;\n" if self.chance(75) else "")
            return text + (f"default:\n{self.block(depth - 1, loop, 1)}" if self.chance(60) else "") + ";\n}\n"
        if kind == 19:
            label = f"l{self.labels}"
            self.labels += 1
            return f"if ({self.condition()}) goto {label};\n{self.block(depth - 1, loop)}{label}:;\n"
        if kind == 20 and loop:
            return f"if ({self.condition()}) break;\n"
        if kind == 21 and loop:
            return f"if ({self.condition()}) continue;\n"
        if kind == 22 and self.chance(50):
            return f"if ({self.condition()}) return {self.pick(*self.locals)};\n"
        if kind == 23 and self.labels and self.chance(60):
            return f"if ({self.condition(1)}) goto last;\n"
        return f"{self.pick(*self.locals)} += {self.leaf()};\n"

    def call(self):
        name, _, parameters = self.pick(*self.signatures)
        arguments = []
        for t in parameters:
            if t[-1] == "*" and not self.pointer and not self.buffer:
                return ""
            pointer = "u" if self.buffer and (not self.pointer or self.chance(50)) else "p"
            arguments.append(f"({t}){pointer}" if t[-1] == "*" else f"({t}){'r' if t == 'double' and self.real else self.leaf()}")
        return f"{self.pick(*self.locals)} ^= {name}({', '.join(arguments)});\n"

    def function(self):
        name = f"f{len(self.functions)}"
        parameters = [self.pick(*self.types, *SMALL) for _ in range(self.random.randrange(1, 5))]
        self.pointer = self.chance(60)
        self.real = self.reals and self.chance(35)
        first = self.begin()
        self.array = self.chance(25)
        self.buffer = self.chance(30)
        self.labels = 0
        self.locals = [f"a{i}" for i in range(len(parameters))] + ["x", "y", "z"]
        result = self.pick(*self.types)
        names = [f"{t} a{i}" for i, t in enumerate(parameters)]
        kinds = list(parameters)
        if self.pointer:
            element = self.pick(*self.types, *SMALL)
            names.insert(0, f"{element} *p")
            kinds.insert(0, element + " *")
        if self.real:
            names += ["double r", "double s"]
            kinds += ["double", "double"]
        lines = [f"{result} {name}({', '.join(names)}) {{", "int32_t fuel = 40;"]
        lines += [f"{self.pick(*self.types)} {v} = {self.pick('a0', *map(str, CONSTANTS[:12]))};" for v in "xyz"]
        if self.array:
            lines.append(f"{self.pick('uint32_t', self.types[-1])} t[8] = {{0}};")
        if self.buffer:
            # A callee can use elements of any size.
            lines.append(f"{self.pick(*self.types[-2:])} u[{ELEMENTS}] = {{(uint32_t)a0}};")
        lines += first
        body = self.block(3, False, self.random.randrange(3, 7))
        text = "\n".join(lines) + "\n" + body
        if "goto last" in body:
            text += "last:;\n"
        end = (" + (uint32_t)(r < s)" if self.real else "") + self.end()
        self.functions.append(f"__attribute__((noinline)) {text}return x ^ ({result})y + ({result})z{end};\n}}\n")
        self.signatures.append((name, result, kinds))

    # Other kinds of programs have more variables.
    def begin(self):
        return []

    def end(self):
        return ""

    def source(self):
        return "\n".join(self.functions)


class Numbers(Program):
    """A program that moves numbers between registers of both kinds and the memory."""

    # The compilers and processors choose different bits for NaN. The numbers
    # stay small enough that calculations never produce one.
    HELPERS = """
#define HELPER static inline __attribute__((always_inline))
HELPER uint64_t bits(double v) { uint64_t r; __builtin_memcpy(&r, &v, sizeof r); return r; }
HELPER uint32_t word(float v) { uint32_t r; __builtin_memcpy(&r, &v, sizeof r); return r; }
HELPER double real(uint64_t v) { double r; v &= 0xbfffffffffffffffull; __builtin_memcpy(&r, &v, sizeof r); return r; }
HELPER float single(uint32_t v) { float r; v &= 0xbfffffffu; __builtin_memcpy(&r, &v, sizeof r); return r; }
HELPER double limited(double v) { return v > -1e9 && v < 1e9 ? v : 0.5; }
struct Item { struct Item *next; double number; uint64_t count; };
"""

    def value(self, depth=2):
        if self.real and self.chance(20):
            return self.pick(f"bits({self.number(1)})", f"word((float){self.number(1)})", "bits(q)", "bits(item->number)", "item->count",
                             f"((uint64_t *)p)[{self.leaf()} & 7]" if self.pointer else "bits(r)")
        return super().value(depth)

    def number(self, depth):
        if self.chance(30):
            return self.pick("q", "(double)g", "item->number", f"real({self.leaf()})", f"(double)single({self.leaf()})",
                             f"({self.condition(1)} ? r : q)", "item->next->number", "real(item->count)")
        # GCC 13 evaluates 0.0 - (double)0 as -0.0.
        return super().number(depth).replace("(double)(int32_t)0u", "(double)(int32_t)2u")

    def statement(self, depth, loop):
        if self.real and self.chance(30):
            return self.pick(f"q = limited({self.number(2)});\n", f"g = (float)limited({self.number(1)});\n", "s = q;\n", "q = r;\n",
                             "item = item->next;\n", f"item->number = limited({self.number(1)});\n", f"item->count = {self.value(1)};\n",
                             "item->count = bits(q);\n", f"q = {self.pick('real', '(double)(int32_t)')}({self.leaf()});\n",
                             f"((double *)p)[{self.leaf()} & 7] = {self.pick('r', 'q')};\n" if self.pointer else "r = s;\n")
        text = super().statement(depth, loop)
        return re.sub(r"^([rs]) = (.*);$", r"\1 = limited(\2);", text, flags=re.M)

    def begin(self):
        self.real = True
        return ["double q = r;", "float g = 1;", "struct Item items[3] = {{&items[1], r, 1}, {&items[2], s, 2}, {&items[0], 0.25, 3}};",
                "struct Item *item = items;"]

    def end(self):
        return " + bits(q) + word(g) + bits(items[1].number) + item->count"

    def source(self):
        return self.HELPERS + super().source()


MAIN = """
static const uint64_t VALUES[] = {0, 1, 2, 5, 9, 31, 255, 0x7fffffff, 0x80000000u, 0xffffffffu, 0x123456789abcdef0ull,
                                  0x8000000000000000ull, 0xffffffffffffffffull};
static const double REALS[] = {0, 1, -2.5, 1e10, 0.125};
alignas(16) static uint64_t left[ELEMENTS * 2], right[ELEMENTS * 2];
static void fill(uint64_t seed) {
    for (unsigned i = 0; i < ELEMENTS * 2; ++i) left[i] = right[i] = (seed + i) * 0x9e3779b97f4a7c15ull;
}
template<class A, class B> static bool same(const char *name, uint64_t round, A a, B b) {
    if (a == b && !std::memcmp(left, right, sizeof left)) return true;
    std::printf("%s differs in round %llu: %llx, expected %llx%s\\n", name, (unsigned long long)round, (unsigned long long)b,
                (unsigned long long)a, a == b ? " (memory)" : "");
    return false;
}
int main() {
    bool good = true;
    BODY
    return good ? 0 : 1;
}
"""


# With 32-bit pointers and the same alignment of 64-bit values as on ARM.
HOST32 = ["-m32", "-msse2", "-mfpmath=sse", "-malign-double"]
RUNTIME32 = """
static void *__return_address() { return nullptr; }
static void *memset(void *p, int value, size_t size) { return std::memset(p, value, size); }
static void *__aeabi_memset(void *p, size_t size, int value) { return std::memset(p, value, size); }
static void *__aeabi_memclr(void *p, size_t size) { return std::memset(p, 0, size); }
#define __aeabi_memset4 __aeabi_memset
#define __aeabi_memset8 __aeabi_memset
#define __aeabi_memclr4 __aeabi_memclr
#define __aeabi_memclr8 __aeabi_memclr
"""


def adapt(text, program):
    """A main function that calls both versions of every function."""
    body = []
    for name, result, kinds in program.signatures:
        found = re.search(rf"^((?:struct |(?:un)?signed )?\w+ \**){name}\(([^)]*)\) \{{", text, re.M)
        assert found, f"{name} was not recovered"
        ours, theirs, integers, reals = [], [], 0, 0
        for kind in kinds:
            if kind == "double":
                ours.append(f"REALS[(n / {5 ** reals} + n / 7) % 5]")
                reals += 1
            elif kind[-1] == "*":
                ours.append(f"({kind})P")
            else:
                ours.append(f"({kind})VALUES[(n / {13 ** min(integers, 2)} + {integers} * (n >> 9)) % 13]")
                integers += 1
        # The output names each parameter after its register.
        general = [a for a, k in zip(ours, kinds) if k != "double"]
        double = [a for a, k in zip(ours, kinds) if k == "double"]
        for parameter in filter(None, found[2].split(", ")):
            kind, register = re.fullmatch(r"(.*?)([a-z]+\d+)", parameter).groups()
            kind = kind.replace("struct ", "recovered::")
            bank, index = re.fullmatch(r"([a-z]+)(\d+)", register).groups()
            if bank == "a":
                index = int(index) - 1  # The n-th argument is on the stack.
            values = double if bank in "ds" else general
            # An unused argument can leave a gap. Its value does not matter.
            value = values[int(index)] if int(index) < len(values) else "0"
            theirs.append(f"({kind})({value.replace('P', 'right')})")
        call = f"recovered::{name}({', '.join(theirs)})"
        # A function that returns its first argument has nothing to do.
        unchanged = f"({result})({general[0].replace('P', 'right')})" if general else "0"
        call = f"({call}, {unchanged})" if found[1] == "void " else f"({result})({call})"
        ours = f"original::{name}({', '.join(ours).replace('P', 'left')})"
        body.append(f'for (uint64_t n = 0; n < 2197 && good; ++n) {{ fill(n); good = same("{name}", n, {ours}, {call}); }}')
    return MAIN.replace("BODY", "\n    ".join(body)).replace("ELEMENTS", str(ELEMENTS))


def recovered(text, wide):
    """Give every function its own frame, and its registers any initial value."""
    text = re.sub(r"^(\w.*\) \{)$", r"\1 alignas(16) unsigned char frame__[2048];", text, flags=re.M)
    if not wide:
        text = re.sub(r"^\w.*\b(memset|__aeabi_mem\w+)\(.*\);$", "", text, flags=re.M)
        # Without optimizations, the branches of a switch on a constant are
        # dead code. Nothing shows which function they belong to.
        return RUNTIME32 + re.sub(r'\bgoto (0x[0-9a-f]+|"\?\?\?");', "__builtin_exit(3);", text)
    # Clang can call memset to initialize an array.
    return re.sub(r"^\w[\w ]*\**(memset\([^)]*(\bx0), [^)]*(\b[wx]1), [^)]*(\bx2)\));$",
                  r"static void *\1 { return std::memset((void *)\2, (int)\3, (size_t)\4); }", text, flags=re.M)


def check(cli, tools, cxx, root, seed, target, level, ubsan, kind):
    out = root / f"{seed}-{target}-{level}{'-numbers' if kind is Numbers else ''}"
    out.mkdir(parents=True, exist_ok=True)
    wide = target == "arm64"
    program = kind(seed, wide, wide)
    source = program.source()
    (out / "program.c").write_text("#include <stdint.h>\n" + source, encoding="utf-8")
    try:
        command(tools / "clang", *TARGETS[target], "-" + level, "-w", "-fwrapv", "-fno-strict-aliasing", "-ffp-contract=off",
                "-fno-stack-protector", "-c", out / "program.c", "-o", out / "program.o")
    except subprocess.TimeoutExpired:
        return "skipped", ["Clang does not finish"]
    command(tools / "ld.lld", "-shared", *([] if wide else ["-Bsymbolic"]), out / "program.o", "-o", out / "program.so")
    text = run(cli, out / "program.so")
    (out / "program.cpp").write_text(text, encoding="utf-8")
    opaque = re.findall(r'__asm__\("([^"]*)"\);', text)
    if opaque:
        return "assembly", sorted(set(opaque))
    prelude = re.sub(r"static void \*__zero_stack_offset.*", "#define __zero_stack_offset() ((void *)(frame__ + 1024))", PRELUDE)
    if not wide:
        prelude = re.sub(r'^(using u?int128_t|#include "neon.h").*$', "", prelude, flags=re.M)
    (out / "main.cpp").write_text("\n".join([
        prelude, "#include <cstdio>\n#include <cstdlib>\n#include <cstring>", "namespace original {", source, "}",
        "namespace recovered {", recovered(text, wide), "}", adapt(text, program)]), encoding="utf-8")
    options = ["-fsanitize=undefined", "-fno-sanitize=alignment", "-fno-sanitize-recover=all"] if ubsan else []
    # The recovered types are guesses, so an integer can become a pointer.
    result = subprocess.run([cxx, "-std=c++20", "-O1", "-w", "-fpermissive", "-fwrapv", "-fno-strict-aliasing", "-ffp-contract=off", *([] if wide else HOST32), *options, "-iquote", FIXTURES, out / "main.cpp",
                             "-o", out / "main"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8",
                            env={**os.environ, "LC_ALL": "C"})
    if result.returncode:
        return "compiler", [line for line in result.stdout.splitlines() if "error" in line][:3]
    try:
        result = subprocess.run([out / "main"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", timeout=10)
    except subprocess.TimeoutExpired:
        return "timeout", []
    if result.returncode:
        return "result", result.stdout.splitlines()[-3:] or [f"status {result.returncode}"]
    return None


def main():
    cli, llvm, cxx, root = sys.argv[1:5]
    options = dict(a[2:].split("=", 1) for a in sys.argv[5:] if "=" in a)
    seeds = []
    for part in options.get("seeds", "0-3").split(","):
        first, _, last = part.partition("-")
        seeds.extend(range(int(first), int(last or first) + 1))
    levels = options.get("levels", ",".join(LEVELS)).split(",")
    targets = options.get("target", "arm64").split(",")
    failures = 0
    with ThreadPoolExecutor(int(options.get("jobs", os.cpu_count() or 1))) as pool:
        jobs = {(seed, target, level): pool.submit(check, cli, Path(llvm), cxx, Path(root).resolve(), seed, target, level,
                                                   "--ubsan" in sys.argv, Numbers if "--numbers" in sys.argv else Program)
                for seed in seeds for target in targets for level in levels}
        for key, job in jobs.items():
            try:
                problem = job.result()
            except Exception as e:
                problem = "failure", [str(e)[-300:]]
            if problem:
                failures += problem[0] != "skipped"
                print(*key, *problem, flush=True)
    print(len(jobs) - failures, "of", len(jobs), "programs match", flush=True)
    return failures != 0


if __name__ == "__main__":
    sys.exit(main())

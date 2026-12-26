"""Compare recovered ARM code with reference results from an independent emulator.

The assembly fixtures are local and trusted. The golden checksums were produced
by QEMU. Pass --qemu=DIR to run the fixtures again and check those checksums.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import resource
import struct
import subprocess
import sys

from corpus import command, FIXTURES
from images import run

if not __debug__:
    raise RuntimeError("The test suite requires Python assertions. Remove -O and PYTHONOPTIMIZE.")

MODES = {
    "arm": ("arm32_semantics.S", ["--target=armv7a-linux-androideabi24", "-marm"], "qemu-arm"),
    "thumb": ("arm32_semantics.S", ["--target=armv7a-linux-androideabi24", "-mthumb"], "qemu-arm"),
    "arm64": ("arm64_semantics.S", ["--target=aarch64-linux-android24"], "qemu-aarch64"),
    "arm64_vector": ("arm64_vector.S", ["--target=aarch64-linux-android24"], "qemu-aarch64"),
}
PRELUDE = """
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>
using int1_t = bool;
using uint1_t = bool;
using int128_t = __int128_t;
using uint128_t = __uint128_t;
// Fail every third attempt, so a lost retry loop changes the result.
static int attempts;
alignas(16) static unsigned char stack[4096];
static void *__zero_stack_offset() { return stack + sizeof(stack) / 2; }
template<class T> static T __builtin_bitreverse(T value) {
    T result = 0;
    for (unsigned i = 0; i < sizeof(T) * 8; ++i) result |= (value >> i & 1) << (sizeof(T) * 8 - 1 - i);
    return result;
}
#if !__has_builtin(__builtin_bitreverse64)
#define __builtin_bitreverse32 __builtin_bitreverse<uint32_t>
#define __builtin_bitreverse64 __builtin_bitreverse<uint64_t>
#endif
static bool __exclusive_store_failed() { return ++attempts % 3 == 0; }
#include "neon.h"
"""


def names(path):
    """The global functions of an ELF file in the order of their addresses."""
    data = path.read_bytes()
    wide = data[4] == 2
    offset, entry, count = (*struct.unpack_from("<Q", data, 40), *struct.unpack_from("<HH", data, 58)) if wide else \
                           (*struct.unpack_from("<I", data, 32), *struct.unpack_from("<HH", data, 46))
    sections = [struct.unpack_from("<IIQQQQIIQQ" if wide else "<IIIIIIIIII", data, offset + i * entry) for i in range(count)]
    result = []
    for section in sections:
        if section[1] != 2:
            continue
        strings = sections[section[6]][4]
        for position in range(section[4], section[4] + section[5], section[9]):
            if wide:
                name, info, _, _, value, _ = struct.unpack_from("<IBBHQQ", data, position)
            else:
                name, value, _, info, _, _ = struct.unpack_from("<IIIBBH", data, position)
            if info == 0x12:
                name += strings
                result.append((value, data[name:data.index(b"\0", name)].decode()))
    return [name for _, name in sorted(result)]


def adapter(name, text, a64):
    """Call a recovered function with the registers named by its parameters."""
    found = re.search(rf"^(\w+) {name}\(([^)]*)\) \{{", text, re.M)
    assert found, (name, "was not recovered")
    # The fixtures use a contiguous prefix of the argument registers. In
    # AAPCS32 a 64-bit value starts in an even register.
    arguments, index = [], 0
    for parameter in filter(None, found[2].split(", ")):
        kind = parameter.rsplit(None, 1)[0]
        real = kind in ("float", "double")
        wide = not a64 and ("64" in kind or kind == "double")
        index += index & wide
        assert index + wide < 4, (name, found[2])
        value = f"(uint64_t({'abcd'[index + 1]}) << 32 | {'abcd'[index]})" if wide else "abcd"[index]
        # The base calling convention passes the bits in core registers.
        arguments.append(f"std::bit_cast<{kind}>({value})" if real else f"({kind})({value})")
        index += 1 + wide
    call = f"recovered::{name}({', '.join(arguments)})"
    if found[1] == "void":
        call += ", 0"
    return f"static Word call_{name}(Word a, Word b, Word c, Word d) {{ return ({call}); }}"


def execute(binary, *emulator):
    text = subprocess.run([*emulator, binary], check=True, timeout=60, stdout=subprocess.PIPE, encoding="utf-8").stdout
    return dict(line.split() for line in text.splitlines())


def check(cli, tools, cxx, root, mode, qemu, ubsan, update):
    fixture, flags, emulator = MODES[mode]
    a64 = mode.startswith("arm64")
    source, golden = FIXTURES / fixture, FIXTURES / f"{mode}_semantics.txt"
    host = root / mode / "host"
    host.mkdir(parents=True, exist_ok=True)
    command(tools / "clang", *flags, "-c", source, "-o", host / "fixture.o")
    functions = names(host / "fixture.o")
    defines = ["-DTEST_A64"] if a64 else []
    expected = dict(line.split() for line in golden.read_text(encoding="utf-8").splitlines()) if golden.exists() else {}
    if qemu:
        target = root / mode / "target"
        target.mkdir(parents=True, exist_ok=True)
        entries = [f'extern "C" Word {name}(Word, Word, Word, Word);' for name in functions]
        entries += ["static const Entry ENTRIES[] = {", *[f'    {{"{name}", {name}}},' for name in functions], "};"]
        (target / "entries.inc").write_text("\n".join(entries) + "\n", encoding="utf-8")
        command(tools / "clang++", *flags, *defines, "-DTEST_TARGET", "-O1", "-static", "-nostdlib",
                "-ffreestanding", "-fno-stack-protector", "-iquote", target, FIXTURES / "semantics.cpp", source, "-o", target / "reference")
        reference = execute(target / "reference", Path(qemu) / emulator)
        if update:
            golden.write_text("".join(f"{k} {v}\n" for k, v in reference.items()), encoding="utf-8")
            expected = reference
        assert reference == expected, {k for k in reference.items() ^ expected.items()}
    assert list(expected) == functions, set(expected) ^ set(functions)

    # A stripped object has no mapping symbols, so test it separately.
    command(tools / "ld.lld", "-shared", host / "fixture.o", "-o", host / "normal.so")
    command(tools / "ld.lld", "-shared", "--strip-all", host / "fixture.o", "-o", host / "stripped.so")
    failures = []
    for kind in ("normal", "stripped"):
        text = run(cli, host / (kind + ".so"))
        # Addresses of objects in memory differ in each run. The result does not.
        assert run(cli, host / (kind + ".so")) == text, (mode, kind, "differs in the second run")
        # Barriers and hints stay visible. Everything else has C++ semantics.
        opaque = re.findall(r'__asm__\("([^"]*)"\);', text)
        assert all(re.match(r"(dmb|dsb|isb|clrex|prfm|yield)\b", code) for code in opaque), (mode, kind, opaque)
        text = re.sub(r'__asm__\("[^"]*"\);', ";", text)
        if not a64:
            # Addresses have 32 bits in the output and more on the host.
            text = re.sub(r"reinterpret_cast<(u?int)32_t>\(", r"reinterpret_cast<\1ptr_t>(", text)
        (host / (kind + ".cpp")).write_text(text, encoding="utf-8")
        body = [PRELUDE, "namespace recovered {", f'#include "{kind}.cpp"', "}"]
        body += [adapter(name, text, a64) for name in functions]
        body += ["static const Entry ENTRIES[] = {", *[f'    {{"{name}", call_{name}}},' for name in functions], "};"]
        (host / "entries.inc").write_text("\n".join(body) + "\n", encoding="utf-8")
        # The processors can load and store words at any address.
        options = ["-fsanitize=undefined", "-fno-sanitize=alignment", "-fno-sanitize-recover=all"] if ubsan else []
        # Registers wrap around. Recovered signed variables do too.
        command(cxx, "-std=c++20", "-O1", "-w", "-fwrapv", *defines, *options, "-iquote", host, "-iquote", FIXTURES,
                FIXTURES / "semantics.cpp", "-o", host / kind)
        actual = execute(host / kind)
        failures += [(kind, name) for name in functions if actual[name] != expected[name]]
    assert not failures, (mode, failures)
    print(mode, len(functions), "functions match the reference results", flush=True)


if __name__ == "__main__":
    # A crash is a test failure, not a system crash report. Linux skips a
    # core dump handler entirely when the limit is one byte.
    # The limit of the caller can already be zero, and it cannot be raised.
    limit = 1 if resource.getrlimit(resource.RLIMIT_CORE)[1] else 0
    resource.setrlimit(resource.RLIMIT_CORE, (limit, limit))
    cli, llvm, cxx, root = sys.argv[1:5]
    qemu = next((a[7:] for a in sys.argv if a.startswith("--qemu=")), None)
    chosen = [a[7:] for a in sys.argv if a.startswith("--mode=")]
    modes = chosen or [m for m in MODES if not m.startswith("arm64") or "aarch64" in run(cli, "--help")]
    with ThreadPoolExecutor(len(modes)) as pool:
        jobs = [pool.submit(check, cli, Path(llvm), cxx, Path(root).resolve(), mode, qemu,
                            "--ubsan" in sys.argv, "--update" in sys.argv) for mode in modes]
        for job in jobs:
            job.result()

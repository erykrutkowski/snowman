"""Conditions, loops and switches that must come back without a goto."""
from pathlib import Path
import re
import sys

from corpus import command, FIXTURES
from images import run

FUNCTIONS = ("both", "either", "mixed", "nested", "guards", "chain", "leave_loop", "find", "until", "table", "known",
             "numbers", "enter_loop", "clean_up")
# The most jumps that may be left. The source of the first two has some itself,
# and optimizing compilers let similar cases of a switch share their ends.
JUMPS = {"enter_loop": 1, "clean_up": 2}
SHARED = {"table": 10}


def check(nocode, tools, cxx, out, target, level, *options):
    out.mkdir(parents=True, exist_ok=True)
    command(tools / "clang", f"--target={target}", *options, level, "-fPIC", "-fno-stack-protector", "-fno-unroll-loops",
            "-c", FIXTURES / "arm_structure.c", "-o", out / "structure.o")
    command(tools / "ld.lld", "-shared", out / "structure.o", "-o", out / "structure.so")
    text = run(nocode, out / "structure.so")
    # The harness defines the only import.
    text = re.sub(r"^\w.*\bstep\(.*\);$", "", text, flags=re.M)
    (out / "structure.cpp").write_text(text, encoding="utf-8")
    assert "__asm__" not in text and "???" not in text, text

    bodies = {name: body for name, body in re.findall(r"^\w[^\n]*?\b(\w+)\([^\n]*\) \{\n(.*?)^\}", text, re.M | re.S)}
    assert set(FUNCTIONS) <= set(bodies), sorted(bodies)
    counts = {name: len(re.findall(r"\bgoto\b", bodies[name])) for name in FUNCTIONS}
    allowed = JUMPS if level == "-O0" else {**JUMPS, **SHARED}
    assert all(count <= allowed.get(name, 0) for name, count in counts.items()), (target, options, level, counts, text)
    for name in FUNCTIONS:
        body = bodies[name]
        labels, jumps = set(re.findall(r"^ *(\w+):$", body, re.M)) - {"default"}, set(re.findall(r"\bgoto (\w+);", body))
        assert jumps == labels, (name, body)
        # Nothing can reach the statement after a jump.
        assert not re.search(r"^( *)(return\b.*|goto \w+|break|continue);\n\1(?!addr_|case |default:)\S", body, re.M), body
    assert '"' not in bodies["numbers"], bodies["numbers"]
    # Only one case is left of a switch with a known value.
    assert "switch" not in bodies["known"] and bodies["known"].count("step(") == 1, bodies["known"]
    assert "switch (" in bodies["table"], bodies["table"]

    flags = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    command(cxx, "-std=c++20", "-O1", "-w", "-fwrapv", *flags, "-iquote", out, "-iquote", FIXTURES,
            FIXTURES / "compare_arm_structure.cpp", "-o", out / "compare")
    command(out / "compare")


def check_tables(nocode, tools, out):
    out.mkdir(parents=True, exist_ok=True)
    command(tools / "clang", "--target=armv7a-linux-androideabi24", "-mcpu=cortex-a15", "-c", FIXTURES / "arm_tables.S", "-o", out / "tables.o")
    command(tools / "ld.lld", "-shared", "-Bsymbolic", out / "tables.o", "-o", out / "tables.so")
    text = run(nocode, out / "tables.so")
    # The code after a call that never returns is not a function.
    assert "fun_" not in text and "goto" not in text and "__asm__" not in text, text
    bodies = {name: body for name, body in re.findall(r"^\w[^\n]*?\b(\w+)\([^\n]*\) \{\n(.*?)^\}", text, re.M | re.S)}
    cases = {name: set(re.findall(r"\bcase (\d+):", bodies[name])) for name in bodies}
    assert cases["upper_bits"] >= set("1234567") and cases["low_bits"] | cases["copied"] <= set("0123"), cases
    assert cases["remainder"] | cases["remainder_bytes"] <= set("01234"), cases
    for name in ("upper_bits", "low_bits", "copied", "remainder", "remainder_bytes"):
        assert bodies[name].count("switch (") == 1, bodies[name]
        assert all(f"return {number};" in bodies[name] for number in (0, 10, 20, 30, 40)), bodies[name]
    for name, results in {"reloaded": ("0", "10", "20"), "impossible": ("0x3ffff", "20"), "impossible_next": ("30", "40"),
                          "impossible_padding": ("50", "60")}.items():
        assert bodies[name].count("switch (") == 1 and all(re.search(rf"\b{result};", bodies[name]) for result in results), bodies[name]
    # A jump through a pointer to a function is a call.
    assert re.search(r"\br2_\d+\[(r0_\d+)\]\(\1, r1\);", bodies["dispatch"]), bodies["dispatch"]
    assert len(re.findall(r"\br0->f0\(", bodies["notify"])) == 2, bodies["notify"]
    assert re.search(r"\br2_\d+\(", bodies["call_member"]), bodies["call_member"]
    assert re.search(r"\breturn r0_\d+ \+ r0;", bodies["old_return"]), bodies["old_return"]
    assert re.search(r"\breturn (r0_\d+ \^ r1|upper_bits\([^\n]*\) \^ r1);", bodies["reused_link"]), bodies["reused_link"]
    assert "fail(7);" in bodies["checked"] and bodies["checked"].count("return") == 1, bodies["checked"]


if __name__ == "__main__":
    nocode, tools, cxx, out = sys.argv[1], Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4]).resolve()
    if "aarch64" in run(nocode, "--help"):
        for level in ("-O0", "-O1", "-O2", "-Os"):
            check(nocode, tools, cxx, out / f"arm64{level}", "aarch64-linux-android24", level)
    for mode in ("-marm", "-mthumb"):
        check(nocode, tools, cxx, out / f"arm{mode}", "armv7a-linux-androideabi24", "-O0", mode)
    check_tables(nocode, tools, out / "tables")

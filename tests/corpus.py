"""Compile the repository's fixed examples and compare selected functions with their originals.

Only these local, trusted sources are used to produce code for execution.
"""
import re
import subprocess
import sys
from pathlib import Path

from images import run

FIXTURES = Path(__file__).resolve().parent / "fixtures"


def command(*args):
    subprocess.run(args, check=True, timeout=60)


def corpus(nocode, cc, cxx, out, optimization):
    out.mkdir(parents=True, exist_ok=True)
    flags = [optimization, "-fno-stack-protector", "-fcf-protection=branch"]
    for source, entry in (("folding.c", "masked"), ("lanes.S", "read_high"),
                          ("control.c", "accumulate"), ("classes.cpp", "invoke"), ("scalar_sse.cpp", "plus_f")):
        name = Path(source).stem
        compiler = [cxx, "-fno-rtti"] if source.endswith(".cpp") else [cc]
        if name == "scalar_sse":
            compiler.extend(["-msse2", "-mno-avx", "-fno-math-errno"])
        executable = out / (name + ".elf")
        command(*compiler, *flags, "-nostdlib", "-no-pie", "-Wl,-e," + entry,
                FIXTURES / source, "-o", executable)
        output = {}
        for option, suffix in (("cxx", "cpp"), ("ranges", "ranges"),
                               ("instructions", "asm"), ("symbols", "sym")):
            result = run(nocode, "--print-" + option, *(["--demangle"] if option == "symbols" else []), executable)
            assert result, (name, option)
            stem = "recovered_sse" if name == "scalar_sse" and suffix == "cpp" else name
            (out / (stem + "." + suffix)).write_text(result, encoding="utf-8")
            output[option] = result
        text = output["cxx"]
        assert entry + "(" in text, text
        if name == "classes":
            for symbol in ("sample::Counter::add(unsigned int) const",
                           "sample::Counter::add(unsigned int, unsigned int) const",
                           "vtable for sample::Counter", "sample::smaller<unsigned int>"):
                assert symbol in output["symbols"], output["symbols"]
        elif name == "control":
            for piece in ("dispatch(", "twice(", "add_pair(", r'quote \" slash \\ tab\tend'):
                assert piece in text, text
            if optimization == "-O0":
                assert re.search(r"add_pair\((\w+), \1\)", text), text
        else:
            assert "__asm__" not in text, text
            if name == "lanes":
                assert ">> 8" in text and "reinterpret_cast" not in text, text
            if name == "scalar_sse":
                assert "int128_t" not in text and "std::sqrt" in text, text
                assert len(re.findall(r"^(?:double|float) \w+\(", text, re.M)) == 12, text

    # Compile the actual emitted source unchanged. The control and class examples are for
    # structural checks only, since the decompiler does not recover full C++ types.
    objects = []
    for source, functions in (("folding.c", ("masked", "bounded", "rotate_fields", "combine")),
                              ("lanes.S", ("read_high", "vector_roundtrip", "extract_byte", "extract_bit", "clear_high",
                                           "scalar_single", "scalar_double", "sub_one", "add_one", "borrow_out",
                                           "carry_out", "sub_equal", "add_overflow", "sub_overflow"))):
        obj = out / (source + ".o")
        command(cc, *flags, *["-D" + f + "=ref_" + f for f in functions],
                "-c", FIXTURES / source, "-o", obj)
        objects.append(obj)
    sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    command(cxx, "-std=c++11", *sanitize, "-iquote", out, FIXTURES / "compare.cpp", *objects, "-o", out / "compare")
    command(out / "compare")


if __name__ == "__main__":
    for level in ("-O0", "-O2"):
        corpus(*sys.argv[1:4], Path(sys.argv[4]).resolve() / level[1:], level)

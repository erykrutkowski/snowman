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


def narrow_flags(nocode, cc, cxx, out):
    """Compare native ADC/SBB results and flags with the emitted C++."""
    out.mkdir(parents=True, exist_ok=True)
    for bits, dst, src, extend in ((8, "%dil", "%sil", "movzbl"), (16, "%di", "%si", "movzwl")):
        asm, names = [".text"], []
        for op in ("adc", "sbb"):
            for seed in ("clc", "stc"):
                for flag in ("result", "setc", "setz", "sets", "seto"):
                    name = f"{op}_{seed}_{flag}"
                    names.append(name)
                    asm.extend([f".globl {name}", f".type {name}, @function", name + ":",
                                seed, f"{op} {src}, {dst}"])
                    if flag == "result":
                        asm.append(f"{extend} {dst}, %eax")
                    else:
                        asm.extend([flag + " %dil", "movzbl %dil, %eax"])
                    asm.extend(["ret", f".size {name}, .-{name}"])
        asm.append('.section .note.GNU-stack,"",@progbits')
        directory = out / str(bits)
        directory.mkdir(exist_ok=True)
        source = directory / "flags.S"
        source.write_text("\n".join(asm) + "\n", encoding="utf-8")
        image, obj = directory / "flags.elf", directory / "ref.o"
        command(cc, "-nostdlib", "-shared", source, "-o", image)
        command(cc, "-c", *[f"-D{name}=ref_{name}" for name in names], source, "-o", obj)
        text = run(nocode, image)
        assert "__asm__" not in text, text
        (directory / "flags.cpp").write_text(text, encoding="utf-8")
        (directory / "cases.inc").write_text("".join(f"CASE({name})\n" for name in names), encoding="utf-8")
        sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
        command(cxx, "-std=c++11", "-O1", *sanitize, f"-DBITS={bits}", "-iquote", directory,
                FIXTURES / "compare_flags.cpp", obj, "-o", directory / "compare")
        command(directory / "compare")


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
                for piece in ("__builtin_bswap32", "__builtin_bswap64", "uint128_t", "<int128_t>"):
                    assert piece in text, text
                assert "__intrinsic" not in text, text
            if name == "scalar_sse":
                assert "int128_t" not in text and "std::sqrt" in text, text
                assert len(re.findall(r"^(?:double|float) \w+\(", text, re.M)) == 12, text

    # Compile the actual emitted source unchanged. The control and class examples are for
    # structural checks only, since the decompiler does not recover full C++ types.
    objects = []
    for source, functions in (("folding.c", ("masked", "bounded", "rotate_fields", "combine", "below", "widen")),
                              ("lanes.S", ("read_high", "vector_roundtrip", "extract_byte", "extract_bit", "clear_high",
                                           "scalar_single", "scalar_double", "sub_one", "add_one", "borrow_out",
                                           "carry_out", "sub_equal", "add_overflow", "sub_overflow",
                                           "high_signed", "high_unsigned", "low_signed", "low_unsigned",
                                           "square_high", "overflow_product", "carry_product", "high_signed32",
                                           "high_unsigned32", "high_signed16", "high_unsigned16", "low_signed16",
                                           "low_unsigned16", "signed_byte", "unsigned_byte", "overflow_byte",
                                           "carry_byte", "both_signed", "both_unsigned",
                                           "reverse_wide", "reverse_word"))):
        obj = out / (source + ".o")
        command(cc, *flags, *["-D" + f + "=ref_" + f for f in functions],
                "-c", FIXTURES / source, "-o", obj)
        objects.append(obj)
    sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    command(cxx, "-std=c++11", *sanitize, "-iquote", out, FIXTURES / "compare.cpp", *objects, "-o", out / "compare")
    command(out / "compare")


if __name__ == "__main__":
    narrow_flags(*sys.argv[1:4], Path(sys.argv[4]).resolve() / "narrow")
    for level in ("-O0", "-O2"):
        corpus(*sys.argv[1:4], Path(sys.argv[4]).resolve() / level[1:], level)

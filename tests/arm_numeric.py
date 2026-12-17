"""Recompile only the controlled numeric fixture on the host. Never run target code."""
from pathlib import Path
import sys

from android_arm import build
from corpus import command, FIXTURES
from images import run


def compare(cli, tools, cxx, directory, mode, flags, level):
    a64 = mode.startswith("aarch64")
    build(tools, [*flags, level, "-fno-math-errno", "-ffp-contract=off"], "arm_numeric.c", directory)
    images = [directory / "normal.so", directory / "stripped.so"]
    if level == "-O2" or "--extended" in sys.argv:
        # A linked position-independent program exercises an ELF entry
        # point, including the mode bit of a Thumb entry.
        program = directory / "program.elf"
        command(tools / "ld.lld", "-pie", "--entry=swap_bytes", "--export-dynamic",
                directory / "fixture.o", "-o", program)
        images.append(program)
    compared = set()
    for image in images:
        kind = image.stem
        listing = run(cli, "--print-instructions", image)
        image.with_suffix(".asm").write_text(listing, encoding="utf-8")
        text = run(cli, image)
        image.with_suffix(".cpp").write_text(text, encoding="utf-8")
        assert "float add_f(" in text and "double add_d(" in text, (mode, level, kind, text)
        if kind == "stripped" and mode.startswith("arm-") and level == "-O0":
            # Even without $d, the fully referenced trailing pools in
            # swap_pairs and clear_field must not be read as instructions.
            reference = (directory / "normal.asm").read_text(encoding="utf-8")
            assert listing == reference, listing
        assert "__asm__" not in text and "std::sqrt(" in text, (mode, level, kind, text)
        assert "std::isnan(" in text and "to_signed_d(double " in text, text
        if a64:
            assert "std::fma(" in text and "uint128_t" in text, text
        if mode.endswith("android") and not a64:
            assert "float add_f(float r0, float r1)" in text, text
        else:
            assert "float add_f(float s0, float s1)" in text, text
        if text in compared:
            continue
        compared.add(text)
        (directory / "numeric.cpp").write_text(text, encoding="utf-8")
        options = ["-DTEST_A64"] if a64 else []
        if "--ubsan" in sys.argv:
            options += ["-fsanitize=undefined,float-cast-overflow", "-fno-sanitize-recover=all"]
        # A previous build's "compare" executable must not shadow <compare>.
        command(cxx, "-std=c++20", "-O1", "-ffp-contract=off", *options, "-iquote", directory,
                FIXTURES / "compare_arm_numeric.cpp", "-o", directory / "compare")
        command(directory / "compare")
    print(mode, level, "passed numeric comparisons for", len(images), "images", flush=True)


if __name__ == "__main__":
    cli, llvm, cxx, root = sys.argv[1:5]
    modes = {}
    for isa in ("arm", "thumb"):
        for system, triple in (("android", "armv7a-linux-androideabi24"), ("linux-hf", "armv7-linux-gnueabihf")):
            # Hardware integer division is optional on baseline ARMv7-A.
            modes[isa + "-" + system] = ["--target=" + triple, "-m" + isa, "-march=armv7ve"]
    if "aarch64" in run(cli, "--help"):
        modes["aarch64-android"] = ["--target=aarch64-linux-android24"]
        modes["aarch64-linux"] = ["--target=aarch64-linux-gnu"]
    levels = ["-O0", "-O2", "-Os"]
    if "--extended" in sys.argv:
        levels += ["-O1", "-O3", "-Oz"]
    for mode, flags in modes.items():
        for level in levels:
            compare(cli, Path(llvm), cxx, Path(root).resolve() / mode / level[1:], mode, flags, level)

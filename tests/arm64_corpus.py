"""Compare a fixed set of A64 functions with the original C at two optimization levels."""
from pathlib import Path
import sys

from corpus import command, FIXTURES
from images import run


def check(nocode, tools, cxx, out, level):
    out.mkdir(parents=True, exist_ok=True)
    obj = out / "arm64.o"
    image = out / "arm64.elf"
    command(tools / "clang", "--target=aarch64-linux-gnu", level, "-c", FIXTURES / "arm64.c", "-o", obj)
    command(tools / "ld.lld", "-e", "mix", "-o", image, obj)
    command(tools / "clang", "--target=aarch64-linux-android24", "-c", FIXTURES / "arm64_chain.S",
            "-o", out / "chain.o")
    command(tools / "ld.lld", "-shared", out / "chain.o", "-o", out / "chain.so")
    chain = run(nocode, out / "chain.so")
    assert "__asm__" not in chain and "sum64(" in chain and "diff_n(" in chain, chain
    (out / "chain.cpp").write_text(chain, encoding="utf-8")
    for option, suffix in (("cxx", "cpp"), ("instructions", "asm"), ("ranges", "ranges")):
        text = run(nocode, "--print-" + option, image)
        assert text and "__asm__" not in text, text
        if option == "cxx":
            assert "& 63 & 63" not in text, text
        (out / ("arm64." + suffix)).write_text(text, encoding="utf-8")
    # Compile only output derived from the fixed repository source. The target
    # ELF is never run. Both sides of the comparison run on the build host.
    flags = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    command(cxx, "-std=c++11", level, *flags, "-I", out, FIXTURES / "compare_arm64.cpp", "-o", out / "compare")
    command(out / "compare")


if __name__ == "__main__":
    for opt in ("-O0", "-O2"):
        check(sys.argv[1], Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4]).resolve() / opt[1:], opt)

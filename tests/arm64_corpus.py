"""Compare a fixed set of A64 functions with the original C at two optimization levels."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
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
    command(cxx, "-std=c++20", level, *flags, "-I", out, FIXTURES / "compare_arm64.cpp", "-o", out / "compare")
    command(out / "compare")


def check_flow(nocode, tools, cxx, out, level, protected):
    """Control flow in images with and without symbols."""
    out.mkdir(parents=True, exist_ok=True)
    source = FIXTURES / "arm64_flow.c"
    functions = re.findall(r"^Word (\w+)\(Word a, Word b\)", source.read_text(encoding="utf-8"), re.M)
    assert len(functions) == 24, functions
    (out / "functions.inc").write_text("".join(f"X({name})\n" for name in functions), encoding="utf-8")
    options = ["-mbranch-protection=standard"] if protected else []
    command(tools / "clang", "--target=aarch64-linux-android24", level, *options, "-fwrapv", "-ffreestanding", "-fPIC",
            "-fno-stack-protector", "-c", source, "-o", out / "flow.o")
    flags = ["-fsanitize=undefined", "-fno-sanitize=alignment", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    for option in ([], ["--strip-all"]):
        kind = out / ("stripped" if option else "normal")
        kind.mkdir(exist_ok=True)
        # Only the exported names remain in a stripped library.
        command(tools / "ld.lld", "-shared", *option, out / "flow.o", "-o", kind / "flow.so")
        text = run(nocode, kind / "flow.so")
        (kind / "arm64_flow.cpp").write_text(text, encoding="utf-8")
        assert "__asm__" not in text and "goto \"" not in text, text
        body = {name: re.search(rf"^\w[^\n]*\b{name}\(.*?^\}}", text, re.M | re.S)[0] for name in functions}
        for name in ("dense", "unchecked", "fallthrough", "interpreter"):
            assert "switch (" in body[name], (level, body[name])
        command(cxx, "-std=c++20", "-O1", "-w", "-fwrapv", *flags, "-iquote", kind, "-iquote", out, "-iquote", FIXTURES,
                FIXTURES / "compare_arm64_flow.cpp", "-o", kind / "compare")
        command(kind / "compare")


def check_tables(nocode, tools, cxx, out):
    """Tables with addresses that are hard to find, and the ends of functions."""
    out.mkdir(parents=True, exist_ok=True)
    command(tools / "clang", "--target=aarch64-linux-android24", "-c", FIXTURES / "arm64_tables.S", "-o", out / "tables.o")
    flags = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    for kind, options in (("normal", []), ("stripped", ["--strip-all"])):
        path = out / kind
        path.mkdir(exist_ok=True)
        command(tools / "ld.lld", "-shared", *options, out / "tables.o", "-o", path / "tables.so")
        text = run(nocode, path / "tables.so")
        (path / "tables.cpp").write_text(text, encoding="utf-8")
        bodies = dict(re.findall(r"^\w[^\n;]*?\b(\w+)\([^\n;]*\) \{\n(.*?)^\}", text, re.M | re.S))
        for name in ("spilled_table", "vector_table", "masked_index"):
            assert bodies[name].count("case ") == 5, bodies[name]
        # One function really continues at an address that it loads.
        assert text.count("goto ") == 1 and "__asm__" not in text and '"???"' not in text, text
        assert re.search(r"->f28\(.*\);", bodies["virtual_tail"]), bodies["virtual_tail"]
        # The table between the functions is data, and the cold part is not a function.
        assert "0xfc, 0xfd, 0xfe, 0xff" in text and len(bodies) == 17, sorted(bodies)
        # Nothing follows a call that does not return.
        for name, call in (("first_cleanup", "resume|fun_\\w+"), ("second_cleanup", "resume|fun_\\w+"), ("spilled_table", "abort")):
            assert re.search(rf"\b({call})\(\w*\);\n    +\}} else \{{", bodies[name]), bodies[name]
        # Calls and jumps through integers are not valid in C++.
        valid = "void abort();\n" + re.sub(r"goto x0->f8;|\(\*x0\)->f28\(.*\);", "abort();", text)
        (path / "arm64_tables.cpp").write_text(valid, encoding="utf-8")
        command(cxx, "-std=c++20", "-O1", "-w", "-fpermissive", "-fwrapv", *flags, "-iquote", path,
                FIXTURES / "compare_arm64_tables.cpp", "-o", path / "compare")
        command(path / "compare")


if __name__ == "__main__":
    out = Path(sys.argv[4]).resolve()
    arguments = sys.argv[1], Path(sys.argv[2]), sys.argv[3]
    for opt in ("-O0", "-O2"):
        check(*arguments, out / opt[1:], opt)
    check_tables(*arguments, out / "tables")
    with ThreadPoolExecutor(3) as executor:
        jobs = [executor.submit(check_flow, *arguments, out / f"flow-{opt[1:]}", opt, opt == "-Os")
                for opt in ("-O0", "-O1", "-O2", "-Os", "-Oz")]
        for job in jobs:
            job.result()

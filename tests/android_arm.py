"""Generate Android ELF libraries. Run only the host comparison of controlled examples."""
from pathlib import Path
import re
import sys

from corpus import command, FIXTURES
from images import run


def build(tools, flags, source, directory):
    directory.mkdir(parents=True, exist_ok=True)
    obj = directory / "fixture.o"
    command(tools / "clang", *flags, "-fPIC", "-c", FIXTURES / source, "-o", obj)
    for name, options in (("normal", []), ("stripped", ["--strip-all"])):
        command(tools / "ld.lld", "-shared", *options, obj, "-o", directory / (name + ".so"))


def mapping(nocode, tools, root, a64):
    path = root / "mixed"
    build(tools, ["--target=armv7a-linux-androideabi24"], "arm_mixed.S", path)
    for name in ("normal", "stripped"):
        image = path / (name + ".so")
        listing = run(nocode, "--print-instructions", image)
        text = run(nocode, image)
        addresses = [int(x, 16) for x in re.findall(r"^([0-9a-f]+):", listing, re.M)]
        start = addresses[0]
        if name == "normal":
            assert [x - start for x in addresses] == [0, 4, 8, 10, 14, 20, 24], listing
            assert not run(nocode, "--print-instructions", f"--range={start+16:x}:{start+20:x}", image)
        # A T32 word may start at 2 mod 4. A range must respect the preceding
        # mode transition and reject a partial wide instruction.
        for end, expected in ((12, False), (14, True)):
            part = run(nocode, "--print-instructions", f"--range={start+10:x}:{start+end:x}", image)
            assert ("add" in part) == expected, part
        for function, value in (("arm_before", 17), ("thumb_middle", 42), ("arm_after", 23)):
            assert re.search(rf"\b{function}\(\) \{{\s+return {value};", text), text

    path = root / "modes"
    build(tools, ["--target=armv7a-linux-androideabi24"], "arm_modes.S", path)
    listing, stripped = (run(nocode, "--print-instructions", path / (name + ".so")) for name in ("normal", "stripped"))
    exact = [line for line in listing.splitlines() if line]
    assert len(exact) == 24 and stripped == listing, (listing, stripped)
    assert "__asm__" not in run(nocode, path / "stripped.so")

    path = root / "pools"
    build(tools, ["--target=armv7a-linux-androideabi24"], "arm_pools.S", path)
    for kind in ("normal", "stripped"):
        image = path / (kind + ".so")
        listing = run(nocode, "--print-instructions", image)
        addresses = [int(x, 16) for x in re.findall(r"^([0-9a-f]+):", listing, re.M)]
        # A branch target or a second function is code, even if a load
        # reads the same word. A loaded word after a return is data. The
        # normal image has no mapping symbols inside these functions.
        assert [x - addresses[0] for x in addresses] == [i for i in range(0, 56, 4) if i not in (8, 48)], (kind, listing)
        assert not run(nocode, "--print-instructions", f"--range={addresses[0]+8:x}:{addresses[0]+12:x}", image)

    if a64:
        path = root / "literals"
        build(tools, ["--target=aarch64-linux-android24"], "arm64_literals.S", path)
        image = path / "normal.so"
        text = run(nocode, image)
        listing = run(nocode, "--print-instructions", image)
        addresses = [int(x, 16) for x in re.findall(r"^([0-9a-f]+):", listing, re.M)]
        assert [x - addresses[0] for x in addresses] == [0, 4, 12, 16, 20, 24, 32, 36, 48, 52, 56, 76, 80, 92, 96], listing
        assert "-23" in text and "return 42;" in text and "__asm__" not in text, text
        assert "(-0.0f)" in text and "std::bit_cast<double>(uint64_t{0x7ff8000000000035})" in text, text
        text = run(nocode, path / "stripped.so")
        assert ".inst" not in text and re.search(r"return [^;]*w0\)? \+ 29\b", text) and "fun_10340" not in text, text


def symbols(nocode, tools, directory, mode, flags):
    build(tools, [*flags, "-O2", "-fno-exceptions"], "android_symbols.cpp", directory)
    for name in ("normal", "stripped"):
        image = directory / (name + ".so")
        names = run(nocode, "--print-symbols", "--demangle", image)
        assert "sample::Counter::add(unsigned int) const" in names, names
        text = run(nocode, image)
        assert "__asm__" not in text, text
        # An unused JNI prefix must not hide arguments 2 and 3. Do not
        # invent additional parameters for functions using just 0 or 0,1.
        for fn, count in (("Java_sample_Counter_lowByte", 4), ("Java_sample_Counter_add", 2),
                          ("ordinary", 1)):
            signature = re.search(rf"\b{fn}\(([^)]*)\) \{{", text)
            assert signature, text
            registers = re.findall(r"\b[rxw]([0-7])\b", signature[1])
            assert registers == list(map(str, range(count))), (mode, text)
        assert re.search(r"\b[rw][23] \^ [rw][23]\b", text), text


def carry_chains(nocode, tools, cxx, directory, mode, flags):
    build(tools, flags, "arm_chain.S", directory)
    options = ["-DTEST_A32"] if mode == "arm" else []
    if "--ubsan" in sys.argv:
        options += ["-fsanitize=undefined", "-fno-sanitize-recover=all"]
    for kind in ("normal", "stripped"):
        text = run(nocode, directory / (kind + ".so"))
        assert "__asm__" not in text and "chain_borrow(" in text, text
        (directory / "chain.cpp").write_text(text, encoding="utf-8")
        command(cxx, "-std=c++11", "-O1", *options, "-iquote", directory,
                FIXTURES / "compare_arm_chain.cpp", "-o", directory / "compare")
        command(directory / "compare")


def arm_ranges(listing):
    """Use known A32 code boundaries from the companion image with mapping symbols."""
    ranges = []
    for address in re.findall(r"^([0-9a-f]+):", listing, re.M):
        pc = int(address, 16)
        if ranges and ranges[-1][1] == pc:
            ranges[-1][1] += 4
        else:
            ranges.append([pc, pc + 4])
    assert ranges, listing
    return [f"--range={start:x}:{end:x}" for start, end in ranges]


def check(nocode, tools, cxx, root, mode, flags, opt):
    directory = root / mode / opt[1:]
    build(tools, [*flags, opt], "android_arm.c", directory)
    for name in ("normal", "stripped"):
        image = directory / (name + ".so")
        listing = run(nocode, "--print-instructions", image)
        text = run(nocode, image)
        (directory / (name + ".asm")).write_text(listing, encoding="utf-8")
        (directory / (name + ".cpp")).write_text(text, encoding="utf-8")
        assert "return 42;" in text and "select_min(" in text and "store_half(" in text, text
        assert "read_word(" in text and "std::countl_zero(" in text, text
        if mode == "aarch64":
            assert "signed_div(" in text and "read_wide(" in text, text
        # Check the whole stripped library independently of any known
        # ranges, including the literal after the return in pattern().
        if name == "stripped" and mode == "arm" and opt == "-O0":
            reference = (directory / "normal.asm").read_text(encoding="utf-8")
            assert listing == reference, listing
            ranges = arm_ranges(reference)
            assert run(nocode, "--print-instructions", *ranges, image) == reference
            assert run(nocode, *ranges, image) == text
        assert "__asm__" not in text, (mode, opt, text)
        if name == "stripped" and text == (directory / "normal.cpp").read_text(encoding="utf-8"):
            continue
        (directory / "android.cpp").write_text(text, encoding="utf-8")
        options = ["-DTEST_A64"] if mode == "aarch64" else []
        if "--ubsan" in sys.argv:
            options += ["-fsanitize=undefined", "-fno-sanitize-recover=all"]
        # Both the original and the generated functions run on the build host.
        # Never pass the shared object to a loader or run target machine code.
        command(cxx, "-std=c++20", "-O1", *options, "-iquote", directory, FIXTURES / "compare_android.cpp",
                "-o", directory / "compare")
        command(directory / "compare")
    print(mode, opt, "passed host comparison and stripped image checks", flush=True)


if __name__ == "__main__":
    cli, compiler, host, out = sys.argv[1:5]
    tools, root = Path(compiler), Path(out).resolve()
    modes = {"arm": ["--target=armv7a-linux-androideabi24", "-marm"],
             "thumb": ["--target=armv7a-linux-androideabi24", "-mthumb"]}
    if "aarch64" in run(cli, "--help"):
        modes["aarch64"] = ["--target=aarch64-linux-android24"]
    mapping(cli, tools, root, "aarch64" in modes)
    for mode, flags in modes.items():
        symbols(cli, tools, root / mode / "symbols", mode, flags)
        if mode in ("arm", "thumb"):
            carry_chains(cli, tools, host, root / mode / "chain", mode, flags)
        for level in ("-O0", "-O2", "-Os"):
            check(cli, tools, host, root, mode, flags, level)

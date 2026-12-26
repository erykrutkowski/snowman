"""Check names of imports, resolved pointers, tail calls and jump tables in Android libraries."""
from pathlib import Path
import re
import sys

from corpus import command, FIXTURES
from images import run

# Relative relocations have several encodings. The result must not depend on them.
LAYOUTS = {
    "plain": [],
    "now": ["-z", "now"],
    "relr": ["--pack-dyn-relocs=relr"],
    "android": ["--pack-dyn-relocs=android"],
    "android-relr": ["--pack-dyn-relocs=android+relr", "--use-android-relr-tags"],
    "stripped": ["--strip-all", "--pack-dyn-relocs=android+relr"],
}


def signatures(nocode, tools, directory, mode, flags):
    a64 = mode == "aarch64"
    for level in ("-O0", "-O2", "-Oz"):
        root = directory / ("signatures" + level)
        root.mkdir(parents=True, exist_ok=True)
        obj = root / "signatures.o"
        command(tools / "clang", *flags, level, "-fPIC", "-ffreestanding", "-c", FIXTURES / "android_signatures.c", "-o", obj)
        for kind, options in (("normal", []), ("stripped", ["--strip-all"])):
            image = root / (kind + ".so")
            command(tools / "ld.lld", "-shared", "--unresolved-symbols=ignore-all", *options, obj, "-o", image)
            text = run(nocode, image)
            image.with_suffix(".cpp").write_text(text, encoding="utf-8")
            found = {name: body(text, name)[0].split(", ") for name in
                     ("ints", "words", "last", "four", "log2", "log3", "log5", "log7")}
            for name, count in (("ints", 8), ("words", 8), ("last", 8), ("four", 4)):
                assert "..." not in found[name], (mode, level, kind, name, found[name])
                if level == "-O0":
                    assert len(found[name]) == count, (mode, level, kind, name, found[name])
            for count in (2, 3, 5, 7):
                parameters = found[f"log{count}"]
                # ARM32 passes further arguments like any others, on the stack.
                variadic = a64 or count < 4
                assert parameters[count:] == ["..."] * variadic, (mode, level, kind, count, parameters)


def body(text, name):
    match = re.search(rf"^[^\n;=]*\b{name}\(([^\n]*)\) \{{\n(.*?)^\}}", text, re.M | re.S)
    assert match, (name, text)
    return match[1], match[2]


def check(nocode, tools, directory, mode, flags):
    directory.mkdir(parents=True, exist_ok=True)
    obj = directory / "imports.o"
    command(tools / "clang", *flags, "-O2", "-fPIC", "-c", FIXTURES / "android_imports.c", "-o", obj)
    results = {}
    for layout, options in LAYOUTS.items():
        image = directory / (layout + ".so")
        command(tools / "ld.lld", "-shared", "-Bsymbolic", *options, obj, "-o", image)
        text = run(nocode, image)
        (directory / (layout + ".cpp")).write_text(text, encoding="utf-8")
        assert "__asm__" not in text, (mode, layout, text)

        # Calls use the name of the imported function, not of its stub.
        parameters, report = body(text, "report")
        assert re.search(r'\blog_print\("value %d", [^;"]*\b[rw]0\)+;', report), (mode, layout, text)
        assert "counter" in report and "goto" not in report, (mode, layout, report)
        assert not re.search(r"^[^\n;=]*\blog_print\([^\n]*\{", text, re.M), (mode, layout, text)

        # A function that never returns ends the path.
        _, checked = body(text, "checked")
        assert "abort()" in checked and checked.count("return") == 1, (mode, layout, checked)

        _, guarded = body(text, "guarded")
        assert guarded.count("return") == 1 and re.search(r"\w+\([^\n]+\);\n(    \}|$)", guarded), (mode, layout, guarded)

        # Import calls get arguments that the caller only passes on.
        parameters, relay = body(text, "relay")
        assert len(parameters.split(",")) == 1 and re.search(r"\bconvert\((?:\w+<\w+>\()*[rwx]0", relay), (mode, layout, relay)
        assert re.search(r"\bnotify\(3, ", relay), (mode, layout, relay)
        assert "convert(9)" in body(text, "relay_constant")[1], (mode, layout, text)

        # A jump to another function is a call.
        parameters, forward = body(text, "forward")
        assert len(parameters.split(",")) == 2 and "goto" not in forward, (mode, layout, forward)
        assert re.search(r"\brefill\(\w+ \+ 8, ", forward), (mode, layout, forward)
        _, tail = body(text, "local_tail")
        assert re.search(r"\blocal_target\(\w+, ", tail) and "return;" not in tail, (mode, layout, tail)

        # So is a jump through a function pointer.
        _, dispatch = body(text, "dispatch")
        assert "goto" not in dispatch and re.search(r"\([rx]0, [^;]* \+ 7\)+;", dispatch), (mode, layout, dispatch)
        _, apply = body(text, "apply")
        assert "goto" not in apply and re.search(r"\((?:\w+<\w+>\()*[rwx][01]", apply), (mode, layout, apply)

        # A pointer to a function has its name in both instruction sets.
        _, install = body(text, "install")
        assert re.search(r"\bset_handler\((?:\w+<[\w *]+>\()*report\)", install), (mode, layout, install)

        # All cases of the table belong to the function.
        _, choose = body(text, "choose")
        cases = re.findall(r"^    case \d+:", choose, re.M)
        assert "switch (" in choose and len(cases) >= 10, (mode, layout, choose)
        assert all(re.search(rf"\breport\({n}\)", choose) for n in (2, 4, 6, 8, 10)), (mode, layout, choose)
        assert "goto 0x" not in text and "goto reinterpret_cast" not in text, (mode, layout, text)

        # A narrow access must not change the size of a wide one.
        _, sizes = body(text, "sizes")
        assert "= 7;" in sizes and re.search(r"reinterpret_cast<(?:signed |unsigned )?char \*>", sizes), (mode, layout, sizes)
        assert "reinterpret_cast<uint16_t *>" in sizes, (mode, layout, sizes)

        # The address of a table can differ, the program does not.
        text = re.sub(r"\bfail\b", "fun_N", text) # The only local name, absent in the stripped image.
        results[layout] = re.sub(r"\b0x[0-9a-f]{3,}\b|(?<=_)[0-9a-f]{3,}\b|\bg[0-9a-f]{3,}\b", "N", text)
    for layout, text in results.items():
        assert text == results["plain"], (mode, layout, results["plain"], text)
    print(mode, "imports, tail calls and jump tables passed", flush=True)


if __name__ == "__main__":
    cli, compiler, out = sys.argv[1:4]
    modes = {"arm": ["--target=armv7a-linux-androideabi24", "-marm"],
             "thumb": ["--target=armv7a-linux-androideabi24", "-mthumb"]}
    if "aarch64" in run(cli, "--help"):
        # Use a table of bytes for this small number of cases as well.
        modes["aarch64"] = ["--target=aarch64-linux-android24", "-mllvm", "-aarch64-min-jump-table-entries=4"]
    for mode, flags in modes.items():
        check(cli, Path(compiler), Path(out).resolve() / mode, mode, flags)
        signatures(cli, Path(compiler), Path(out).resolve() / mode, mode, flags)

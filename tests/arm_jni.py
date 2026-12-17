"""Controlled JNI signature and execution tests. Never load a target image."""
from pathlib import Path
import re
import sys

from android_arm import build
from corpus import command, FIXTURES
from images import run


def controls(cli, tools, root, flags, a64):
    path = root / "controls"
    build(tools, [*flags, "-O2"], "arm_jni_controls.c", path)
    for name in ("normal", "stripped"):
        text = run(cli, path / (name + ".so"))
        # Each control uses only its fourth register. Neither a malformed
        # descriptor nor conflicting aliases justify adding a prefix.
        fn = re.findall(r"\b(?:ordinary_gap|Java_\w+)\(([^)]*)\) \{", text)
        assert len(fn) == 10 and not any(fn), text
        assert "(Lbroken)" not in text and "([V)" not in text and "(L;)" not in text, text

    path = root / "table"
    path.mkdir(parents=True, exist_ok=True)
    offset = 171 * (8 if a64 else 4)  # JNIEnv.GetArrayLength
    command(tools / "clang", *flags, "-O2", "-fPIC", "-c", FIXTURES / "arm_jni_table.c",
            "-o", path / "table.o")
    for options in ([], ["--strip-all"]):
        image = path / ("stripped.so" if options else "normal.so")
        command(tools / "ld.lld", "-shared", "-Bsymbolic", *options,
                f"--section-start=.bait={offset:#x}", path / "table.o", "-o", image)
        text = run(cli, image)
        body = re.search(r"\bJava_sample_Table_length\(.*?\n\}", text, re.S)
        assert body and "offset-trap" not in body[0] and f"->f{offset:x}" in body[0], text
        if a64:
            assert 'return "offset-trap";' in text, text


def compare(cli, tools, cxx, path, mode, flags, level):
    build(tools, [*flags, level], "arm_jni.c", path)
    compared = set()
    for name in ("normal", "stripped"):
        image = path / (name + ".so")
        text = run(cli, image)
        image.with_suffix(".cpp").write_text(text, encoding="utf-8")
        assert "__asm__" not in text and text.count("JNI parameter descriptor") == 10, text
        for descriptor in ("I[BI", "Ljava/lang/String;I", "[[DI", "FI", "FF", "D"):
            assert f"JNI parameter descriptor ({descriptor})" in text, text
        mixed = re.search(r"\bJava_sample_Counter_add__FI\(([^)]*)\)", text)
        assert mixed and re.search(r", float [sr]\d, int32_t [rw]\d$", mixed[1]), text
        assert re.search(r"_last__FF\((?:[^)]*, )?float [rs]\d, float [rs]\d\)", text), text
        fast = re.search(r"\bJava_sample_Counter_fast__II\(([^)]*)\)", text)
        assert fast and fast[1].count(",") == 1, text
        if text in compared:
            continue
        compared.add(text)
        (path / "jni.cpp").write_text(text, encoding="utf-8")
        sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
        command(cxx, "-std=c++20", "-O1", *sanitize, "-iquote", path, FIXTURES / "compare_arm_jni.cpp",
                "-o", path / "compare")
        command(path / "compare")
    print(mode, level, "passed JNI host comparisons for both images", flush=True)


if __name__ == "__main__":
    cli, llvm, cxx, out = sys.argv[1:5]
    tools, root = Path(llvm), Path(out).resolve()
    modes = {"arm": ["--target=armv7a-linux-androideabi24", "-marm"],
             "thumb": ["--target=armv7a-linux-androideabi24", "-mthumb"]}
    if "aarch64" in run(cli, "--help"):
        modes["aarch64"] = ["--target=aarch64-linux-android24"]
    for mode, flags in modes.items():
        controls(cli, tools, root / mode, flags, mode == "aarch64")
        levels = ["-O0", "-O2", "-Os"]
        if "--extended" in sys.argv:
            levels += ["-O1", "-O3", "-Oz"]
        for level in levels:
            compare(cli, tools, cxx, root / mode / level[1:], mode, flags, level)

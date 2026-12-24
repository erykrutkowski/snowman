"""Controlled JNI signature and execution tests. Never load a target image."""
from pathlib import Path
import re
import sys

from android_arm import build
from corpus import command, FIXTURES
from images import run


def ndk_calls(cli, tools, root, flags, protected=False):
    """Cross-check JNI offsets and call arities with the NDK header and C++ wrappers."""
    methods = {
        4: ("GetVersion", ""), 6: ("FindClass", "const char*"),
        10: ("GetSuperclass", "jclass"), 11: ("IsAssignableFrom", "jclass,jclass"),
        13: ("Throw", "jthrowable"), 14: ("ThrowNew", "jclass,const char*"),
        15: ("ExceptionOccurred", ""), 21: ("NewGlobalRef", "jobject"),
        24: ("IsSameObject", "jobject,jobject"), 25: ("NewLocalRef", "jobject"),
        27: ("AllocObject", "jclass"), 31: ("GetObjectClass", "jobject"),
        32: ("IsInstanceOf", "jobject,jclass"),
        33: ("GetMethodID", "jclass,const char*,const char*"),
        94: ("GetFieldID", "jclass,const char*,const char*"),
        113: ("GetStaticMethodID", "jclass,const char*,const char*"),
        144: ("GetStaticFieldID", "jclass,const char*,const char*"),
        164: ("GetStringLength", "jstring"), 165: ("GetStringChars", "jstring,jboolean*"),
        167: ("NewStringUTF", "const char*"), 168: ("GetStringUTFLength", "jstring"),
        169: ("GetStringUTFChars", "jstring,jboolean*"), 171: ("GetArrayLength", "jarray"),
        215: ("RegisterNatives", "jclass,const JNINativeMethod*,jint"),
        216: ("UnregisterNatives", "jclass"), 219: ("GetJavaVM", "JavaVM**"),
        228: ("ExceptionCheck", ""), 232: ("GetObjectRefType", "jobject"),
    }
    for language in ("c", "cpp"):
        directory = root / language
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / ("calls." + language)
        code = ["#include <jni.h>"]
        for index, (method, types) in methods.items():
            params = types.split(",") if types else []
            args = [f"a{i}" for i in range(len(params))]
            decl = ["JNIEnv *env", "jobject owner"] + [f"{t} {a}" for t, a in zip(params, args)]
            # Use the compiler's layout calculation as an independent check.
            check = "static_assert" if language == "cpp" else "_Static_assert"
            code.append(f'{check}(__builtin_offsetof(struct JNINativeInterface, {method}) == '
                        f'{index} * sizeof(void *), "{method}");')
            if language == "cpp":
                code.append('extern "C"')
                call = f"env->{method}({', '.join(args)})"
            else:
                call = f"(*env)->{method}({', '.join(['env'] + args)})"
            # Using the result prevents a tail branch in these call-site tests.
            code.append(f"unsigned Java_sample_Ndk_{method}({', '.join(decl)}) "
                        f"{{ return (unsigned)(__UINTPTR_TYPE__){call} + {index}; }}")
        source.write_text("\n".join(code) + "\n", encoding="utf-8")
        options = ["-mbranch-protection=standard"] if protected else []
        build(tools, [*flags, "-O2", *options], source.resolve(), directory)
        for kind in ("normal", "stripped"):
            text = run(cli, directory / (kind + ".so"))
            (directory / (kind + ".cpp")).write_text(text, encoding="utf-8")
            if protected:
                assert text.count('__asm__("paciasp")') == len(methods), text
                assert text.count('__asm__("autiasp")') == len(methods), text
            for index, (method, types) in methods.items():
                body = re.search(r"\bJava_sample_Ndk_" + method + r"\(.*?\n\}", text, re.S)
                assert body and f"JNIEnv[{index}] {method} */" in body[0], (method, body and body[0])
                call = body[0].split("*/", 1)[1].split(";", 1)[0]
                count = len(types.split(",")) if types else 0
                assert "()" not in call and call.count(",") == count, call
                # The wrapper skips the unused owner. The fourth outgoing
                # argument comes from the incoming stack on ARM32.
                a64 = root.parent.name == "aarch64"
                reg = "x" if a64 else "r"
                expected = [reg + "0", reg + "2", reg + "3", "x4" if a64 else "a5"]
                if a64 and method == "RegisterNatives":
                    assert "w4" in body[0], body[0]  # 32-bit jint
                    assert "(x0, x2, x3, " in call, call
                else:
                    assert "(" + ", ".join(expected[:count + 1]) + ")" in call, call
        print(root.parent.name, root.name, language, "checked", len(methods), "NDK slots in both images", flush=True)


def entry_markers(cli, tools, directory, flags):
    build(tools, flags, "arm64_entries.S", directory)
    for kind in ("normal", "stripped"):
        image = directory / (kind + ".so")
        text = run(cli, image)
        listing = run(cli, "--print-instructions", image)
        assert text.count("JNIEnv[171] GetArrayLength") == 5, text
        for name, markers in (("signedA", ("paciasp", "autiasp")),
                              ("signedB", ("pacibsp", "autibsp")), ("landing", ("bti c",)),
                              ("opaque", ("yield",)), ("unrelated", ("autiasp",)), ("system", ())):
            body = re.search(r"\bJava_sample_Entry_" + name + r"\(.*?\n\}", text, re.S)
            assert body and ("JNIEnv[" in body[0]) == bool(markers), text
            for marker in markers:
                assert marker in listing and f'__asm__("{marker}")' in body[0], body[0]
                assert "->f558(x0, x2)" in body[0], body[0]


def controls(cli, tools, root, flags, a64):
    path = root / "controls"
    build(tools, [*flags, "-O2"], "arm_jni_controls.c", path)
    for name in ("normal", "stripped"):
        text = run(cli, path / (name + ".so"))
        # Each control uses only its fourth register. The three unused
        # parameters before it are positional. A malformed descriptor or
        # conflicting aliases must not change their types.
        fn = re.findall(r"\b(?:ordinary_gap|Java_\w+)\(([^)]*)\) \{", text)
        reg = "x" if a64 else "r"
        assert len(fn) == 10 and all([p.split()[-1][1:] for p in args.split(", ")] == list("0123") and
                                     args.count(reg) >= 3 for args in fn), text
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
        reg = "x" if a64 else "r"
        assert "JNIEnv[171] GetArrayLength" in body[0], text
        assert f"->f{offset:x}({reg}0, {reg}2)" in body[0], text
        if a64:
            assert 'return "offset-trap";' in text, text


def table_calls(cli, tools, root, flags, level):
    # Keep controls separate so Clang -Oz cannot share an outlined
    # load between the positive and negative functions.
    build(tools, [*flags, level], "arm_jni_calls.c", root)
    build(tools, [*flags, level, "-DNEGATIVE_CONTROLS"], "arm_jni_calls.c", root / "controls")
    for kind in ("normal", "stripped"):
        text = run(cli, root / (kind + ".so"))
        (root / (kind + ".cpp")).write_text(text, encoding="utf-8")
        # Check each body separately. Neither a similar table nor a slot
        # number alone is enough to reconstruct an environment call.
        assert text.count("JNIEnv[") == 4, text
        for name, index, method, count in (("version", 4, "GetVersion", 1),
                                           ("utf", 168, "GetStringUTFLength", 2),
                                           ("same", 24, "IsSameObject", 3),
                                           ("bind", 215, "RegisterNatives", 4)):
            body = re.search(r"\bJava_sample_Table_" + name + r"\(.*?\n\}", text, re.S)
            assert body and f"JNIEnv[{index}] {method}" in body[0], text
            call = body[0].split("*/", 1)[1].split(";", 1)[0]
            assert call.count(",") == count - 1 and "()" not in call, call
            if name == "bind":
                assert ", 7)" in call, call
        negative = run(cli, root / "controls" / (kind + ".so"))
        assert len(re.findall(r"\bJava_sample_Control_\w+\(", negative)) == 6, negative
        assert "ordinary_table(" in negative and negative.count("JNIEnv[") == 2, negative
        # The variable arguments of the first one are unknown. An earlier
        # call does not change the environment for the second one.
        for name, comment in (("variadic", "JNIEnv[34] CallObjectMethod"), ("second", "JNIEnv[171] GetArrayLength")):
            body = re.search(r"\bJava_sample_Control_" + name + r"\(.*?\n\}", negative, re.S)
            assert body and comment in body[0], negative


def flow(cli, tools, root, flags, level, a64):
    """Interface pointers in variables, parameters, return values and tables of native methods."""
    build(tools, [*flags, level], "arm_jni_flow.c", root)
    expected = {
        "on_event": ["JNIEnv[141] CallStaticVoidMethod onEvent(IJF)V", "JNIEnv[228] ExceptionCheck",
                     "JNIEnv[17] ExceptionClear"],
        "JNI_OnLoad": ["JavaVM[6] GetEnv", "JNIEnv[6] FindClass", "JNIEnv[21] NewGlobalRef",
                       "JNIEnv[113] GetStaticMethodID", "JNIEnv[215] RegisterNatives"],
        "openFile": ["JNIEnv[169] GetStringUTFChars", "JNIEnv[170] ReleaseStringUTFChars"],
        "describe": ["JNIEnv[167] NewStringUTF"],
        "Java_sample_Flow_mixed": [], "Java_sample_Flow_replaced": [],
    }
    for kind in ("normal", "stripped"):
        text = run(cli, root / (kind + ".so"))
        (root / (kind + ".cpp")).write_text(text, encoding="utf-8")
        for name, comments in expected.items():
            # The local symbol wins if there is one.
            if name == "openFile" and kind == "normal":
                name = "open_file"
            body = re.search(r"^[^\n;=]*\b" + name + r"\([^\n]*\) \{\n.*?^\}", text, re.M | re.S)
            assert body, (name, text)
            found = re.findall(r"/\* ((?:JNIEnv|JavaVM)\[.*?) \*/", body[0])
            assert sorted(found) == sorted(comments), (name, found, body[0])
        # PUSH with scratch registers only allocates the variable.
        if kind == "normal":
            assert re.search(r"\benvironment\(\) \{", text), text
        # The helpers have no names in the stripped image.
        for comment in ("JavaVM[4] AttachCurrentThread", "JNIEnv[14] ThrowNew"):
            assert text.count(comment) == 1, text
        event = re.search(r"onEvent\(IJF\)V \*/ (.*?\(.*?\([^()]*\)\))[;,]", text)
        assert event and re.search(r", static_cast<double>\([^()]*\)\)$", event[1]), text
        for method in ("openFile(Ljava/lang/String;)I", "place(DFJI)V", "describe()Ljava/lang/String;"):
            assert f"Registered as native method {method}" in text, text
        assert text.count("Registered as native method") == 3, text
        place = re.search(r"^void place\(([^\n]*)\) \{", text, re.M)
        assert place and re.search(r", float (?:s1|a5), ", place[1]), text
        assert place[1].count(",") == 5 if a64 else 5 <= place[1].count(",") <= 7, place[1]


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
        if mode == "aarch64":
            entry_markers(cli, tools, root / mode / "entries", flags)
            if "--ndk" in sys.argv:
                ndk_calls(cli, tools, root / mode / "protected", flags, protected=True)
        if "--ndk" in sys.argv:
            ndk_calls(cli, tools, root / mode / "ndk", flags)
        controls(cli, tools, root / mode, flags, mode == "aarch64")
        levels = ["-O0", "-O2", "-Os"]
        if "--extended" in sys.argv:
            levels += ["-O1", "-O3", "-Oz"]
        for level in levels:
            table_calls(cli, tools, root / mode / "calls" / level[1:], flags, level)
            flow(cli, tools, root / mode / "flow" / level[1:], flags, level, mode == "aarch64")
            compare(cli, tools, cxx, root / mode / level[1:], mode, flags, level)

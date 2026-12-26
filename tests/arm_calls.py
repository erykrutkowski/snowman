"""Variable arguments, library functions and unused results on ARM."""
from pathlib import Path
import re
import sys

from corpus import command, FIXTURES
from images import run

# The result and the parameters: p is a pointer, w and l are integers of 32 and
# 64 bits, f and d are numbers with a floating point, v is no result. The dot
# stands for variable arguments. General registers come first.
ARM64 = {
    "mixed": "w plwwld", "interleaved": "w plwpdf", "on_stack": "w plwwww", "doubles_on_stack": "w pldd",
    "sizes": "w pllw", "width": "w plwd", "shared": "w plw", "scan": "w p", "message": "w plp.", "sum": "w w.",
    "messages": "w plwd", "sums": "w ww", "table_size": "w p", "allocate": "p w", "make_data": "p p",
    "append": "v pw", "append_twice": "v pw", "appended": "w pw", "copy": "l pp", "parse": "l p", "same": "w pp",
    "scaled": "d wd", "weigh": "d p", "push": "v pd", "push_all": "v pd",
    "add_up": "d pw", "fill": "p pd", "fill_twice": "p pd",
    "ninth": "l lllllllll", "last_two": "l lllllllllp", "change": "v p", "captured": "l w", "walk": "l llw",
}
# A register is skipped where a double follows an odd number of words.
ARM = {
    "mixed": "w pwwwwd", "on_stack": "w pwwwww", "doubles_on_stack": "w pwdd", "width": "w pwwd", "shared": "w pww",
    "scan": "w p", "message": "w pwp.", "messages": "w pwwd", "table_size": "w p", "allocate": "p w",
    "make_data": "p p", "append": "v pw", "append_twice": "v pw", "appended": "w pw", "parse": "w p", "same": "w pp",
    "scaled": "d dw", "ninth": "w wwwwwwwww", "last_two": "w wwwwwwwwwp", "change": "v p", "captured": "w w", "walk": "w www",
}
# Saving a register does not mean that the caller passes an argument in it.
SAVES = {
    "release": "v p", "save_state": "l p", "raise_error": "v p", "release_all": "v pp", "average": "d w.", "total": "w w.",
    "three_numbers": "d wdd", "blend": "v ppw",
}
LIBRARY = "snprintf|vsnprintf|sscanf|malloc|memcpy|memset|strlen|strcmp|strtol|ldexp"


def kind(text):
    if text == "...":
        return "."
    if "*" in text:
        return "p"
    name = text.split()[0]
    return {"void": "v", "float": "f", "double": "d"}.get(name) or ("l" if "64" in name else "w")


def split(text):
    """Arguments of a call or a declaration, up to the closing parenthesis."""
    result, depth, start = [], 0, 0
    masked = re.sub(r'"[^"]*"', lambda match: "_" * len(match[0]), text) + ")"
    for i, character in enumerate(masked):
        if character in ",)" and not depth:
            result.append(text[start:i].strip())
            start = i + 1
            if character == ")":
                break
        depth += (character == "(") - (character == ")")
    return [argument for argument in result if argument]


def check_prototypes(text, expected):
    prototypes = {name: f"{kind(result)} {''.join(map(kind, split(parameters)))}" for result, name, parameters in
                  re.findall(r"^(\w[\w ]*[ *])(\w+)\((.*)\) \{$", text, re.M)}
    for name, prototype in expected.items():
        assert prototypes.get(name) == prototype, (name, prototypes.get(name), prototype)


def check_text(text, expected):
    check_prototypes(text, expected)
    calls = [(name, split(rest)) for name, rest in re.findall(r"\b(snprintf|message|sscanf)\(([xr]\d.*)$", text, re.M)]
    calls = [(name, arguments) for name, arguments in calls if '"' in "".join(arguments[:3])]
    assert len(calls) >= 9, calls
    for name, arguments in calls:
        format = next(argument for argument in arguments if '"' in argument)
        conversions = re.findall(r"%[-#0]*(\*?)[\d.]*(\*?)(?:hh|h|ll|l|z)?[a-z]", format.replace("%%", ""))
        count = sum(1 + len(a) + len(b) for a, b in conversions)
        assert len(arguments) == count + (2 if name == "sscanf" else 3), (name, arguments)
    # A condition that is always true or false is not a condition.
    assert not re.search(r"\b(if|while) \((0|1|!0|!1)\)", text.replace("while (1)", "")), text


def check_arm64(nocode, tools, cxx, out, level):
    out.mkdir(parents=True, exist_ok=True)
    build = [tools / "clang", "--target=aarch64-linux-android24", level, "-fPIC", "-c", FIXTURES / "arm_calls.c", "-o", out / "calls.o"]
    command(*build, "-fno-stack-protector")
    command(tools / "ld.lld", "-shared", out / "calls.o", "-o", out / "calls.so")
    text = run(nocode, out / "calls.so")
    check_text(text, ARM64)
    assert "__asm__" not in text and "???" not in text, text
    # Without optimizations, the bits of the number go through a general register.
    assert re.search(r"^double ninth_number\((double d\d, ){8}\w+ a9\) \{$", text, re.M), text
    for name in ("weigh", "push", "push_all"):
        body = re.search(rf"^\w.*\b{name}\([^\n]*\{{$.*?^\}}$", text, re.M | re.S).group()
        assert "bit_cast" not in body, body
    # The host library replaces the declarations. The variadic functions read
    # a list of arguments that only exists on ARM.
    text = re.sub(rf"^\w.*\b({LIBRARY}|message|sum)\(.*\);$", "", text, flags=re.M)
    text = re.sub(r"^\w[^\n]*\b(message|sum)\([^\n]*\.\.\.\) \{$.*?^\}$", "", text, flags=re.M | re.S)
    text = text.replace('reinterpret_cast<void *>("', 'const_cast<char *>("')
    (out / "calls.cpp").write_text(text, encoding="utf-8")
    flags = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if "--ubsan" in sys.argv else []
    command(cxx, "-std=c++20", "-O1", "-w", "-fwrapv", *flags, "-iquote", out, "-iquote", FIXTURES,
            FIXTURES / "compare_arm_calls.cpp", "-o", out / "compare")
    command(out / "compare")

    # The guard is compared after the result is ready. It is not an argument.
    command(*build, "-fstack-protector-all")
    command(tools / "ld.lld", "-shared", out / "calls.o", "-o", out / "protected.so")
    text = run(nocode, out / "protected.so")
    check_text(text, ARM64)
    assert text.count("__stack_chk_fail();") > len(ARM64) and not re.search(r"__stack_chk_fail\([^)]", text), text


def check_saves(nocode, tools, out):
    out.mkdir(parents=True, exist_ok=True)
    command(tools / "clang", "--target=aarch64-linux-android24", "-c", FIXTURES / "arm64_saves.S", "-o", out / "saves.o")
    command(tools / "ld.lld", "-shared", out / "saves.o", "-o", out / "saves.so")
    text = run(nocode, out / "saves.so")
    check_prototypes(text, SAVES)
    # The numbers are only passed on, but they are still numbers.
    assert re.search(r"\baverage\(3, d0, d1, static_cast<double>\(w0\)\)", text) and "bit_cast" not in text, text


def check_arm(nocode, tools, out, level, mode):
    # A register with conditional writes holds values of several types.
    expected = {name: prototype for name, prototype in ARM.items() if name != "mixed" or level == "-O0"}
    out.mkdir(parents=True, exist_ok=True)
    command(tools / "clang", "--target=armv7a-linux-androideabi24", mode, level, "-fPIC", "-fno-stack-protector",
            "-c", FIXTURES / "arm_calls.c", "-o", out / "calls.o")
    command(tools / "ld.lld", "-shared", out / "calls.o", "-o", out / "calls.so")
    check_text(run(nocode, out / "calls.so"), expected)


if __name__ == "__main__":
    nocode, tools, cxx, out = sys.argv[1], Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4]).resolve()
    if "aarch64" in run(nocode, "--help"):
        for level in ("-O0", "-O1", "-O2", "-Os", "-Oz"):
            check_arm64(nocode, tools, cxx, out / f"arm64{level}", level)
        check_saves(nocode, tools, out / "saves")
    for level in ("-O0", "-O2"):
        for mode in ("-marm", "-mthumb"):
            check_arm(nocode, tools, out / f"arm{level}{mode}", level, mode)

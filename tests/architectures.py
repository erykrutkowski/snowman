"""Verify that each configured architecture decompiles a flat function returning 42."""
from pathlib import Path
import re
import sys
import tempfile

from images import run


SAMPLES = {
    "8086": "b8 2a 00 c3",
    "i386": "b8 2a 00 00 00 c3",
    "x86-64": "b8 2a 00 00 00 c3",
    "arm-le": "2a00a0e3 1eff2fe1",
    "arm-be": "e3a0002a e12fff1e",
    "aarch64": "400580d2 c0035fd6",
    "mips-le": "2a000224 0800e003 00000000",
    "mips-be": "2402002a 03e00008 00000000",
}


def check(nocode, expected, path):
    help_text = run(nocode, "--help")
    available = re.search(r"^Available architectures: (.+)$", help_text, re.M).group(1).split()
    assert sorted(available) == sorted(expected), (available, expected)
    for name in available:
        path.write_bytes(bytes.fromhex(SAMPLES[name]))
        args = ["--raw=" + name, "--base=1000"]
        text = run(nocode, *args, path)
        assert "return 42;" in text and "__asm__" not in text, (name, text)
        listing = run(nocode, *args, "--print-instructions", path)
        addresses = [int(x, 16) for x in re.findall(r"^([0-9a-f]+):", listing, re.M)]
        next_offset = {"8086": 3, "i386": 5, "x86-64": 5}.get(name, 4)
        assert addresses[:2] == [0x1000, 0x1000 + next_offset], (name, listing)
        print(name, "returned 42 in the generated code")

    for name in set(SAMPLES) - set(available):
        run(nocode, "--raw=" + name, path, error=True)

    path.write_bytes(bytes.fromhex(SAMPLES["8086"]))
    assert "entry point = 0x0" in run(nocode, "--raw=8086", "--print-sections", path)
    assert "mov ax" in run(nocode, "--raw=8086", "--base=fffc", "--range=fffc:ffff",
                           "--print-instructions", path)
    for args in (["--base=0"], ["--raw="], ["--raw=missing"], ["--raw=8086", path],
                 ["--raw=8086", "--raw=i386"], ["--raw=8086", "--base=0", "--base=1"],
                 ["--raw=8086", "--base=fffd"], ["--raw=i386", "--base=100000000"],
                 ["--raw=x86-64", "--base=7ffffffffffffffe"],
                 ["--raw=x86-64", "--base=fffffffffffffffc"]):
        run(nocode, *args, path, error=True)
    path.write_bytes(b"")
    run(nocode, "--raw=8086", path, error=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], sys.argv[2:] or list(SAMPLES), Path(tmp) / "function.bin")

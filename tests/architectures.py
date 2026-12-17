"""Verify that each configured architecture decompiles a flat function returning 42."""
from pathlib import Path
import re
import struct
import sys
import tempfile

from images import elf, run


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

    # Thumb is an encoding mode of ARM32. IT predicates must survive
    # re-decoding for both display and analysis.
    thumb = ["--raw=thumb-le", "--base=1000"]
    path.write_bytes(bytes.fromhex("2320 0730 7047"))
    assert "return 42;" in run(nocode, *thumb, path)
    # Unlike C shifts, register shifts consume the low byte. Only
    # rotation wraps at 32. Exercise counts beyond the compiler mask.
    for mode, code, expected in (
            ("thumb-le", "2a20 2021 8840 7047", 0),        # LSL 32
            ("thumb-le", "2a20 2121 c840 7047", 0),        # LSR 33
            ("thumb-le", "0120 4042 2121 0841 7047", -1),  # ASR 33
            ("thumb-le", "2a20 2121 c841 7047", 21),       # ROR 33
            ("thumb-le", "2a20 ff21 0131 8840 7047", 42),  # LSL 256
            ("arm-le", "2a00a0e3 2010a0e3 1001a0e1 1eff2fe1", 0),
            ("arm-be", "e3a0002a e3a01021 e1a00170 e12fff1e", 21)):
        path.write_bytes(bytes.fromhex(code))
        text = run(nocode, "--raw=" + mode, "--base=1000", path)
        assert f"return {expected};" in text and "__asm__" not in text, text
    # FP sign bits are assembled as unsigned words by the decoder.
    for mode, code in (("thumb-le", "bfee000b 7047"), ("arm-le", "000abfee 1eff2fe1"),
                       ("arm-be", "eebf0a00 e12fff1e")):
        path.write_bytes(bytes.fromhex(code))
        assert "#-1." in run(nocode, "--raw=" + mode, "--print-instructions", path)
    for endian in ("<", ">"):
        def arm32(*words, flags=0):
            body = b"".join(struct.pack(endian + "I", w) for w in (*words, 0xe12fff1e))
            path.write_bytes(elf(body, bits=32, machine=40, address=0x1000, endian=endian, machine_flags=flags))
            return run(nocode, path)

        assert "return 0xffff8000;" in arm32(0xe3a00080, 0xe6ff0fb0)  # REVSH sign extends
        assert "return 7;" in arm32(0xe3a00080, 0xe6ff0f30, 0xe16f0f10)  # RBIT, CLZ
        assert "return -1;" in arm32(0xe3e00000, 0xe3a01002, 0xe0c10190, 0xe1a00001)  # SMULL overlap
        assert "return s0 + s1;" in arm32(0xee300a20, flags=0x05000400)
        assert "vadd.f32 d0, d0, d1" in arm32(0xf2000d01, flags=0x05000400)  # packed NEON
        # VCVTR, packed NEON and scaled conversions have different semantics.
        conversions = arm32(0xeebd0a40, 0xf3bb0700, 0xeebe0acc, flags=0x05000400)
        assert conversions.count("__asm__") == 3 and "std::isnan(" not in conversions, conversions
        for flags in (0, 0x04000400, 0x05000200, 0x05000600):
            assert "float s0" not in arm32(0xee300a20, flags=flags)
    path.write_bytes(bytes.fromhex("0028 8cbf 2a20 1620 7047"))
    listing = run(nocode, *thumb, "--print-instructions", path)
    assert "ite hi" in listing and "movhi" in listing and "movls" in listing, listing
    text = run(nocode, *thumb, path)
    assert "42" in text and "22" in text and "if (" in text and "__asm__" not in text, text
    path.write_bytes(bytes.fromhex("08b1 0720 7047 2a20 7047"))
    text = run(nocode, *thumb, path)
    assert "return 7;" in text and "return 42;" in text and "if (" in text, text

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

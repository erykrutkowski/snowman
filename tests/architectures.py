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

    # Flat input defaults to base zero. Numeric zeros must remain numbers.
    for mode, code in (("x86-64", "31c0c3"), ("i386", "31c0c3"), ("thumb-le", "00207047"),
                       ("arm-le", "0000a0e31eff2fe1"), ("aarch64", "00008052c0035fd6")):
        if mode == "aarch64" and mode not in available:
            continue
        path.write_bytes(bytes.fromhex(code))
        text = run(nocode, "--raw=" + mode, path)
        assert "return 0;" in text and "return fun_0;" not in text, text
    # A direct call to a function at zero still resolves as a call.
    path.write_bytes(bytes.fromhex("e8fbffffff c3"))
    assert "    fun_0();" in run(nocode, "--raw=x86-64", path)

    # MOV RAX,-7 then ADD RAX,RDI. The input is the minuend.
    path.write_bytes(bytes.fromhex("48c7c0f9ffffff 4801f8 c3"))
    assert "return rdi - 7;" in run(nocode, "--raw=x86-64", "--base=1000", path)

    # Check incoming versus outgoing carry, zero, sign and overflow.
    for mode in ("i386", "x86-64"):
        for code, result in (
                ("b82a000000 f8 83d82b", "0xffffffff"),  # 42 - 43 with no incoming borrow
                ("b82a000000 f9 83d801", "40"),
                ("b82a000000 f9 83d0ff 0f92c0 0fb6c0", "1"),  # Same value with carry out
                ("b8ffffff7f f9 83d000 0f90c0 0fb6c0", "1"),
                ("b800000080 f9 83d800 0f90c0 0fb6c0", "1"),
                ("b82a000000 f9 83d829 0f94c0 0fb6c0", "1"),
                ("b800400000 9e 0f94c0 0fb6c0", "1"),  # SAHF takes ZF from AH bit 6
                ("b800800000 9e 0f98c0 0fb6c0", "1"),
                ("b800040000 9e 0f9ac0 0fb6c0", "1")):
            path.write_bytes(bytes.fromhex(code + " c3"))
            text = run(nocode, "--raw=" + mode, "--base=1000", path)
            if mode == "i386" and result == "0xffffffff":
                result = "-1"
            assert f"return {result};" in text, (mode, code, text)
    path.write_bytes(bytes.fromhex("a5 c3"))
    assert "*rdi = *rsi;" in run(nocode, "--raw=x86-64", path)
    path.write_bytes(bytes.fromhex("f20fc2c101 c3"))
    text = run(nocode, "--raw=x86-64", path)
    assert "cmpsd xmm0" in text and "rdi" not in text and "rsi" not in text, text
    # A packed zero operation alone does not establish a scalar return.
    path.write_bytes(bytes.fromhex("0f57c0 c3"))
    assert "int128_t fun_1000()" in run(nocode, "--raw=x86-64", "--base=1000", path)
    # Clang at -O0 spills a double before converting it in place. The
    # untouched high half of the source is not part of the float result.
    path.write_bytes(bytes.fromhex("f20f114424f8 f20f104424f8 f20f5ac0 c3"))
    text = run(nocode, "--raw=x86-64", "--base=1000", path)
    assert "float fun_1000(double a1)" in text and "return static_cast<float>(a1);" in text, text
    # Converting a different register does not consume those upper bits.
    path.write_bytes(bytes.fromhex("f20f1007 f20f5ac1 c3"))
    assert "int128_t fun_1000(" in run(nocode, "--raw=x86-64", "--base=1000", path)

    # Thumb is an encoding mode of ARM32. IT predicates must survive
    # re-decoding for both display and analysis.
    thumb = ["--raw=thumb-le", "--base=1000"]
    path.write_bytes(bytes.fromhex("2320 0730 7047"))
    assert "return 42;" in run(nocode, *thumb, path)
    # Rotate a full register before extracting its field. The first
    # operand of an accumulating extend retains all 32 bits.
    for code, result in (
            ("4ff02c00 4ff60061 40fa91f0 7047", "42"),     # SXTAB ROR 8
            ("40f20010 4ff40031 10faa1f0 7047", "0x102"),  # UXTAH ROR 16
            ("4ff02851 5ffab1f0 7047", "42"),              # UXTB ROR 24
            ("4ff02c00 6ff48071 00fa91f0 7047", "42"),     # SXTAH ROR 8
            ("40f20010 4ff00071 50fab1f0 7047", "0x102")):  # UXTAB ROR 24
        path.write_bytes(bytes.fromhex(code))
        text = run(nocode, *thumb, path)
        assert f"return {result};" in text and "__asm__" not in text, text
    # ADR uses a word-aligned PC, even for wide instructions at 2 mod 4.
    for code, target in (("00bf 01a0 7047", "0x1008"), ("00bf aff20800 7047", "0xffc"),
                         ("00bf 0ff20400 7047", "0x1008")):
        path.write_bytes(bytes.fromhex(code))
        text = run(nocode, *thumb, path)
        assert f"return {target};" in text, text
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
    # STRD R0,R2 and LDRD R1,R3 explicitly name non-adjacent registers.
    # Also exercise a negative post-index followed by positive pre-index.
    for code in ("1120 0321 1922 6de90202 fde80213 c818 7047",
                 "1120 1921 84b0 02b0 6de80201 fde90223 d018 02b0 7047"):
        path.write_bytes(bytes.fromhex(code))
        text = run(nocode, *thumb, path)
        assert "return 42;" in text and "__asm__" not in text, text
    path.write_bytes(bytes.fromhex("1dee700f 7047"))
    assert '__arm_rsr("cp15:0:c13:c0:3")' in run(nocode, *thumb, path)
    # CMP seeds C. The first wide ADC consumes C and updates it only
    # with S set. A compact ADC in an IT block preserves it.
    for first, result in (("40eb0100", 2), ("50eb0100", 1)):
        path.write_bytes(bytes.fromhex("0020 0021 0028 " + first + " 40eb0100 7047"))
        assert f"return {result};" in run(nocode, *thumb, path)
    path.write_bytes(bytes.fromhex("0020 0021 0028 08bf 4841 40eb0100 7047"))
    text = run(nocode, *thumb, path)
    # The flags are known, so the branch that is never taken is not printed.
    assert "if (" not in text and " = 1;" in text and " + 1;" in text and "__asm__" not in text, text
    for endian in ("<", ">"):
        def arm32(*words, flags=0):
            body = b"".join(struct.pack(endian + "I", w) for w in (*words, 0xe12fff1e))
            path.write_bytes(elf(body, bits=32, machine=40, address=0x1000, endian=endian, machine_flags=flags))
            return run(nocode, path)

        for first, result in ((0xe0a00001, 2), (0xe0b00001, 1)):
            text = arm32(0xe3a00000, 0xe3a01000, 0xe3500000, first, 0xe0a00001)
            assert f"return {result};" in text, text
        # CMP R0,#0 always sets C, so this computes 1 + (20 << 1) + 1.
        text = arm32(0xe3a00000, 0xe3a01014, 0xe3500000, 0xe3a00001, 0xe0a00081)
        assert "return 42;" in text and "__asm__" not in text, text
        for words, result in (
                ((0xe3a0002c, 0xe3a01cfe, 0xe6a00471), "42"),
                ((0xe3a00c01, 0xe3a01802, 0xe6f00871), "0x102"),
                ((0xe3a0142a, 0xe6ef0c71), "42"),
                ((0xe3a0002c, 0xe3e01c01, 0xe6b00471), "42"),
                ((0xe3a00c01, 0xe3a01402, 0xe6e00c71), "0x102")):
            text = arm32(*words)
            assert f"return {result};" in text and "__asm__" not in text, (endian, words, text)
        # Exercise writeback, an overwritten base, and an overwritten offset.
        for words in (
            (0xe3a00011, 0xe3a01019, 0xe16d00f8, 0xe0cd20d8, 0xe0820003),  # STRD/LDRD
            (0xe3a00011, 0xe3a01019, 0xe14d00f8, 0xe24d0008, 0xe1c000d0, 0xe0800001),
            (0xe3a00011, 0xe3a01019, 0xe1a0200d, 0xe9220003, 0xe5920000, 0xe5921004, 0xe0800001),  # STMDB
            (0xe3a0002a, 0xe50d0008, 0xe3a01002, 0xe71d0101),  # LDR [SP,-R1,LSL #2]
            (0xe3a0002a, 0xe3a01002, 0xe72d0101, 0xe49d0008),  # STR [SP,-R1,LSL #2]!
            (0xe3a0002a, 0xe52d0008, 0xe3a01008, 0xe69d1001, 0xe51d0008),  # LDR R1,[SP],R1
            (0xe3a00011, 0xe3a01019, 0xe3a02008, 0xe12d00f2, 0xe3a00000, 0xe3a01000, 0xe08d00d2, 0xe0800001),
        ):
            text = arm32(*words)
            assert "return 42;" in text and "__asm__" not in text, (endian, words, text)
        assert '__arm_rsr("cp15:0:c13:c0:3")' in arm32(0xee1d0f70)
        assert "mrc " in arm32(0xee1d0f50)  # Different coprocessor register.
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

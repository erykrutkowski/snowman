"""Small A64 tests. Never execute the generated ELF or PE files."""
import re
import struct
import sys
import tempfile
from pathlib import Path

from images import elf, pe, run

RET = 0xd65f03c0
MOV42 = 0xd2800540
MOV7 = 0xd28000e0
START = 0x100002000


def code(*words):
    return struct.pack("<" + "I" * len(words), *words)


def check(nocode, path):
    def write(*words):
        path.write_bytes(elf(code(*words), machine=183, address=START))

    assert "aarch64" in run(nocode, "--help")
    # Scale backwards targets in unsigned address arithmetic above 4 GiB.
    write(MOV42, RET, 0x17fffffe, 0xf0ffffe0, 0x54ffff80, RET)
    backward = run(nocode, "--print-instructions", path)
    assert "b #0x100002000" in backward and "b.eq #0x100002000" in backward, backward
    assert "adrp x0, #0x100001000" in backward, backward
    write(0x1e3e1000, RET)
    assert "fmov s0, #-1." in run(nocode, "--print-instructions", path)
    assert "return (-1.0f);" in run(nocode, path)
    for words, result in [
        ((MOV42, RET), "42"),
        ((MOV42, 0x5ac01000, RET), "26"),  # CLZ W0, W0
        ((MOV42, 0x5ac00000, 0x5ac01000, RET), "1"),  # CLZ after RBIT
        ((MOV42, 0x5ac01800, RET), "1"),  # FEAT_CSSC CTZ W0, W0
        ((0xdac01be0, RET), "64"),  # CTZ X0, XZR
        ((MOV42, 0xdac00800, RET), "0x2a000000"),  # REV32 preserves word order
        ((0xdac013e0, RET), "64"),  # CLZ X0, XZR
        ((0x5ac017e0, RET), "31"),  # CLS W0, WZR
        ((0x92800000, 0xdac01400, RET), "63"),  # CLS X0, X0 for -1
        ((0xd2f00000, 0xdac01400, RET), "0"),  # INT64_MIN has no redundant sign bits
        ((MOV7, 0x52800041, 0x9b210000, RET), "21"),  # SMADDL with Rd == Ra
        ((MOV7, 0x52800041, 0x9ba18000, RET), "-7"),  # UMSUBL with Rd == Ra
        ((0xeb1f03ff, 0x9a1f03e0, RET), "1"),  # CMP ZR,ZR seeds C for ADC
        ((0xab1f03ff, 0xda1f03e0, RET), "-1"),  # CMN clears C, NGC X0,XZR
        ((0x92800000, 0xeb1f03ff, 0x9a000000, 0x9a9f37e0, RET), "1"),  # ADC preserves C
        ((0x92800000, 0xeb1f03ff, 0xba1f001f, 0x9a9f37e0, RET), "1"),  # ADCS XZR still sets C
        ((0x92800000, 0xab1f03ff, 0xfa000000, 0x9a9f37e0, RET), "0"),  # SBCS equal with borrow
        ((MOV42, 0x52800041, 0xb8215be0, 0xb9400be0, RET), "42"),  # STR UXTW #2
        ((MOV42, 0x52800041, 0xf9000be0, 0xf8617be0, RET), "42"),  # LDR LSL #3
        ((0x92800000, 0x52800041, 0x38216be0, 0x38a1cbe0, RET), "-1"),  # STRB, LDRSB
        ((0x92800000, 0x52800041, 0x290107e0, 0x694107e0, RET), "-1"),  # LDPSW
        ((0x92800000, 0x2a0003e0, RET), "0xffffffff"),  # MOVN X0,0 then MOV W0,W0
        ((0xd2800040, 0xaac007e0, RET), "1"),  # ORR with ROR
        ((0x92800000, 0xd2800021, 0xeb01001f, 0x1a9fa7e0, RET), "1"),  # -1 < 1
        ((0x92800000, 0xd2800021, 0xeb01001f, 0x1a9f27e0, RET), "0"),  # unsigned LO
        ((MOV7, 0xf1018c1f, 0xb1000401, 0x9a9fd7e0, RET), "1"),  # ADDS replaces CMP before GT
        ((MOV7, 0xf240001f, 0x9a9f87e0, RET), "1"),  # TST clears C before LS
        ((0xd2800001, 0xf100003f, 0xda9f13e0, RET), "-1"),  # CSETM EQ
        ((0xd2800001, 0xda82e020, RET), "0"),  # CSINV AL always selects X1
        ((MOV7, 0xd2800801, 0x9ac12c00, RET), "7"),  # rotate by 64
        ((MOV42, 0xd2800802, 0x93c00040, RET), "42"),  # EXTR by 0 uses Rm
        ((MOV7, 0xd2800421, 0x1ac12000, RET), "14"),  # W shift by 33
        ((MOV42, 0x937c0c00, RET), "-96"),  # SBFIZ X0, X0, 4, 4
        ((MOV42, 0x131d0c00, RET), "0xffffffd0"),  # SBFIZ W0 clears upper X0
        ((0x92800000, 0x93441c00, RET), "-1"),  # SBFX from bit 4
        ((MOV42, 0xd2800801, 0xb3441c20, RET), "36"),  # BFXIL preserves high bits
        ((0x92800000, 0xd2800421, 0x9ac12800, RET), "-1"),  # ASRV
        ((MOV42, 0x92800001, 0x8b218400, RET), "40"),  # ADD with SXTB and shift
        ((MOV42, 0x92800001, 0x8b212800, RET), "0x40026"),  # ADD with UXTH
        ((0xd2800500, 0xd2800041, 0xa9bf07e0, 0xaa1f03e0, 0xaa1f03e1,
          0xa8c107e0, 0x8b010000, RET), "42"),  # STP pre-index, LDP post-index
        # No writeback. The first or second LDP destination can be the base.
        ((0xd2800220, 0xd2800321, 0xa9bf07e0, 0x910003e0, 0xa9400400,
          0x8b010000, 0x910043ff, RET), "42"),
        ((0xd2800220, 0xd2800321, 0xa9bf07e0, 0x910003e1, 0xa9400420,
          0x8b010000, 0x910043ff, RET), "42"),
        ((0x14000002, MOV7, MOV42, RET), "42"),  # B skips the first write
    ]:
        write(*words)
        result_text = run(nocode, path)
        if result.startswith("0xffffff"):
            # The unsigned type shows that the upper half of X0 is clear.
            assert "uint32_t fun_" in result_text, (words, result_text)
        assert f"return {result};" in result_text and "__asm__" not in result_text, (words, result_text)
    # X1 = -7. Only ADD allows the simplifier to swap the operands.
    for op, expression in ((0x8b000020, "x0 - 7"), (0x8b010000, "x0 - 7"),
                           (0xcb010000, "x0 + 7"), (0xcb000020, "-7 - x0")):
        write(0x928000c1, op, RET)
        assert f"return {expression};" in run(nocode, path)
    write(0x92800000, 0xd2800001, 0xf100003f, 0x1a810000, RET)  # CSEL W0, W0, W1, EQ
    output = run(nocode, path)
    assert "uint32_t fun_" in output and "0xffffffff" in output and "__asm__" not in output, output
    write(0xb4000060, MOV42, RET, MOV7, RET)  # CBZ
    output = run(nocode, path)
    assert "if (" in output and "return 7;" in output and "return 42;" in output, output
    write(0xf100141f, 0x54000062, MOV42, RET, MOV7, RET)  # CMP, B.HS
    output = run(nocode, path)
    assert "x0 >= 5" in output and "return 7;" in output and "return 42;" in output, output
    write(0xd53bd040, RET)  # MRS X0, TPIDR_EL0
    assert '__arm_rsr64("3:3:13:0:2")' in run(nocode, path)
    write(0xd53bd060, 0xd53b4400, RET)  # TPIDRRO_EL0 and FPCR are different.
    output = run(nocode, path)
    assert output.count("__asm__") == 2 and "__arm_rsr64" not in output, output
    for first, second, reg in ((0x1e222020, 0x1e214410, "s"), (0x1e622020, 0x1e614408, "d")):
        # FCMP, FCCMPE / FCCMP, CSET MI. Both comparisons must survive.
        write(first, second, 0x1a9f57e0, RET)
        output = run(nocode, path)
        assert "__asm__" not in output and f"{reg}1 < {reg}2" in output and f"{reg}0 < {reg}1" in output, output
    write(0x1e212800, RET)  # FADD S0, S0, S1
    output = run(nocode, path)
    assert "(float s0, float s1)" in output and "return s0 + s1;" in output, output
    write(0x1e601000, 0x1e2c1000, RET)  # S0 overwrites the low half and clears stale D0 data.
    output = run(nocode, path)
    assert "float " in output and "return 0.5f;" in output, output
    write(0x9e6703e0, RET)  # FMOV D0, XZR
    assert "return 0.0;" in run(nocode, path)
    # Scalar D-register integer operations. A shift by 64 must never
    # turn into an out-of-range C++ shift or a wrapped shift by zero.
    for op, result in ((0x7f400400, "return 0;"), (0x5f400400, ">> 63"),
                       (0x7f401400, "x0"),
                       (0x5f405400, "x0"),
                       (0x2f07e7e0, "return 0xffffffffffffffff;"),
                       (0x2f04e6a0, "return 0xff0000ff00ff00ff;")):
        write(0x9e670000, op, 0x9e660000, RET)
        output = run(nocode, path)
        assert result in output and "__asm__" not in output and ">> 64" not in output, output
    # Packed operations work on the two halves. Other lanes than those of 64
    # bits need a function: ADD .2D, SSHR .2D #64, SSHR .2S #1, UMOV.
    write(0x4ee08400, 0x4f400400, 0x0f3f0400, 0x9e660000, RET)
    output = run(nocode, path)
    assert "__asm__" not in output and "vshr_n_s32(" in output and ">> 63" in output and ">> 64" not in output, output
    write(0xdac01800, RET)
    assert "ctz x0, x0" in run(nocode, "--print-instructions", path)
    assert "std::countr_zero(x0)" in run(nocode, path)
    write(0xfc627800, RET)  # LDR D0, [X0, X2, LSL #3]
    output = run(nocode, path)
    assert "double " in output and "__asm__" not in output, output
    write(0xf8a16800, 0x3dc00020, 0x4e21d400, 0x9e660000, RET)  # PRFM stays opaque. LDR Q copies two halves.
    output = run(nocode, path)
    assert output.count("__asm__") == 1 and "prfm " in output and "vadd_f32(" in output, output
    for op, expected in ((0x1e18e000, " * 256.0f"), (0x1e58c400, " * 32768.0"), (0x1e02e000, " / 256.0f"),  # Fixed-point.
                         (0x0ea1b800, "vcvt_s32_f32("), (0x4ea1b800, "vcvt_s32_f32("), (0x5ea1b800, "vcvt_s32_f32("),
                         (0x1e244000, "roundevenf("), (0x1e274000, "std::rint("), (0x1e67c000, "std::nearbyint("),
                         (0x1e214800, "fmaximumf("), (0x1e615800, "fminimum("), (0x1e216800, "std::fmax("), (0x1e617800, "std::fmin("),
                         (0x1ac14800, "__crc32w("), (0x9ac15c00, "__crc32cd("), (0x1ac04000, "__crc32b(")):
        general = 0x1e000000 <= op < 0x1f000000 and expected[1] == "*" or op & 0x7f000000 == 0x1a000000
        write(op, *(() if general else (0x9e660000,)), RET)
        output = run(nocode, path)
        assert expected in output and "__asm__" not in output, (hex(op), expected, output)
    for op, rounding in ((0x1e300000, "std::floor"), (0x1e280000, "std::ceil"), (0x1e240000, "std::round"), (0x1e200000, "roundeven")):
        for wide in (0, 1 << 31):
            for double in (0, 1 << 22):
                for unsigned in (0, 1 << 16):
                    write(op | wide | double | unsigned, RET)
                    output = run(nocode, path)
                    assert re.search(rounding + r"f?\(", output) and "__asm__" not in output, output
                    assert ("std::isnan(" in output) == (not unsigned), output
    write(0xffffffff, RET)
    assert ".inst 0xffffffff" in run(nocode, path)
    write(MOV42, RET)
    listing = run(nocode, "--print-instructions", path)
    assert "100002000:" in listing and "100002004:" in listing, listing
    assert "0x0000000100002004" in run(nocode, "--print-ranges", path)
    partial = f"--range={START + 1:x}:{START + 7:x}"
    assert not run(nocode, "--print-instructions", partial, path)
    for image in (elf(code(MOV42, RET), bits=32, machine=183, address=0x1000),
                  elf(code(MOV42, RET), machine=183, endian=">")):
        path.write_bytes(image)
        run(nocode, "--print-sections", path, error=True)
    for bits in (32, 64):
        image = pe(bits=bits)
        struct.pack_into("<H", image, 132, 0xaa64)
        struct.pack_into("<I", image, 152 + (224 if bits == 32 else 240) + 8, 8)
        image[512:520] = code(MOV42, RET)
        path.write_bytes(image)
        if bits == 32:
            run(nocode, "--print-sections", path, error=True)
        else:
            assert "return 42;" in run(nocode, path)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp) / "sample")

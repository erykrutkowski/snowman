"""Small O32 programs that distinguish delayed transfers from ordinary jumps."""

import struct
import sys
import tempfile
from pathlib import Path

from images import elf, run


def check(binary, path, endian):
    jr_ra = 0x03e00008
    return_42 = 0x2402002a

    def write(*words, flags=0x70001000):
        data = struct.pack(endian + "I" * len(words), *words)
        path.write_bytes(elf(data, bits=32, machine=8, address=0x1000, endian=endian, machine_flags=flags))

    # The slot changes the return value, and must run exactly once.
    write(0x24020028, jr_ra, 0x24420002)
    assert "jr $ra" in run(binary, "--print-instructions", path)
    assert "return 42;" in run(binary, path)
    # The slot changes $ra after the target has been read.
    write(return_42, jr_ra, 0x241f0000)
    assert "return 42;" in run(binary, path)
    # beqz $a0, 0x100c with a nontrivial slot, executed on both paths.
    write(0x10800002, return_42, 0x24020001, jr_ra, 0)
    result = run(binary, path)
    assert result.index("= 42;") < result.index("if (a0)") < result.index("= 1;"), result
    write(jr_ra, 0x2402ffff)
    assert "return -1;" in run(binary, path)

    for words in ((jr_ra,), (jr_ra, jr_ra), (0x10000000, 0), (0x50800001, 0)):
        write(*words)
        run(binary, path, error=True)
    for flags in (0x90000000, 0x02000000, 0x04000000, 0x20):
        write(jr_ra, return_42, flags=flags)
        run(binary, "--print-sections", path, error=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        for order in ("<", ">"):
            check(sys.argv[1], Path(tmp) / "mips.elf", order)

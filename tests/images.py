"""Generate small, deterministic, sectionless ELF images and test nocode without executing them."""

import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def elf(code, *, bits=64, machine=62, address=0x100001000, endian="<", tail=0, flags=5,
        file_size=None, machine_flags=0):
    """One PT_LOAD, with code immediately after the ELF and program headers."""
    wide = bits == 64
    ident = b"\x7fELF" + bytes([2 if wide else 1, 1 if endian == "<" else 2, 1]) + bytes(9)
    eh, ph = (64, 56) if wide else (52, 32)
    header = struct.pack(endian + ("HHIQQQIHHHHHH" if wide else "HHIIIIIHHHHHH"),
                         2, machine, 1, address, eh, 0, machine_flags, eh, ph, 1, 0, 0, 0)
    offset = eh + ph
    size = len(code) if file_size is None else file_size
    memory = len(code) + tail
    if wide:
        segment = struct.pack(endian + "IIQQQQQQ", 1, flags, offset, address, address, size, memory, 1)
    else:
        segment = struct.pack(endian + "IIIIIIII", 1, offset, address, address, size, memory, flags, 1)
    return ident + header + segment + code


def run(binary, *args, error=False):
    result = subprocess.run([binary, *args], capture_output=True, encoding="utf-8", timeout=15)
    assert result.returncode == int(error), (args, result)
    if error:
        assert result.stderr.startswith("nocode:"), result
    return result.stdout


def check(binary, directory):
    path = directory / "fixture.elf"
    # mov eax, 42 / ret, two unused bytes, mov eax, 7 / ret
    code = bytes.fromhex("b8 2a 00 00 00 c3 90 90 b8 07 00 00 00 c3")
    path.write_bytes(elf(code, tail=16))
    sections = run(binary, "--print-sections", path)
    assert "start = 0x100001000, size = 0xe, flags = rx,code" in sections, sections
    assert "start = 0x10000100e, size = 0x10, flags = rx,bss" in sections, sections
    bounds = ["--from=0x100001000", "--to=100001006"]
    listing = run(binary, "--print-instructions", *bounds, path)
    assert listing == run(binary, *bounds, "--print-instructions", path)
    assert re.findall(r"^([0-9a-f]+):", listing, re.M) == ["100001000", "100001005"], listing
    selected = run(binary, "--range=100001008:10000100e", "--range=100001000:100001006",
                   "--print-instructions", path)
    assert re.findall(r"^([0-9a-f]+):", selected, re.M) == [
        "100001000", "100001005", "100001008", "10000100d"
    ], selected

    text = directory / "source with spaces.cpp"
    spans = directory / "source.ranges"
    assert not run(binary, f"--print-cxx={text}", f"--print-ranges={spans}", *bounds, path)
    source = text.read_text(encoding="utf-8")
    assert source == run(binary, *bounds, path) and "return 42;" in source, source
    mapping = spans.read_text(encoding="utf-8")
    assert mapping == run(binary, "--print-ranges", *bounds, path)
    rows = [tuple(map(int, row.split()[1:])) for row in mapping.splitlines()]
    assert rows and any(source[start:end] == "return 42;" for start, end in rows), mapping
    for line in mapping.splitlines():
        address, start, end = line.split()
        assert int(address, 16) in (0x100001000, 0x100001005)
        assert 0 <= int(start) < int(end) <= len(source)

    for options in (["--from=0"], ["--to=1"], ["--range=1:0"], ["--range=0:0"], ["--range=-1:1"],
                    ["--range=0:1"], ["--range=x:2"], ["--range=1:10000000000000000"],
                    ["--range=1:2:3"], ["--range=0:2", "--range=1:3"], ["--print-cxx="]):
        run(binary, *options, path, error=True)

    path.write_bytes(elf(code, bits=32, machine=3, address=0))
    zero = run(binary, "--print-instructions", "--from=0", "--to=6", path)
    assert zero.startswith("0:") and "ret" in zero and "nop" not in zero, zero

    # ByteAddr is signed. Exercise both limits without crossing either one.
    for address in (0x7ffffffffffffff9, 0x8000000000000000, 0xfffffffffffffff0):
        path.write_bytes(elf(code[:6], address=address))
        window = f"--range={address:x}:{address + 6:x}"
        assert "return 42;" in run(binary, window, path)
        assert f"0x{address + 5:016x}" in run(binary, "--print-ranges", window, path)

    for bits, machine, last in [(64, 62, "fa"), (32, 3, "fb")]:
        marker = bytes.fromhex("f3 0f 1e " + last)
        path.write_bytes(elf(marker + code[:6], bits=bits, machine=machine, address=0x2000))
        listing = run(binary, "--print-instructions", path)
        assert f"2000:\tendbr{bits}" in listing and "2004:\tmov" in listing, listing
        result = run(binary, path)
        assert "fun_2000(" in result and "return 42;" in result, result

    for raw, expected in [
        ("b8 01 00 00 00 d1 c0 c3", 2),  # rol eax, 1
        ("b8 01 00 00 00 d1 c8 c3", "0x80000000"),  # ror eax, 1
        ("b8 01 00 00 00 c1 c0 05 c3", 32),
        ("b8 01 00 00 00 c1 c8 02 c3", "0x40000000"),
        ("b8 01 00 00 00 c1 c0 20 c3", 1),  # count masked to zero
        ("b8 01 00 00 00 d1 c8 0f 92 c0 0f b6 c0 c3", 1),  # ror / setc
        ("b8 81 00 00 00 c0 c0 08 0f 92 c0 0f b6 c0 c3", 1),  # rol al, 8 / setc
        ("66 0f ef c0 66 0f 7e c0 c3", 0),  # pxor, movd
        ("0f 57 c0 66 48 0f 7e c0 c3", 0),  # xorps, 64-bit transfer
        ("b8 2a 00 00 00 66 0f 6e c8 31 c0 0f 28 c1 66 0f 7e c0 c3", 42),
        ("b8 2a 00 00 00 66 0f 6e c8 0f 57 c0 0f 56 c1 66 0f 7e c0 c3", 42),
    ]:
        path.write_bytes(elf(bytes.fromhex(raw)))
        result = run(binary, path)
        assert f"return {expected};" in result and "__asm__" not in result, result
    path.write_bytes(elf(bytes.fromhex("cc cd 03 66 0f ef 07 c3")))
    result = run(binary, path)
    assert "int3" in result and "int 0x3" in result and "pxor xmm0, [rdi]" in result, result

    for order in ("<", ">"):
        arm = struct.pack(order + "II", 0xE3A0002A, 0xE12FFF1E)  # mov r0, #42 / bx lr
        path.write_bytes(elf(arm, bits=32, machine=40, address=0x8000, endian=order))
        listing = run(binary, "--print-instructions", path)
        assert "mov r0" in listing and "bx lr" in listing, listing
        assert "return 42;" in run(binary, path)

    path.write_bytes(elf(b"", tail=1024, flags=6))
    assert "flags = rw,bss" in run(binary, "--print-sections", path)
    assert not run(binary, "--print-instructions", path)
    for invalid in (elf(code)[:-1], elf(code, file_size=len(code) + 1), elf(code)[:83],
                    elf(code, address=0x7ffffffffffffffc), b"short file"):
        path.write_bytes(invalid)
        run(binary, "--print-sections", path, error=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp))

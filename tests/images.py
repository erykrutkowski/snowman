"""Generate small, deterministic, ELF and PE images and test nocode without executing them."""

import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

if not __debug__:
    raise RuntimeError("The test suite requires Python assertions. Remove -O and PYTHONOPTIMIZE.")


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


def thumb_elf():
    # Sectionless Thumb ELF with an odd entry point and two-operand ADDS.
    # The wide ADD starts two bytes into a word.
    image = bytearray(elf(bytes.fromhex("2020 00f10700 0330 7047"), bits=32, machine=40, address=0x1000))
    struct.pack_into("<I", image, 24, 0x1001)
    return image


def pe(*, bits=64, padding=True, reloc=False):
    """PE image with a file-aligned code section and zero-filled data."""
    data = bytearray(1536 if reloc else 1024)
    wide = bits == 64
    base = 0x140000000 if wide else 0x400000
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 128)
    size = 240 if wide else 224
    struct.pack_into("<4sHHIIIHH", data, 128, b"PE\0\0", 0x8664 if wide else 0x14c,
                     3 if reloc else 2, 0, 0, 0, size, 2)
    header = 152
    skip = bits // 8 if reloc else 0
    struct.pack_into("<H", data, header, 0x20b if wide else 0x10b)
    struct.pack_into("<II", data, header + 16, 0x1000 + skip, 0x1000)
    struct.pack_into("<Q" if wide else "<I", data, header + (24 if wide else 28), base)
    struct.pack_into("<II", data, header + 32, 4096, 512)
    struct.pack_into("<II", data, header + 56, 16384 if reloc else 12288, 512)
    directories = header + size - 128
    struct.pack_into("<I", data, directories - 4, 16)
    section = header + size
    fmt = "<8sIIII12xI"
    struct.pack_into(fmt, data, section, b".text", skip + 6 if padding else 1024,
                     0x1000, 512, 512, 0x60000020)
    struct.pack_into(fmt, data, section + 40, b".bss", 64, 0x2000, 0, 0, 0xc0000080)
    if reloc:
        struct.pack_into("<II", data, directories + 5 * 8, 0x3000, 12)
        struct.pack_into(fmt, data, section + 80, b".reloc", 12, 0x3000, 512, 1024, 0x42000040)
        struct.pack_into("<Q" if wide else "<I", data, 512, base + 0x2000)
        struct.pack_into("<IIHH", data, 1024, 0x1000, 12, 0xa000 if wide else 0x3000, 0)
    data[512 + skip:1024] = bytes.fromhex("b8 2a 00 00 00 c3").ljust(512 - skip, b"\xcc")
    return data


def run(binary, *args, error=False):
    # A sanitizer build on a busy computer can need a minute for a large program.
    result = subprocess.run([binary, *args], capture_output=True, encoding="utf-8", timeout=300)
    assert result.returncode == int(error), (args, result)
    if error:
        assert result.stderr.startswith("nocode:"), result
    return result.stdout


def check(binary, directory):
    version = run(binary, "--version").strip()
    assert version.startswith("nocode ") and "Version: " + version[7:] + "\n" in run(binary, "--help"), version
    path = directory / "fixture.elf"
    path.write_bytes(thumb_elf())
    assert "entry point = 0x1000" in run(binary, "--print-sections", path)
    assert "return 42;" in run(binary, path)
    listing = run(binary, "--print-instructions", path)
    assert re.findall(r"^([0-9a-f]+):", listing, re.M) == ["1000", "1002", "1006", "1008"], listing
    assert not run(binary, "--range=1002:1004", "--print-instructions", path)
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

    path = directory / "fixture.exe"
    for bits, start in ((32, 0x401000), (64, 0x140001000)):
        for reloc in (False, True):
            path.write_bytes(pe(bits=bits, reloc=reloc))
            entry = start + (bits // 8 if reloc else 0)
            sections = run(binary, "--print-sections", path)
            assert f"entry point = 0x{entry:x}" in sections and "size = 0x40, flags = rw,bss" in sections, sections
            listing = run(binary, "--print-instructions", path)
            assert re.findall(r"^([0-9a-f]+):", listing, re.M) == [f"{entry:x}", f"{entry + 5:x}"], listing
            result = run(binary, path)
            assert "return 42;" in result and "__asm__" not in result, result
    path.write_bytes(pe(padding=False))
    assert "size = 0x400" in run(binary, "--print-sections", path)
    assert len(run(binary, "--print-instructions", path).splitlines()) == 508
    path.write_bytes(pe()[:515])
    run(binary, "--print-sections", path, error=True)

    # COFF has 18-byte records and a separate string table. The first
    # function is in an odd record above 4 GiB. One auxiliary record follows.
    symbols = pe()
    struct.pack_into("<II", symbols, 140, len(symbols), 4)
    record = "<8sIhHBB"
    symbols += struct.pack(record, b"data", 0, 2, 0, 2, 0)
    symbols += struct.pack(record, b"_Z3fooi", 0, 1, 0x20, 2, 1)
    symbols += struct.pack(record, b"aux", 0, 1, 0, 2, 0)
    symbols += struct.pack(record, struct.pack("<II", 0, 4), 4, 2, 0, 2, 0)
    name = b"long_variable_name\0"
    symbols += struct.pack("<I", len(name) + 4) + name
    path.write_bytes(symbols)
    description = run(binary, "--print-symbols", "--demangle", path)
    assert "foo(int)" in description and "value = 0x140001000" in description, description
    assert "long_variable_name" in description and "value = 0x140002004" in description, description
    assert "aux" not in description, description


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp))

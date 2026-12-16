"""Generate and inspect foreign images using Clang and LLD without any target SDK."""
from pathlib import Path
import subprocess
import sys

from images import run


def generate(nocode, tools, out):
    out.mkdir(parents=True, exist_ok=True)
    source = Path(__file__).resolve().parent / "fixtures" / "answer.c"
    targets = [
        ("armv7-linux-gnueabi", "arm.elf", "ld.lld", ["-e", "answer"]),
        ("i386-linux-gnu", "i386.elf", "ld.lld", ["-e", "answer"]),
        ("x86_64-apple-darwin", "amd64.macho", "ld64.lld",
         ["-arch", "x86_64", "-platform_version", "macos", "11.0", "11.0", "-e", "_answer"]),
        ("x86_64-windows-msvc", "amd64.exe", "lld-link",
         ["-entry:answer", "-subsystem:console", "-nodefaultlib"]),
    ]
    if "aarch64" in run(nocode, "--help"):
        targets.extend([
            ("aarch64-linux-gnu", "arm64.elf", "ld.lld", ["-e", "answer"]),
            ("arm64-apple-darwin", "arm64.macho", "ld64.lld",
             ["-arch", "arm64", "-platform_version", "macos", "11.0", "11.0", "-e", "_answer"]),
            ("aarch64-windows-msvc", "arm64.exe", "lld-link",
             ["-entry:answer", "-subsystem:console", "-nodefaultlib"]),
        ])
    for triple, name, linker, options in targets:
        image = out / name
        obj = out / (name + ".o")
        subprocess.run([tools / "clang", "--target=" + triple, "-O2", "-c", source, "-o", obj],
                       check=True, timeout=30)
        dest = ["-out:" + str(image)] if linker == "lld-link" else ["-o", image]
        subprocess.run([tools / linker, *options, *dest, obj], check=True, timeout=30)
        listing = run(nocode, "--print-instructions", image)
        text = run(nocode, image)
        (out / (name + ".asm")).write_text(listing, encoding="utf-8")
        (out / (name + ".cpp")).write_text(text, encoding="utf-8")
        assert "return 42;" in text and "__asm__" not in text, text
        print(f"{triple}: {image.name} returned 42 in the generated code")


if __name__ == "__main__":
    generate(sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]).resolve())

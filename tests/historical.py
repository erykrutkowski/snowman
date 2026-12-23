"""Read Snowman's last in-tree examples directly from Git, without running any of them."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
REVISION = "d0022598704ea42956d955efc87b3e59c97fc9d3"


def git(*args):
    return subprocess.check_output(["git", "--no-replace-objects", "-C", ROOT, *args])


def collect(directory):
    paths = []
    for row in git("ls-tree", "-z", REVISION + ":examples").split(b"\0"):
        if not row:
            continue
        metadata, raw_name = row.split(b"\t", 1)
        _mode, kind, oid = metadata.decode().split()
        if kind != "blob":
            continue
        name = raw_name.decode()
        if not re.fullmatch(r"[0-9]{3}_[a-zA-Z0-9_.]+", name):
            raise ValueError(f"Unexpected example name {name}")
        path = directory / name
        path.write_bytes(git("cat-file", "blob", oid))
        paths.append(path)
    if len(paths) != 45:
        raise ValueError(f"Expected 45 examples, found {len(paths)}")
    return paths


def check(nocode, paths):
    metrics = dict.fromkeys(("reinterpret_cast<", "static_cast<", "goto ", "__asm__"), 0)
    expected = {"002_gcd": "gcd(", "003_gcd_m32": "gcd(",
                "048_bit_precise": "= 0x102;", "049_implicit_zero_extend": "= 2;",
                "053_a_plus_b.o": "double f(double a1, double a2)"}
    for path in paths:
        result = subprocess.run([nocode, path], capture_output=True, encoding="utf-8", timeout=360)
        if path.name == "032_invalid_elf":
            if result.returncode != 1 or result.stdout or "Unknown machine id" not in result.stderr:
                raise RuntimeError(f"Expected an unknown-machine error for {path.name}: {result.stderr}")
            continue
        if result.returncode or not result.stdout.strip() or expected.get(path.name, "") not in result.stdout:
            raise RuntimeError(f"{path.name} failed with status {result.returncode}: {result.stderr}")
        if path.name == "053_a_plus_b.o" and "return a1 + a2;" not in result.stdout:
            raise RuntimeError("The scalar double addition was not recovered")
        # This relocatable object's first function starts at address zero.
        # The masked argument words are numeric zeros, independent of how
        # the call target itself is named or relocated.
        if path.name == "056_call_struct.o" and ", 0, 0);" not in result.stdout:
            raise RuntimeError("Zero argument words were confused with a function address")
        for token in metrics:
            metrics[token] += result.stdout.count(token)
    print(f"{nocode}: 44 inputs produced text, 1 invalid image rejected. Text counts: {metrics}")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: historical.py path/to/nocode [another/nocode ...]")
    with tempfile.TemporaryDirectory() as tmp:
        samples = collect(Path(tmp))
        for tool in sys.argv[1:]:
            check(tool, samples)

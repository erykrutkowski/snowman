"""Recheck a locally built release before upload, using the extracted programs."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def require(condition, reason):
    if not condition:
        sys.exit(reason)


def check_members(archive, name, tag):
    docs = subprocess.check_output(
        ["git", "ls-tree", "-r", "--name-only", tag + "^{commit}", "--", "doc"],
        cwd=ROOT, text=True).splitlines()
    files = {"bin/nocode", "bin/snowman", "AUTHORS.md", "README.asciidoc", "README.md",
             "VERSION", "dark.qss", "doc/CAPSTONE_LICENSE.TXT", "doc/CAPSTONE_LICENSE_LLVM.TXT",
             *docs}
    expected = {name + "/" + path for path in files}
    directories = {str(parent) for path in expected for parent in Path(path).parents if parent != Path(".")}
    seen = set()
    for member in archive:
        require(member.name not in seen, "Duplicate entry in the Linux archive")
        seen.add(member.name)
        if member.isdir():
            require(member.name in directories, "Unexpected directory in the Linux archive")
        else:
            require(member.isfile() and member.name in expected, "Unexpected entry in the Linux archive")
    require(expected <= seen, "Incomplete Linux archive")


def verify(build, dist, temp):
    tag = (ROOT / "VERSION").read_text().strip()
    stem = "snowman-" + tag[1:]
    name = stem + "-linux-x86_64"
    binary = dist / (name + ".tar.gz")
    source = dist / (stem + "-source.tar.gz")
    assets = {binary, source, dist / "SHA256SUMS"}
    require(set(dist.iterdir()) == assets and all(p.is_file() and not p.is_symlink() for p in assets),
            "Expected exactly two release archives and SHA256SUMS in the distribution directory")
    sums = (dist / "SHA256SUMS").read_text().splitlines()
    expected = [hashlib.sha256(p.read_bytes()).hexdigest() + "  " + p.name for p in (binary, source)]
    require(sorted(sums) == sorted(expected), "Wrong checksum or asset list")
    original = subprocess.check_output(["git", "archive", "--format=tar", "--prefix=" + stem + "/",
                                        tag + "^{commit}"], cwd=ROOT)
    with gzip.open(source, "rb") as stream:
        require(stream.read() == original, "Source archive differs from the tag")
    with tarfile.open(binary) as archive:
        check_members(archive, name, tag)
        archive.extractall(temp, filter="data")
    root = temp / name
    cli = root / "bin/nocode"
    gui = root / "bin/snowman"
    for path in (cli, gui):
        info = subprocess.check_output(["readelf", "-h", "-d", path], text=True, env=dict(os.environ, LC_ALL="C"))
        require("ELF64" in info and "X86-64" in info, "Unexpected host architecture")
        require("RPATH" not in info and "RUNPATH" not in info, "Unexpected library search path")
        require(b"/home/" not in path.read_bytes(), "Local home directory in " + path.name)
    for path in ("AUTHORS.md", "doc/licenses.asciidoc", "doc/release.md", "VERSION"):
        require((root / path).read_bytes() == (ROOT / path).read_bytes(), "Missing or stale " + path)
    env = os.environ.copy()
    for key in ("LD_LIBRARY_PATH", "LD_PRELOAD", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH"):
        env.pop(key, None)
    require(subprocess.check_output([cli, "--version"], env=env, text=True).strip() == "nocode " + tag,
            "Incorrect version")
    subprocess.run([sys.executable, ROOT / "tests/architectures.py", cli], check=True, env=env)

    # Reuse the CMake test configuration, including its exact compiler paths.
    # Run unit tests from the build. Redirect integration tests to the archive.
    tests = json.loads(subprocess.check_output(["ctest", "--test-dir", build, "--show-only=json-v1"]))["tests"]
    required = {"dataflow", "printer", "instructions", "images", "architectures", "arm64", "arm64-corpus",
                "mips", "corpus", "targets", "android-arm", "arm-jni", "arm-numeric", "historical", "gui"}
    require(required <= {t["name"] for t in tests}, "Incomplete release test configuration")
    replacements = {str(build / "nocode/nocode"): str(cli), str(build / "snowman/snowman"): str(gui)}
    for t in tests:
        cmd = [replacements.get(arg, arg) for arg in t["command"]]
        if t["name"] in required - {"dataflow", "printer", "instructions"}:
            require(str(cli) in cmd, "Missing packaged CLI in " + t["name"])
        if t["name"] == "gui":
            require(str(gui) in cmd, "Missing packaged GUI")
        print("Checking", t["name"], flush=True)
        subprocess.run(cmd, check=True, env=env, cwd=temp, timeout=600)
    print(tag, "verified with", len(tests), "suites")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("dist", type=Path)
    args = parser.parse_args()
    require(hasattr(tarfile, "data_filter"), "Use Python 3.12 or a version with tar extraction filters")
    with tempfile.TemporaryDirectory() as work:
        verify(args.build.resolve(), args.dist.resolve(), Path(work))

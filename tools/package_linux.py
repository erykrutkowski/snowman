"""Package a tested, tagged Linux build. No network or GitHub credentials needed."""
import argparse
import gzip
import hashlib
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def output(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def compress(destination, *command):
    with destination.open("xb") as target, tempfile.TemporaryFile() as raw:
        subprocess.run(command, cwd=ROOT, stdout=raw, check=True)
        raw.seek(0)
        with gzip.GzipFile(filename="", mode="wb", fileobj=target, mtime=0) as stream:
            shutil.copyfileobj(raw, stream)


def package(build, destination):
    if sys.platform != "linux" or platform.machine() != "x86_64":
        sys.exit("This package is for native Linux x86-64 builds.")
    tag = (ROOT / "VERSION").read_text().strip()
    if output("git", "rev-parse", "HEAD") != output("git", "rev-parse", tag + "^{commit}"):
        sys.exit("Check out the tag named by VERSION before packaging.")
    if output("git", "status", "--porcelain", "--untracked-files=no"):
        sys.exit("Tracked files differ from the tagged source.")
    stem = "snowman-" + tag[1:]
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / (stem + "-linux-x86_64")
        subprocess.run(["cmake", "--install", build, "--strip", "--prefix", stage], check=True)
        for name in ("nocode", "snowman"):
            exe = stage / "bin" / name
            info = output("readelf", "-W", "-d", exe)
            if "(RPATH)" in info or "(RUNPATH)" in info:
                sys.exit("Unexpected runtime search path in " + name)
        cli = stage / "bin/nocode"
        if output(cli, "--version") != "nocode " + tag:
            sys.exit("Reconfigure and rebuild the tagged source before packaging.")
        subprocess.run([sys.executable, ROOT / "tests/architectures.py", cli], check=True)
        for name in ("VERSION", "AUTHORS.md", "README.asciidoc", "dark.qss"):
            shutil.copyfile(ROOT / name, stage / name)
        shutil.copyfile(ROOT / "doc/release.md", stage / "README.md")
        for name in output("git", "ls-files", "doc").splitlines():
            path = stage / name
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, path)
        for name in ("LICENSE.TXT", "LICENSE_LLVM.TXT"):
            shutil.copyfile(ROOT / "src/3rd-party/capstone/capstone" / name, stage / "doc" / ("CAPSTONE_" + name))
        binary = destination / (stage.name + ".tar.gz")
        source = destination / (stem + "-source.tar.gz")
        timestamp = output("git", "log", "-1", "--format=%ct")
        compress(binary, "tar", "--sort=name", "--mtime=@" + timestamp, "--owner=0", "--group=0",
                 "--numeric-owner", "-C", tmp, "-cf", "-", stage.name)
        compress(source, "git", "archive", "--format=tar", "--prefix=" + stem + "/", "HEAD")
        with (destination / "SHA256SUMS").open("x", encoding="ascii") as sums:
            for path in (binary, source):
                print(hashlib.sha256(path.read_bytes()).hexdigest(), path.name, sep="  ", file=sums)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    package(args.build.resolve(), args.destination.resolve())

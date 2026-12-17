"""Start the real desktop executable, then compare GUI text and CLI output."""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile

from images import elf, run, thumb_elf


def startup(app, args, home):
    with subprocess.Popen([app, *args], cwd=home, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
        try:
            stdout, stderr = child.communicate(timeout=2)
        except subprocess.TimeoutExpired:
            child.terminate()
            try:
                stdout, stderr = child.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                child.kill()
                child.communicate()
                raise
            if child.returncode == -signal.SIGTERM:
                return
        raise RuntimeError(f"Unexpected GUI exit {child.returncode}: {stdout!r} {stderr!r}")


def check(nocode, app, harness, home):
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS"):
        os.environ.pop(key, None)
    os.environ.update(QT_QPA_PLATFORM="offscreen", HOME=str(home), XDG_CONFIG_HOME=str(home),
                      XDG_CACHE_HOME=str(home / "cache"), XDG_RUNTIME_DIR=str(home))
    startup(app, [], home)
    cases = {"x86-64": elf(bytes.fromhex("b8 2a 00 00 00 c3")), "thumb": thumb_elf()}
    if "aarch64" in run(nocode, "--help"):
        cases["aarch64"] = elf(bytes.fromhex("40 05 80 d2 c0 03 5f d6"), machine=183)
        cases["aarch64-float"] = elf(bytes.fromhex("00 28 21 1e c0 03 5f d6"), machine=183)
    for name, image in cases.items():
        path = home / (name + ".elf")
        path.write_bytes(image)
        text = run(nocode, path)
        result = "return s0 + s1;" if name == "aarch64-float" else "return 42;"
        assert result in text, text
        expected = home / (name + ".cpp")
        expected.write_text(text, encoding="utf-8")
        startup(app, [path], home)
        subprocess.run([harness, path, expected], check=True, timeout=20, cwd=home)
        print(name, "started and displayed the expected source")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        check(*(Path(arg).resolve() for arg in sys.argv[1:]), Path(temp))

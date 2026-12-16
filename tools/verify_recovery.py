"""Check the frozen Snowman refs and optionally compare the original ZIP and source clones.

This runs offline, never extracts a ZIP, and does not change the working tree or refs.
"""
import argparse
from collections import Counter
import csv
import hashlib
from pathlib import Path
import re
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
BASE = "6fed71ccb650ebd1db1141676e1af8166835819e"
SMARTDEC = "085240927c1b9882efe6841a41945bc9077378ca"
DIGEST = "bf09d8393b241bc581edefbd49d1bd51b777415ec3e96f370e3ccedaa81edea9"
TAG = "recovered-20221208171505"


def git(*args, repo=ROOT):
    return subprocess.check_output(["git", "--no-replace-objects", "-C", repo, *args])


def require(condition, message):
    if not condition:
        raise ValueError(message)


def refs(repo):
    result = {}
    for line in git("for-each-ref", "--format=%(objectname) %(refname)", repo=repo).decode().splitlines():
        oid, name = line.split()
        result[name] = oid
    return result


def check_authors(objects):
    def authors(*commits):
        return Counter(git("log", "--format=%an", *commits).decode().splitlines())

    snapshot = authors(BASE)
    complete = authors(*objects)
    document = (ROOT / "AUTHORS.md").read_text(encoding="utf-8")
    rows = re.findall(r"^\| ([^|]+) \| (\d+) \| (\d+) \|$", document, re.M)
    expected = {name: (snapshot[name], count) for name, count in complete.items()}
    actual = {name: (int(base), int(total)) for name, base, total in rows}
    require(len(rows) == len(expected) and actual == expected, "AUTHORS.md differs from the original commit records")
    print(f"Matched {len(complete)} historical author names and commit counts in AUTHORS.md.")


def check_history(remote, sources):
    available = refs(ROOT)
    require(available.get("refs/tags/" + TAG) == BASE, "missing or changed recovery tag")
    git("merge-base", "--is-ancestor", SMARTDEC, BASE)
    git("merge-base", "--is-ancestor", BASE, "HEAD")
    require(int(git("rev-list", "--count", BASE)) == 730, "incomplete ZIP ancestry")
    selected = {}
    with (ROOT / "doc/sources.tsv").open(encoding="utf-8", newline="") as stream:
        for item in csv.DictReader(stream, delimiter="\t"):
            owner = item["repository"].split("/")[0]
            key = item["source_ref"]
            kind, name = key.split("/", 1)
            full = "archive/" + owner + "/" + name
            local = "refs/" + kind + "/" + full
            if kind == "heads" and local not in available:
                local = "refs/remotes/" + remote + "/" + full
            oid = item["object"]
            require(available.get(local) == oid, "missing or changed " + local)
            if owner == "AmesianX" and kind == "tags":
                require(available.get("refs/tags/" + name) == oid, "missing or changed " + name)
            require(git("rev-parse", oid + "^{commit}").decode().strip() == item["commit"],
                    "incorrect target for " + full)
            selected.setdefault(owner, {})[key] = oid
    objects = [oid for group in selected.values() for oid in group.values()]
    require(len(objects) == 33, "incomplete manifest")
    require(int(git("rev-list", "--count", *objects)) == 975, "archive history mismatch")
    check_authors(objects)
    if sources:
        for owner, expected in selected.items():
            if owner == "PhoenixDigitalFX":
                continue  # Only this additional branch was fetched.
            actual = {}
            for ref, oid in refs(sources / owner).items():
                if ref.startswith("refs/remotes/origin/") and ref != "refs/remotes/origin/HEAD":
                    actual["heads/" + ref[len("refs/remotes/origin/"):]] = oid
                elif ref.startswith("refs/tags/"):
                    actual[ref[len("refs/"):]] = oid
            require(actual == expected, "source clone differs from the snapshot for " + owner)
        print("Matched all branches and tags of the eight source clones.")
    print("Verified 20 archive branches, 13 archive tags, 975 commits and the 730-commit base.")


def check_zip(path):
    require(hashlib.sha256(path.read_bytes()).hexdigest() == DIGEST, "unexpected ZIP SHA-256")
    tree = {}
    for row in git("ls-tree", "-r", "-z", BASE).split(b"\0"):
        if row:
            metadata, name = row.split(b"\t", 1)
            mode, kind, oid = metadata.decode().split()
            require(kind == "blob", "expected a file")
            tree["snowman-master/" + name.decode()] = (mode, oid)
    count = len(tree)
    with zipfile.ZipFile(path) as archive:
        require(archive.comment == BASE.encode(), "unexpected Git ZIP comment")
        for entry in archive.infolist():
            if entry.is_dir():
                continue
            data = archive.read(entry)
            oid = hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()
            mode = "100755" if entry.external_attr >> 16 & 0o111 else "100644"
            require(tree.pop(entry.filename, None) == (mode, oid), "file differs: " + entry.filename)
    require(not tree, "missing files in ZIP")
    print(f"Matched {count} paths, contents and executable bits at {BASE}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip", type=Path, help="original snowman-master-last-original.zip")
    parser.add_argument("--sources", type=Path, help="directory with the eight original clones named by owner")
    parser.add_argument("--remote", default="origin", help="remote for archive branches in a fresh clone")
    args = parser.parse_args()
    check_history(args.remote, args.sources)
    if args.zip:
        check_zip(args.zip)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        sys.exit(f"Recovery check failed: {error}")

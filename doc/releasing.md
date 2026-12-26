# Preparing and checking a Snowman release

This runbook covers the Linux x86-64 build of the recovered fork. The
desktop program and CLI use the system Qt 5 runtime. The eight architectures
refer to the **input** being decompiled. Building a native application for
another host requires its own toolchain and startup tests.

## 1. Check the candidate

Work from the repository root in a full Git checkout. Use Bash with
`set -eo pipefail` so logging through `tee` cannot hide a failure. Check
the requested version, release status and target repository. Use the
maintainer's configured Git identity on new recovery work.

```bash
git status --short --branch
git remote -v
git var GIT_AUTHOR_IDENT
git var GIT_COMMITTER_IDENT
git ls-remote --heads --tags origin
git fsck --full --no-dangling
python3 tools/verify_recovery.py
```

If the original recovery workspace is available, also run
`python3 tools/verify_recovery.py --zip ../snowman-master-last-original.zip --sources ../sources`.
The original ZIP matches 1,032 paths at `6fed71c`. Keep the 730 commits
through that point and all 975 historical commits intact. If a check fails,
inspect the exact missing or changed object before working on the release.

Develop on `recovered`. Update `VERSION`, [release notes](release.md),
README, changes and credits, including any links to a specific tag. Commit
the tested changes. On a clean and current `master`, merge the candidate
and confirm that both branches have identical source. The inherited
placeholder is already in the ancestry of `master`.

```bash
git switch master
git merge --no-ff recovered -m "Merge the recovery changes for $(git show recovered:VERSION)"
git diff --exit-code master recovered
git diff --check recovered-20221208171505..master
tag=$(cat VERSION)
git tag -a "$tag" -m "Snowman $tag"
git describe --exact-match --match 'v[0-9]*'
```

If already checking a tagged candidate, skip the merge and tag creation.
Use a fresh tag for a new public build. Record the tag object, peeled commit
and tree in the audit log. Do not move an existing public tag.

## 2. Build from the tagged checkout

Use the [build dependencies](build.asciidoc) plus Python 3.12, Git, GNU tar,
readelf, Qt's offscreen platform plugin, Clang and LLD. The tested host
uses GCC 13 and Qt 5.15.17. The Android comparison needs a host C++20
compiler and standard library with `<bit>`. Set `LLVM_BIN` to a directory containing
`clang`, `ld.lld`, `lld-link` and `ld64.lld` with ARM, AArch64 and x86 targets.
Set `CMAKE_PREFIX_PATH` and `BOOST_ROOT` if using private development headers.
Keep the work directory outside the tracked sources. Use a fresh directory
for each candidate. The prefix mapping removes private paths under the
workspace, including sibling header directories.

```bash
set -eo pipefail
tag=$(cat VERSION)
work=$(mktemp -d)
echo "Release checks in $work"
jobs=4
root=$(dirname "$PWD")
common=(-G Ninja -DNC_QT5=ON -DNC_ENABLE_ARM64=ON -DNC_ENABLE_MIPS=ON
        -DNC_TEST_HISTORY=ON -DNC_TEST_LLVM_DIR="${LLVM_BIN:?set LLVM_BIN}")
cmake -S src -B "$work/build" "${common[@]}" -DCMAKE_BUILD_TYPE=Release \
  -DNC_BUILD_GUI=ON -DCMAKE_C_FLAGS="-ffile-prefix-map=$root=." \
  -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$root=."
cmake --build "$work/build" --parallel "$jobs" 2>&1 | tee "$work/build.log"
ctest --test-dir "$work/build" -N
ctest --test-dir "$work/build" --output-on-failure | tee "$work/release.log"
"$work/build/nocode/nocode" --version
"$work/build/nocode/nocode" --help
```

Review compiler diagnostics. The full development configuration has 22
suites, including `historical`, `targets`, `architectures`, `arm64-corpus`,
`android-arm`, `android-imports`, `arm-calls`, `arm-jni`, `arm-numeric`,
`arm-random`, `arm-semantics`, `arm-structure`, `arm64-random` and `gui`.
`arm-random` needs a compiler with 32-bit libraries (`-m32`).
Check the listed names as well as the exit code of `ctest` itself.
A missing tool can silently omit an optional suite. Keep Python assertions
enabled. Use a separate Debug build for the instrumented CLI.

```bash
cmake -S src -B "$work/san" "${common[@]}" -DCMAKE_BUILD_TYPE=Debug \
  -DNC_BUILD_GUI=OFF -DENABLE_SANITIZER=ON
cmake --build "$work/san" --parallel "$jobs"
env -u LD_PRELOAD ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir "$work/san" --output-on-failure | tee "$work/san.log"
```

The instrumented CLI has 21 suites. The historical test checks 44
usable inputs and one expected rejection. The ARM comparison suites
recompile controlled examples with UBSan. Confirm all nine entries in
each of the [Android and JNI matrices](android-arm.md) and all eighteen
in the [numeric matrix](arm-numerics.md) pass. For ARM changes, run both
extended comparisons and replay any reported startup or decompilation
failures. Only the controlled, in-tree source fixtures are eligible for
recompilation. See [test details](tests.asciidoc).

```bash
python3 tests/arm_jni.py "$work/build/nocode/nocode" "$LLVM_BIN" "$(command -v c++)" \
  "$work/extended-jni" --extended --ubsan | tee "$work/extended-jni.log"
python3 tests/arm_numeric.py "$work/build/nocode/nocode" "$LLVM_BIN" "$(command -v c++)" \
  "$work/extended-numeric" --extended --ubsan | tee "$work/extended-numeric.log"
python3 tests/android_arm.py "$work/build/nocode/nocode" "$LLVM_BIN" "$(command -v c++)" \
  "$work/extended-android" --ubsan | tee "$work/extended-android.log"
python3 tests/semantics.py "$work/build/nocode/nocode" "$LLVM_BIN" "$(command -v c++)" \
  "$work/semantics" --ubsan --qemu=/usr/bin | tee "$work/semantics.log"
```

The last command also checks the stored results of `arm-semantics` with QEMU.
Leave out `--qemu` on a machine without `qemu-arm` and `qemu-aarch64`.

When using the Android NDK toolchain, add `--ndk` to the extended JNI
command. Check for eight reports of 28 slots in both symbol variants,
one for C and one for C++ in ARM, Thumb, AArch64 and branch-protected
AArch64. Record whether this optional header
check ran. See [JNI validation](android-arm.md#reproduce-the-comparisons).

## 3. Verify what users will download

```bash
python3 tools/package_linux.py "$work/build" "$work/dist"
python3 tools/verify_package.py "$work/build" "$work/dist" | tee "$work/package.log"
(cd "$work/dist" && sha256sum --check SHA256SUMS)
tar -xzf "$work/dist/snowman-${tag#v}-source.tar.gz" -C "$work"
cmake -S "$work/snowman-${tag#v}/src" -B "$work/export" -G Ninja \
  -DNC_QT5=ON -DCMAKE_BUILD_TYPE=Release -DNC_TEST_LLVM_DIR="$LLVM_BIN"
cmake --build "$work/export" --parallel "$jobs"
ctest --test-dir "$work/export" --output-on-failure | tee "$work/export.log"
"$work/export/nocode/nocode" --version
```

The source archive has no Git history, so omit only the historical suite
and expect 21 suites.
Check that the exported version matches the tag.
Use a separate distribution directory containing only the two archives
and `SHA256SUMS`. The verifier compares the source archive with Git,
checks the Linux archive against the expected file list, rejects links
and duplicate entries, checks installed executable paths and notices,
and substitutes the extracted programs into the integration tests. Each
of `8086`, `i386`, `x86-64`, `arm-le`, `arm-be`, `aarch64`, `mips-le` and
`mips-be` must produce `return 42;` on its matching sample.

The [GUI check](../tests/gui.py) opens the real application empty and
with x86-64, Thumb-2 and AArch64 integer and floating-point fixtures in an isolated offscreen profile. It
expects the event loop to stay alive until a controlled stop. A separate
[Qt harness](../tests/gui.cpp) waits for the correct displayed source
and closes the window normally. On a desktop, also start the extracted
`bin/snowman` with the native display plugin. Confirm an empty window,
open a generated fixture and close normally. Check stderr and the exit
status. Record any display or platform that could not be tested.

## 4. Publish and verify

Proceed only with the intended destination, audience and release status.
If a build, startup, test or checksum fails, resolve it and repeat the
affected checks before publishing. Do not replace a published asset with a
different build under the same tag.

```bash
refs=(refs/heads/master:refs/heads/master refs/heads/recovered:refs/heads/recovered
      "refs/tags/$tag:refs/tags/$tag")
git push --dry-run --atomic origin "${refs[@]}"
git push --atomic origin "${refs[@]}"
git clone "$(git remote get-url origin)" "$work/published"
git -C "$work/published" fetch --tags origin
git -C "$work/published" fsck --full --no-dangling
python3 "$work/published/tools/verify_recovery.py"
git -C "$work/published" rev-parse HEAD "$tag^{commit}" HEAD^{tree}
```

Compare remote branch and tag IDs with the local candidate. Confirm that
GitHub still lists the expected fork parent. Git over SSH and the GitHub
Releases API use separate authentication. If GitHub CLI is already
authenticated, the pre-release workflow is as follows.

```bash
gh release create "$tag" --verify-tag --draft --prerelease \
  --title "Snowman $tag" --notes-file doc/release.md \
  "$work/dist/snowman-${tag#v}-linux-x86_64.tar.gz" \
  "$work/dist/snowman-${tag#v}-source.tar.gz" "$work/dist/SHA256SUMS"
gh release view "$tag" --json isDraft,isPrerelease,tagName,assets
```

Confirm the two archive names, byte counts and SHA-256 digests on the
draft. Once the intended public pre-release is verified, use
`gh release edit "$tag" --draft=false --prerelease`. If GitHub CLI is
unavailable, the same operations are supported by the
[Releases API](https://docs.github.com/en/rest/releases/releases) and
[asset API](https://docs.github.com/en/rest/releases/assets). Use a
credential restricted to this repository with Contents read/write.
Use a local password prompt or credential manager. Keep secrets out of
command arguments, logs, Git, chat and release files. If an upload fails,
resume the same draft after checking its ID and existing digests.

Finally, check the public release without credentials. Redownload each
named asset into an empty directory, compare digests with local files,
run `sha256sum --check SHA256SUMS` and repeat `tools/verify_package.py`
against that directory. Save test logs, build versions, tag and commit
IDs, public URL and checksums outside the source tree. Report what was
actually verified, including any host or architecture limitations.

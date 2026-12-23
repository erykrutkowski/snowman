# Snowman v0.2.0-rc.3

RC3 improves Android JNI calls, ARM arithmetic and x86-64 C and C++
expressions. It also corrects cases where the number zero appeared
as a function name in code loaded at address zero.

## What changed since RC2

* **Android JNI.** Recognize 28 fixed-signature methods in supported
  ARM, Thumb and AArch64 wrappers. Snowman uses the incoming environment,
  table and receiver to recover the method, slot and arguments. Supported
  branch-protected AArch64 entries retain their protection instructions.
  See [JNI examples and limits](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.3/doc/android-arm.md#jnienv-table-calls).
* **ARM and Thumb.** Carry chains distinguish reading the carry flag from
  updating it. Extend-and-add operations preserve the full accumulator
  and rotate before extracting the narrow operand.
* **AArch64.** Recover carry and borrow chains, redundant sign-bit counts,
  directed rounding, saturating conversions and selected scalar integer
  operations in D registers. The [numeric guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.3/doc/arm-numerics.md)
  explains the supported cases.
* **x86-64.** Recover scalar SSE arithmetic and conversions, both halves
  of one-operand integer products, and byte swaps. Improve carry, borrow,
  overflow and narrow-width comparisons. Keep string operations distinct
  from scalar transfers with the same mnemonic.
* **Validation.** New tests compare recompiled expressions with native
  x86-64 instructions and independent ARM references. They cover overlapping
  registers, both carry inputs, floating-point boundaries and JNI calls
  generated against the Android NDK headers.

## Download and run

The prebuilt programs run on **Linux x86-64**. Both the Qt desktop application
and the command-line program support eight input targets. They include
8086, i386, x86-64, ARM32 in both byte orders, little-endian AArch64 and
MIPS32 in both byte orders. AArch64 and MIPS32 support is experimental.

Download both named archives and `SHA256SUMS` from the
[release page](https://github.com/erykrutkowski/snowman/releases/tag/v0.2.0-rc.3).
Run these commands from the download directory.

```sh
sha256sum --check SHA256SUMS
tar -xzf snowman-0.2.0-rc.3-linux-x86_64.tar.gz
cd snowman-0.2.0-rc.3-linux-x86_64
bin/nocode --version
bin/nocode --help
bin/snowman
```

The build uses the system Qt 5 runtime, libstdc++ and glibc. The desktop
application also needs Qt Widgets, Qt GUI and a Qt platform plugin. The
test system was KDE neon based on Ubuntu 24.04 with Qt 5.15.17. Other
environments can build from `snowman-0.2.0-rc.3-source.tar.gz` using
the [build guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.3/doc/build.asciidoc).

## Known limitations

The output is pseudocode. Unsupported instructions can appear as inline
assembly. Packed SIMD, floating-point exception state, pointer authentication
and complex calling conventions remain incomplete. Dynamic JNI registration
and some optimized signatures require additional evidence. Control flow
and temporary names can vary between runs on large functions. This release
does not include the IDA or x64dbg plugins.

## Credits and source

This fork continues the work of Yegor Derevenets, the SmartDec team and the
[original contributors](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.3/AUTHORS.md).
The [engineering notes](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.3/doc/engineering.md)
trace the changes and their sources. See the
[complete comparison with RC2](https://github.com/erykrutkowski/snowman/compare/v0.2.0-rc.2...v0.2.0-rc.3).

The source and binary archives include the project notices in
`doc/licenses.asciidoc`. Snowman as a whole is licensed under GPL version 3
or later. The source archive corresponds to the same tag as the binaries.

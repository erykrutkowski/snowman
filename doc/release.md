# Snowman v0.2.0-rc.2

The second release candidate improves decompilation of Android and Linux
ARM binaries. It fixes a crash on compact Thumb instructions and recovers
more arguments and floating-point expressions in native libraries.

## What changed since RC1

* **ARM and Thumb-2.** Snowman follows code and data markers, keeps IT
  conditions and handles more register offsets, paired loads and stores.
  It recognizes some literal pools in stripped ARM32 exports.
* **AArch64.** Conditional comparisons preserve both possible flag
  results. Indexed memory accesses, division, widening multiplication
  and thread-register reads retain more of their original meaning.
* **Android JNI.** For named exports, Snowman checks overloaded parameter
  descriptors against the registers the function reads. This can restore
  unused argument positions and the order of mixed integer and floating-point
  arguments. See the [JNI example](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.2/doc/android-arm.md#named-jni-methods).
* **Scalar arithmetic.** ARM32 and AArch64 now recover more floating-point
  arithmetic, conversions, comparisons, bit transfers and bit-counting
  operations. The [numeric guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.2/doc/arm-numerics.md)
  explains the supported calling conventions and tests.
* **Generated C++.** Comparisons used with bitwise operators have explicit
  parentheses. Additional regression tests check decompiled expressions
  against known C and C++ examples.

## Download and run

The prebuilt programs run on **Linux x86-64**. Both the Qt desktop application
and the command-line program support eight input targets. They include
8086, i386, x86-64, ARM32 in both byte orders, little-endian AArch64 and
MIPS32 in both byte orders. AArch64 and MIPS32 support is experimental.

Download both named archives and `SHA256SUMS` from the
[release page](https://github.com/erykrutkowski/snowman/releases/tag/v0.2.0-rc.2).
Run these commands from the download directory.

```sh
sha256sum --check SHA256SUMS
tar -xzf snowman-0.2.0-rc.2-linux-x86_64.tar.gz
cd snowman-0.2.0-rc.2-linux-x86_64
bin/nocode --version
bin/nocode --help
bin/snowman
```

The build uses the system Qt 5 runtime, libstdc++ and glibc. The desktop
application also needs Qt Widgets, Qt GUI and a Qt platform plugin. The
test system was KDE neon based on Ubuntu 24.04 with Qt 5.15.17. Other
environments can build from `snowman-0.2.0-rc.2-source.tar.gz` using
the [build guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.2/doc/build.asciidoc).

## Known limitations

The output is pseudocode. Unsupported instructions can appear as inline
assembly. Packed SIMD, floating-point exception state, pointer authentication
and complex calling conventions remain incomplete. Dynamic JNI registration
and some optimized signatures require additional evidence. Control flow
and temporary names can vary between runs on large functions. This release
does not include the IDA or x64dbg plugins.

## Credits and source

This fork continues the work of Yegor Derevenets, the SmartDec team and the
[original contributors](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.2/AUTHORS.md).
The [engineering notes](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.2/doc/engineering.md)
trace the changes and their sources. See the
[complete comparison with RC1](https://github.com/erykrutkowski/snowman/compare/v0.2.0-rc.1...v0.2.0-rc.2).

The source and binary archives include the project notices in
`doc/licenses.asciidoc`. Snowman as a whole is licensed under GPL version 3
or later. The source archive corresponds to the same tag as the binaries.

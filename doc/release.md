# Snowman v0.2.0-rc.1

This is the first public release candidate of the
[recovered fork](https://github.com/erykrutkowski/snowman). It continues the
work of Yegor Derevenets, the SmartDec team and the
[original contributors](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.1/AUTHORS.md).

## Download and run

The prebuilt programs run on **Linux x86-64**. Both the Qt desktop application
and the command-line program support eight input targets. They include
8086, i386, x86-64, ARM32 in both byte orders, little-endian AArch64 and
MIPS32 in both byte orders. AArch64 and MIPS32 support is experimental.

Download both named archives and `SHA256SUMS` from the
[release page](https://github.com/erykrutkowski/snowman/releases/tag/v0.2.0-rc.1).
Run these commands from the download directory.

```sh
sha256sum --check SHA256SUMS
tar -xzf snowman-0.2.0-rc.1-linux-x86_64.tar.gz
cd snowman-0.2.0-rc.1-linux-x86_64
bin/nocode --version
bin/nocode --help
bin/snowman
```

The build uses the system Qt 5 runtime, libstdc++ and glibc. The desktop
application also needs Qt Widgets, Qt GUI and a Qt platform plugin. The
test system was KDE neon based on Ubuntu 24.04 with Qt 5.15.17. Other
environments can build from `snowman-0.2.0-rc.1-source.tar.gz` using
the [build guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.1/doc/build.asciidoc).

## What changed

* The new `--raw=ARCH` mode decompiles one flat code file. Add `--base=1000`
  to set a hexadecimal load address. Check `--help` for the target names.
* AArch64 now reconstructs integer conditional selects, signed and unsigned
  comparisons, variable shifts, rotations, bit-field moves and arithmetic
  on extended registers. Common optimized minimum and maximum functions
  now show a comparison and a return value.
* The C++ generator uses unsigned left shifts and removes repeated masks.
  Release builds run the same C++ unit checks as Debug builds.
* The recovery also includes MIPS delay slots, x86 register analysis,
  C++ name demangling, source ranges and improvements to ELF and PE parsing.
  See the [engineering notes](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.1/doc/engineering.md)
  for attribution and test coverage.

The output is pseudocode. Unsupported instructions can appear as inline
assembly. ARM64 floating-point and vector operations, pointer authentication
and complex calling conventions remain incomplete. Foreign-format tests
run on Linux and do not establish native platform support. This release
does not include the IDA or x64dbg plugins.

The source and binary archives include the project notices in
`doc/licenses.asciidoc`. Snowman as a whole is licensed under GPL version 3
or later. The source archive corresponds to the same tag as the binaries.

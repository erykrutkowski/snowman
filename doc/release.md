# Snowman v0.2.0-rc.4

RC4 is about Android libraries for `arm64-v8a` and `armeabi-v7a`. It
corrects several cases where RC3 printed plausible but wrong code, and
follows JNI calls through the whole library.

## Wrong results that are now correct

* **Remainders and 64-bit results on ARM32.** RC3 printed `return r1;`
  for `a % b`, and dropped the upper half of `long long` results. Values
  in R0:R1, in R0 to R3 and in X0:X1 are now recovered.
* **Negative constants.** Comparisons such as `x < -200` used unsigned
  literals, which changes the result in C++.
* **Variables passed by address.** A call that receives `&x` can now change
  `x`. RC3 kept using the value from before the call.
* **Unknown instructions.** An instruction that stays as assembly gives its
  destination an unknown value. RC3 kept the previous one.
* **Decimal commas.** In a Polish or German locale, `0.5` was printed as `0,5`.
* **Outlined code.** At `-Oz`, Clang moves parts of functions to
  `OUTLINED_FUNCTION_n`. They are put back where they came from, since they
  use the registers and the stack frame of their callers.

## Android and ARM

* **JNI.** RC3 recognized 28 functions, and only in the first call of an
  exported method. RC4 knows all 229 functions of `JNIEnv` and the five of
  `JavaVM`. It follows both pointers through variables, parameters, return
  values, `JNI_OnLoad` and `GetEnv`. Methods passed to `RegisterNatives`
  get their Java name and parameters. A method ID shows the name and
  descriptor of the Java method it stands for.
* **Imports.** Calls through the PLT show the name of the imported function.
  Packed and RELR relocations are read.
* **Control flow.** Jump tables of ARM, Thumb and AArch64 become `switch`
  statements. A jump to another function is a call. Paths end after calls
  that never return.
* **Stripped ARM32 files.** The instruction set of functions without
  symbols follows from the branches between them. In eight mixed and
  Thumb test libraries, RC3 decoded 19 to 37 percent of the instructions
  as intended. RC4 decodes at least 99.3 percent.
* **Instructions.** ARM32 gains shifter carries, saturation, halfword
  products, block transfers, exclusive accesses and NEON copies. AArch64
  gains vector copies, atomics, barriers and authenticated branches.
* **Parameters.** Unused, conditional and variadic parameters are kept.

The [ARM source study](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.4/doc/arm-source-study.md#rc4-whole-libraries)
shows examples, measurements and the projects whose methods were compared.

## All targets

The same input gives the same output in every run. RC3 varied on three of
81 test files. Large libraries need less time and memory. A 9 MB AArch64
`libc++_shared.so` took 129 seconds and 4.1 GB in RC3, and now takes
19 seconds and 1.1 GB on the same computer.

## Download and run

The prebuilt programs run on **Linux x86-64**. Both the Qt desktop application
and the command-line program support eight input targets. They include
8086, i386, x86-64, ARM32 in both byte orders, little-endian AArch64 and
MIPS32 in both byte orders. AArch64 and MIPS32 support is experimental.

Download both named archives and `SHA256SUMS` from the
[release page](https://github.com/erykrutkowski/snowman/releases/tag/v0.2.0-rc.4).
Run these commands from the download directory.

```sh
sha256sum --check SHA256SUMS
tar -xzf snowman-0.2.0-rc.4-linux-x86_64.tar.gz
cd snowman-0.2.0-rc.4-linux-x86_64
bin/nocode --version
bin/nocode --help
bin/snowman
```

The build uses the system Qt 5 runtime, libstdc++ and glibc. The desktop
application also needs Qt Widgets, Qt GUI and a Qt platform plugin. The
test system was KDE neon based on Ubuntu 24.04 with Qt 5.15.17. Other
environments can build from `snowman-0.2.0-rc.4-source.tar.gz` using
the [build guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.4/doc/build.asciidoc).

## Known limitations

The output is pseudocode. It often needs changes before a compiler accepts
it. Unsupported instructions appear as inline assembly. NEON arithmetic on
several lanes, SVE, floating-point exception state and C++ exception handling
are not modeled. The memory order of atomic accesses is not shown. JNI calls
stay unnamed if the origin of the pointer is unknown, for example after a
load from a C++ object. This release does not include the IDA or x64dbg plugins.

## Credits and source

This fork continues the work of Yegor Derevenets, the SmartDec team and the
[original contributors](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.4/AUTHORS.md).
The [engineering notes](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.4/doc/engineering.md)
trace the changes and their sources. See the
[complete comparison with RC3](https://github.com/erykrutkowski/snowman/compare/v0.2.0-rc.3...v0.2.0-rc.4).

The source and binary archives include the project notices in
`doc/licenses.asciidoc`. Snowman as a whole is licensed under GPL version 3
or later. The source archive corresponds to the same tag as the binaries.

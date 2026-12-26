# Snowman v0.2.0-rc.5

RC5 is about ARM. It corrects results that RC4 printed wrongly, understands
nearly all instructions in compiled `arm64-v8a` code, and reads more like
source code: more loops and switches, fewer `goto` statements.

## How it compares with RC4

RC5 has a new kind of test. It generates C programs with loops, switches,
calls and arrays, compiles them for Android, decompiles them and runs the
result against the original.

| | RC4 | RC5 |
|---|---:|---:|
| 1,080 random programs for AArch64, ARM and Thumb with the right results | 142 | 1,078 |
| `goto` statements, OpenMP runtime of NDK 30, AArch64 | 9,750 | 6,681 |
| Instructions left as assembly in this file | 5,605 | 271 |
| `goto` statements, the same library for ARM32 | 10,578 | 4,205 |

Of the RC4 failures that were examined, two thirds contain a switch it did not
understand. In the two programs that RC5 misses, a copy of the return address
stays in the output, which the test cannot compile. The programs do not use NEON on
ARM32. Of the 271 instructions left as assembly, 266 are memory barriers.

## Wrong results that are now correct

* **Addresses on ARM32.** `ldrh r0, [r1, r2]` was printed as a load from
  `r1 - r2`. This affected all 16-bit, signed 8-bit and double-word transfers
  with an offset in a register, and those that change the address afterwards.
* **Lists of local variables.** A loop lost the assignment
  `item = item->next`.
* **Arrays on the stack.** On ARM32, stores to elements with a computed
  address were missing. Arrays that a function initializes in two steps are
  now one variable.
* **Switches.** Branches of unresolved jump tables were missing from their
  function. On ARM32 this also affected builds without optimizations.

## ARM64

* **Vectors.** NEON instructions have C++ semantics. Copies and bitwise
  operations are plain expressions, and arithmetic uses the names of the
  [Arm C Language Extensions](https://github.com/ARM-software/acle), for
  example `vadd_u8(a, b)`. 1,298 functions agree with QEMU.
* **Calls.** Prototypes of common C library functions, constant format
  strings and the use of registers give the number and type of arguments
  and results. Structures and buffers passed by address are recognized.
* **Unwinding tables.** They mark the start and end of functions in stripped
  files, and exception handlers appear in the function they belong to.
* **Outlined code.** Code that LLVM shares between functions at `-Oz` can now
  contain branches, and needs no symbol names.

## ARM32

* More jump tables become `switch` statements, for example those with more
  than 256 entries, those whose index is stored on the stack, and those
  without a check because every value has a branch.
* A jump through a pointer to a function is a call, not a `goto`.
* Code after a call that never returns no longer appears as a separate
  function.

## All targets

Conditions with a known result and jumps to jumps are gone, and `else if`
is printed as such. Loops and conditions that share code need fewer jumps.

The output can use `std::rotr`, `std::bit_cast` and similar functions from the
`<bit>` header. A compiler needs C++20 for them.

## Download and run

The prebuilt programs run on **Linux x86-64**. Both the Qt desktop application
and the command-line program support eight input targets. They include
8086, i386, x86-64, ARM32 in both byte orders, little-endian AArch64 and
MIPS32 in both byte orders. AArch64 and MIPS32 support is experimental.

Download both named archives and `SHA256SUMS` from the
[release page](https://github.com/erykrutkowski/snowman/releases/tag/v0.2.0-rc.5).
Run these commands from the download directory.

```sh
sha256sum --check SHA256SUMS
tar -xzf snowman-0.2.0-rc.5-linux-x86_64.tar.gz
cd snowman-0.2.0-rc.5-linux-x86_64
bin/nocode --version
bin/nocode --help
bin/snowman
```

The build uses the system Qt 5 runtime, libstdc++ and glibc. The desktop
application also needs Qt Widgets, Qt GUI and a Qt platform plugin. The
test system was KDE neon based on Ubuntu 24.04 with Qt 5.15.17. Other
environments can build from `snowman-0.2.0-rc.5-source.tar.gz` using
the [build guide](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.5/doc/build.asciidoc).

## Known limitations

The output is pseudocode. It often needs changes before a compiler accepts
it. Unsupported instructions appear as inline assembly. On ARM32 this includes
NEON arithmetic on several lanes. SVE, floating-point exception state and
`try` blocks are not modeled, and vector results stay in pairs of integers.
The memory order of atomic accesses is not shown. JNI calls stay unnamed if
the origin of the pointer is unknown, for example after a load from a C++
object. A jump table whose size no instruction checks can remain as a `goto`.
Some libraries need about 20 percent more time than with RC4, since more of
their code is analyzed. This release does not include the IDA or x64dbg plugins.

## Credits and source

This fork continues the work of Yegor Derevenets, the SmartDec team and the
[original contributors](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.5/AUTHORS.md).
The [engineering notes](https://github.com/erykrutkowski/snowman/blob/v0.2.0-rc.5/doc/engineering.md)
trace the changes and their sources. See the
[complete comparison with RC4](https://github.com/erykrutkowski/snowman/compare/v0.2.0-rc.4...v0.2.0-rc.5).

The source and binary archives include the project notices in
`doc/licenses.asciidoc`. Snowman as a whole is licensed under GPL version 3
or later. The source archive corresponds to the same tag as the binaries.

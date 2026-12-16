# Decompiling Android ARM libraries

Use the desktop or command-line build on the host. Open the extracted ELF
shared object from the APK's `lib/armeabi-v7a/` or `lib/arm64-v8a/` directory.
The [NDK ABI guide](https://developer.android.com/ndk/guides/abis) describes
these two layouts. Android's NDK build systems normally select Thumb-2 for
ARMv7. A single ARM32 library can contain both ARM and Thumb code.

## What the analyzer recovers

| Input | Evidence used | Example |
|---|---|---|
| ARM32 ELF | Local `$a`, `$t` and `$d` mapping symbols, including suffixed names | Switch between A32 and T32 and skip a marked literal pool. |
| Stripped ARM32 ELF | Remaining function symbols, including dynamic exports, and the entry point | Use bit zero as a Thumb hint and display the aligned instruction address. |
| Stripped A32 exports | Function size, straight-line code, PC-relative loads and a return | Skip a fully referenced trailing pool of literal words. |
| Thumb-2 | Instruction width and the preceding IT block | Keep predicated assignments conditional and allow a wide instruction at address 2 modulo 4. |
| AArch64 ELF | `$x` and `$d` transitions and the A64 instruction fields | Distinguish integer literal loads from the bytes they read. |
| Named ARM JNI function | A defined `Java_…_…` function in executable code and a read of the first explicit integer argument | Keep the two preceding register positions when the optimizer removed their uses. |

Explicit mappings take precedence over a hint at the same address. When
working with raw Thumb bytes use `--raw=thumb-le --base=1000` with the
actual even start address. For a selected range, include the IT instruction
and its body together. Starting in the middle discards the prior predicate.

The [ARM analyzer](../src/nc/arch/arm/ArmInstructionAnalyzer.cpp) models
compact operations such as `adds r0, #7` as a read and write of the same
register. Assuming three operands here caused an assertion failure during
development. [The sectionless Thumb fixture](../tests/images.py) exercises
that case in both CLI and GUI tests. The analyzer also handles the Thumb
PC bias, aligned literal reads, register shifts, compare-and-branch, bit
extraction and sign extension. For `ldr r0, [r0, r1, lsl #2]`, the scale
applies to the index. On the example with a four-byte element the resulting
expression is `r0[r1]`.

The [A64 analyzer](../src/nc/arch/arm64/Arm64InstructionAnalyzer.cpp)
preserves the comparison and fallback flags for CCMP and CCMN. For example,
Clang 21 lowered `x < 10 && y > 5` to a conditional compare in the optimized
sample. The earlier output lost the second input. The new comparison checks
both inputs, including boundary values. Other additions include widening
products, signed and unsigned division with explicit zero and overflow
handling, and indexed loads and stores that extend a 32-bit index before
scaling it. See [A64 coverage](arm64.md).

Both backends can emit `std::countl_zero` from C++20's `<bit>`, including
the zero-input case. The simplifier recognizes the equality idiom using
the leading-zero count of a difference shifted by five or six bits.
They also recognize bit reversal followed by a leading-zero count as
a trailing-zero count when the operations compose directly. See the
[scalar ARM guide](arm-numerics.md) for floating-point arguments,
conversions, comparisons and additional integer operations.

## Reproduce the comparisons

Use a native Unix build with Python 3.8 or later and a GNU or Clang C++20
host toolchain for the comparison program. Set `LLVM_BIN` to the directory
containing Clang and LLD with the ARM and AArch64 targets. The
[NDK compiler layout](https://developer.android.com/ndk/guides/other_build_systems)
works. The compiler builds freestanding test inputs without Android headers,
libraries, a connected device or an emulator.

```sh
cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNC_QT5=ON \
  -DNC_ENABLE_ARM64=ON -DNC_ENABLE_MIPS=ON -DNC_TEST_LLVM_DIR="${LLVM_BIN:?set LLVM_BIN}"
cmake --build build --parallel 4
ctest --test-dir build -R '^(android-arm|arm-numeric)$' -V
samples=build/tests/android-arm
build/nocode/nocode --print-instructions "$samples/mixed/normal.so"
build/nocode/nocode "$samples/thumb/O2/stripped.so"
build/nocode/nocode "$samples/aarch64/O2/normal.so"
build/nocode/nocode --print-symbols --demangle "$samples/arm/symbols/stripped.so"
```

The [driver](../tests/android_arm.py) compiles the same
[C source](../tests/fixtures/android_arm.c) at `-O0`, `-O2` and `-Os`.
Each combination produces a normal and a stripped shared object.

| Directory | Target and mode | Functions |
|---|---|---:|
| `arm` | `armv7a-linux-androideabi24 -marm` | 16 |
| `thumb` | `armv7a-linux-androideabi24 -mthumb` | 16 |
| `aarch64` | `aarch64-linux-android24` | 31 |

The [host harness](../tests/fixtures/compare_android.cpp) places the
source and unedited generated pseudocode in separate namespaces. It supplies
standard headers and boolean aliases for one-bit types. For each combination
it compares 729 boundary pairs and 4,096 deterministic pairs per arithmetic
test. Separate checks cover constants and memory, including negative signed
indices. The harness avoids undefined C division and checks the corresponding
A64 results directly. Identical stripped output reuses the same comparison.
Only the trusted host test is executed. Never load or execute the input
libraries, or compile arbitrary decompiler output as part of this test.

The [mixed ARM fixture](../tests/fixtures/arm_mixed.S) also checks range
boundaries and an embedded word. An [A64 fixture](../tests/fixtures/arm64_literals.S)
tests a negative literal. A [C++ example](../tests/fixtures/android_symbols.cpp)
checks demangling and register placement for JNI-style exports before and
after stripping. These checks cover symbol and signature recovery only.

## Limits

* Stripping can remove every indication of a local mode change or data pool.
  In the ARM32 `-O0` sample, the word `0x1234abcd` following a return
  previously appeared as another function. The test now compares the entire
  stripped listing and output without providing reference boundaries.
  The fallback only recognizes a limited A32 pattern. For other cases
  with reliable boundaries, pass each as `--range=START:END` in hexadecimal,
  with an exclusive end. Preserve the matching unstripped build if available.
* The [JNI calling convention](https://docs.oracle.com/en/java/javase/26/docs/specs/jni/design.html)
  supplies an environment and receiver or class for ordinary native methods.
  The name-based hint is heuristic. Dynamic registration, Java types,
  overloaded descriptors and [CriticalNative](https://developer.android.com/ndk/guides/jni-tips)
  signatures require additional evidence. Register names and inferred
  integer types can remain in the output.
* Floating-point, NEON, atomics, complex ABI rules and indirect control flow
  remain incomplete. Inspect inline assembly and unknown words in context.
  The suite measures selected functions. It cannot certify arbitrary apps,
  or reconstruct their original source, types and names.

## Sources and credit

The changes extend Yegor Derevenets's ARM backend and the recovery's
[A64 implementation](arm64.md) using the existing Capstone decoder. The
[engineering log](engineering.md) identifies the commits. The following
work informed the design and tests. The implementation and fixtures were
written here independently.

* Arm's [ELF32](https://github.com/ARM-software/abi-aa/blob/main/aaelf32/aaelf32.rst)
  and [ELF64](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst)
  specifications define mapping symbols. [AAPCS32](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
  and [AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst)
  describe the register argument conventions.
* Muhui Jiang, Yajin Zhou, Xiapu Luo, Ruoyu Wang, Yang Liu and Kui Ren,
  [An Empirical Study on ARM Disassembly Tools](https://doi.org/10.1145/3395363.3397377)
  (ISSTA 2020), motivated separate tests for mode switches and inline data.
* [LLVM's mixed-mode disassembly review](https://reviews.llvm.org/D60927),
  [Ghidra's ARM context](https://github.com/NationalSecurityAgency/ghidra/blob/master/Ghidra/Processors/ARM/data/languages/ARM.sinc)
  and [angr's Thumb address convention](https://docs.angr.io/en/v9.2.209/faq.html)
  illustrate different ways to carry an instruction mode through analysis.
  Snowman stores transitions on the section and predicates on each instruction.
* Ryan Berger and coauthors, [Translation Validation for LLVM's AArch64 Backend](https://web.ist.utl.pt/nuno.lopes/pubs.php?id=armtv-oopsla25)
  (OOPSLA 2025), stress checking semantics across representations. ARM-TV
  performs formal validation. Snowman's comparisons use finite samples.

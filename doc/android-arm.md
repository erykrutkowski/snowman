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
| Stripped ARM32 ELF | Remaining function symbols, relocated pointers, the entry point, and direct branches between functions | Bit zero of an address marks Thumb code. B and BL keep the instruction set, and BLX changes it. |
| Imports | PLT stubs with their relocations, including packed and RELR tables | Call `__android_log_print` by its name instead of a stub. |
| Jump tables | A bounds check of the index, a part of it or a copy, followed by TBB, TBH, a load of PC, or a scaled A64 offset | Print a `switch` with all cases, and do not decode the table as code. |
| Indirect tail calls | A jump through a register after LR and SP were restored | Print `return callback(x);` instead of a `goto` to an unknown address. |
| Stripped A32 exports | Function size, straight-line code, PC-relative loads and a return | Skip a fully referenced trailing pool of literal words. |
| Thumb-2 | Instruction width and the preceding IT block | Keep predicated assignments conditional and allow a wide instruction at address 2 modulo 4. |
| AArch64 ELF | `$x` and `$d` transitions and the A64 instruction fields | Distinguish integer literal loads from the bytes they read. |
| Named ARM JNI function | A defined `Java_…_…` function in executable code, argument reads and an optional overload suffix | Keep skipped register positions and recover mixed argument order where the evidence agrees. |
| JNI call | The origin of the interface pointer: an exported method, `JNI_OnLoad`, `GetEnv`, or a caller that passes one | Recover the name, slot and arguments of any function of `JNIEnv` or `JavaVM`. |
| Registered native method | An array of `JNINativeMethod` in relocated data | Name a static function `openFile` and give it the parameters of `(Ljava/lang/String;)I`. |
| Outlined code at `-Oz` | The name `OUTLINED_FUNCTION_n`, or A64 code that uses registers and the frame of its caller | Put the instructions back into each caller. |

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
expression is `r0[r1]`. The analyzer also handles subtracted register
offsets, aligned [Thumb ADR](https://support.arm.com/documentation/ddi0419/c/Application-Level-Architecture/Thumb-Instruction-Details/Alphabetical-list-of-ARMv6-M-Thumb-instructions/ADR?lang=en)
addresses and the starting address of a descending multiple store. For
paired loads and [stores](https://mikhailarkhipov.github.io/ARM-doc/A32/strd_i.html)
it uses both encoded registers and preserves the original address when
a load overwrites an input to the address calculation.

For ADC and SBC, Snowman reads the old carry before writing a result
or updating flags. RSC reverses the order of subtraction in A32. The
encoded S bit distinguishes a carry read from a flag update. Compact
Thumb uses its position in an IT block. Shifted operands and writes to
the PC remain explicit assembly in these cases.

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

Reads of TPIDRURO on ARM32 and TPIDR_EL0 on AArch64 use
[Arm ACLE special-register intrinsics](https://arm-software.github.io/acle/main/acle.html#special-register-intrinsics).
The expression identifies the register. Interpreting a field at a particular
offset from the thread pointer still requires platform and runtime information.

## Named JNI methods

These hints apply to little-endian ARM32 and AArch64.

The [JNI naming rules](https://docs.oracle.com/en/java/javase/24/docs/specs/jni/design.html)
encode the parameter part of a [JVM method descriptor](https://docs.oracle.com/en/java/javase/24/docs/specs/jvms/se24/html/jvms-4.html#jvms-4.3.3)
in a long native name. The return type is absent. The
[signature analyzer](../src/nc/core/ir/calling/ArmJni.cpp) decodes escapes,
checks object paths, arrays and primitive kinds, and compares the proposed
layout with reads in the function. Conflicting aliases and malformed names
cannot justify adding parameters.

For example, the [test method](../tests/fixtures/arm_jni.c)
`Java_sample_Counter_add__FI` takes a float followed by an integer.
On AArch64 the generated declaration includes the following information.

```cpp
/* JNI parameter descriptor (FI) */
float Java_sample_Counter_add__FI(int64_t x0, int64_t x1, float s0, int32_t w2) {
    return s0 + w2;
}
```

In an ordinary JNI method the environment and receiver or class precede
the explicit parameters. The two unused positions survive here because
the method reads W2. S0 belongs to a separate register group. Android
ARM32 uses the base calling convention, so these explicit arguments use
R2 and R3. A wide ARM32 pair needs evidence of a wide transfer. Stack
arguments need corresponding reads, and some alignments remain unsupported.

With only floating-point reads on AArch64, the implicit pointers can be
indistinguishable from their absence in an
[`@CriticalNative` method](https://developer.android.com/ndk/guides/jni-tips).
Snowman can keep the shared floating-point positions without adding those
pointers. A descriptor comment records the name evidence even when the
layout is ambiguous. Short names have no descriptor and provide weaker
evidence. The result estimates the native signature. Recovering a full
Java declaration requires additional information.

## JNIEnv table calls

Every function of the Java Native Interface is called through a table. The
displacement alone says nothing, since C++ objects have tables too. Snowman
starts from functions that get a `JNIEnv` or `JavaVM` pointer by definition,
which are the exported `Java_` methods, `JNI_OnLoad`, `JNI_OnUnload` and
registered native methods. It then follows the pointer through

* copies, spills and the stack frame,
* global variables, such as a saved `JavaVM` pointer,
* parameters, if all callers pass such a pointer, and return values,
* `GetEnv`, `AttachCurrentThread` and `GetJavaVM`, which yield another one.

The [table](../src/nc/core/ir/calling/JniCalls.cpp) contains the 229 functions
of `JNIEnv` and the five of `JavaVM`. Their names, order and kinds of
parameters were compared with `jni.h` of Android NDK 30.

```cpp
/* JNIEnv[171] GetArrayLength */ (*r0)->f2ac(r0, r2)
/* JNIEnv[171] GetArrayLength */ (*x0)->f558(x0, x2)
```

A call of a Java method has a variable number of arguments. If the method ID
comes from `GetMethodID` or `GetStaticMethodID` with constant strings, the
descriptor determines them. The [example](../tests/fixtures/arm_jni_flow.c)
keeps both the environment and the method ID in global variables. A stripped
Thumb library built with `-Oz` gives

```cpp
/* JNIEnv[141] CallStaticVoidMethod onEvent(IJF)V */ r6_9(r0_6, r1_7, r2_8, r0, v10, static_cast<double>(a5))
```

RC3 printed `r6_7(r0_2, r1_5, r2_6, r0)` for the same call. It lost the `long`
and the `float`, and the function had one parameter instead of three.

`RegisterNatives` connects Java methods with static functions. Snowman finds
arrays of `JNINativeMethod` in the relocated data, checks the names and
descriptors, and uses them for the functions.

```cpp
/* Registered as native method openFile(Ljava/lang/String;)I */
int32_t openFile(struct s5 **r0, int32_t r1, int32_t r2) {
```

The annotation is a hint. A function that has a misleading name and imitates
JNI code can still match. Calls stay unnamed if the pointer comes from an
unknown function, or from a field of an object. At the entry of an AArch64
function, [BTI](https://www.scs.stanford.edu/~zyedidia/arm64/bti.html) and
[PACIASP](https://www.scs.stanford.edu/~zyedidia/arm64/pacia.html) appear only
in the instruction listing. Authentication and possible traps are not simulated.
See the [source comparison](arm-source-study.md) for design and credit.

## Reproduce the comparisons

Use a native Unix build with Python 3.8 or later and a GNU or Clang C++20
host toolchain for the comparison program. Set `LLVM_BIN` to the directory
containing Clang and LLD with the ARM and AArch64 targets. The
[NDK compiler layout](https://developer.android.com/ndk/guides/other_build_systems)
works. The default tests build freestanding inputs without Android headers,
libraries, a connected device or an emulator.

```sh
cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNC_QT5=ON \
  -DNC_ENABLE_ARM64=ON -DNC_ENABLE_MIPS=ON -DNC_TEST_LLVM_DIR="${LLVM_BIN:?set LLVM_BIN}"
cmake --build build --parallel 4
ctest --test-dir build -R '^(android-arm|arm-jni|arm-numeric)$' -V
python3 tests/arm_jni.py build/nocode/nocode "$LLVM_BIN" "$(command -v c++)" \
  build/tests/extended-jni --extended --ubsan
samples=build/tests/android-arm
build/nocode/nocode --print-instructions "$samples/mixed/normal.so"
build/nocode/nocode "$samples/thumb/O2/stripped.so"
build/nocode/nocode "$samples/aarch64/O2/normal.so"
build/nocode/nocode --print-symbols --demangle "$samples/arm/symbols/stripped.so"
```

The [driver](../tests/android_arm.py) compiles the same
[C source](../tests/fixtures/android_arm.c) at `-O0`, `-O2` and `-Os`.
Each combination produces a normal and a stripped shared object.

The driver also builds [carry chains](../tests/fixtures/arm_chain.S)
in both symbol variants. The [reference](../tests/fixtures/compare_arm_chain.cpp)
checks ten A32 functions and nine Thumb functions on 81 boundary pairs
and 4,096 generated pairs with both incoming carry values. Wider arithmetic
computes the expected flags independently of Snowman's implementation.

| Directory | Target and mode | Functions |
|---|---|---:|
| `arm` | `armv7a-linux-androideabi24 -marm` | 19 |
| `thumb` | `armv7a-linux-androideabi24 -mthumb` | 19 |
| `aarch64` | `aarch64-linux-android24` | 34 |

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

The separate [JNI driver](../tests/arm_jni.py) compares eleven functions
with their [host references](../tests/fixtures/compare_arm_jni.cpp) on
64 pairs of boundary inputs. The default matrix uses the same three modes
and optimization levels. Extended mode adds `-O1`, `-O3` and `-Oz` for
36 normal and stripped images. Twelve additional images check malformed
names, aliases and an address collision. The [table fixture](../tests/fixtures/arm_jni_table.c)
puts a string at the numeric offset of [GetArrayLength, slot 171](https://docs.oracle.com/en/java/javase/24/docs/specs/jni/functions.html#getarraylength).
The test checks the offset, method name and both arguments even when
the same number names a string in the image. Another
[fixture](../tests/fixtures/arm_jni_calls.c) checks one to four outgoing
arguments and rejects other receivers and unrelated tables. A call after
another one, and a variadic one, were negative cases in RC3 and are now
recognized. Extended mode adds 72 images for this fixture. The
[flow fixture](../tests/fixtures/arm_jni_flow.c) checks pointers in global
variables, parameters and return values, registered methods, variable
arguments, and two functions where the origin of the pointer is not proven.

To cross-check the 28 slots against Android's actual `jni.h`, point
`LLVM_BIN` at the NDK's LLVM `bin` directory and run the optional check.

```sh
python3 tests/arm_jni.py build/nocode/nocode "$LLVM_BIN" "$(command -v c++)" \
  build/tests/extended-jni --extended --ubsan --ndk
```

The compiler checks every member offset at compile time. The driver
then checks names and arguments in C and C++ callers built at `-O2`.
The three ordinary modes produce 12 images and 336 call sites. AArch64
adds four more images with `-mbranch-protection=standard` for a total of
16 images and 448 sites. The [assembly cases](../tests/fixtures/arm64_entries.S)
test both signing keys, a BTI landing pad and two rejected entry sequences.
These checks inspect pseudocode. They never call the Android runtime.

## Limits

* A stripped file does not mark data between functions. Snowman skips the
  literals and tables that code refers to. A64 words that no instruction
  uses are not taken for the start of a function. Other data can still
  appear as code. Pass the reliable parts as `--range=START:END` in
  hexadecimal, with an exclusive end, or use the unstripped build.
* Code that only a computed pointer reaches gives no hint about its
  instruction set in a stripped ARM32 file.
* An array of `JNINativeMethod` that code fills at run time is not recognized.
  Java types are only known for exported and registered methods. The
  parser accepts a conservative subset of escaped identifiers. Register
  names and inferred integer types can remain in the output.
* ARM32 NEON arithmetic, SVE, `try` and `catch` blocks and complex ABI rules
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

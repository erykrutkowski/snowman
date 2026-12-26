# Recovering arithmetic from ARM binaries

The [RC2 release](https://github.com/erykrutkowski/snowman/releases/tag/v0.2.0-rc.2) introduced scalar floating-point recovery
on ARM. This guide also covers the later extend-and-add fixes, CLS and
AArch64 rounding and scalar integer operations in RC3, and the results
of 64 bits in R0:R1 in RC4. Open a native library or executable in the desktop application or run `nocode` on the host.
An Android device is unnecessary.

## What changed in the output

Clang compiled the fixture's `fused_f` into an AArch64 `fmadd` followed by
`ret`. At `2ac1578` Snowman printed a function returning `void` with an
assembly statement. The same optimized library now produces

```cpp
float fused_f(float s0, float s1, float s2) {
    return std::fma(s0, s1, s2);
}
```

In the Thumb example, the compiler counts trailing zero bits by reversing
a word and counting leading zero bits. Previously the first operation
remained inline assembly and the C expression counted the wrong end.

```cpp
uint32_t trailing(uint32_t r0) {
    return static_cast<uint32_t>(std::countr_zero(r0));
}
```

This simplification requires a direct composition. If the reversed value
is used elsewhere or goes through a wider temporary, both operations can
remain visible. Register names are inferred from machine locations.

## How Snowman decides which arguments to show

| Input | Evidence | Recovery |
|---|---|---|
| Android `armeabi-v7a` | [NDK ABI guide](https://developer.android.com/ndk/guides/abis) and [AAPCS32](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst) | Base calling convention. A single can pass through R0–R3. A little-endian VMOV of an aligned core pair can identify a double. |
| ARM32 hard-float ELF | Linked ELF32, EABI version 5 or later, hard-float flag set and soft-float flag clear, per [AAELF32](https://github.com/ARM-software/abi-aa/blob/main/aaelf32/aaelf32.rst) | S0–S15 form a separate group. D0–D7 overlap pairs of consecutive S registers. A result can arrive in S0 or D0. |
| Android `arm64-v8a` and ordinary little-endian AArch64 | [AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst) | S0 and D0 share the low portion of V0. V0–V7 and X0–X7 form independent argument groups. A scalar result can arrive in V0. |

Using VFP arithmetic alone never selects the ARM32 hard-float convention.
For unmarked binaries, mixed argument classes, unused parameters or
competing candidate return values, inspect call sites as well. ABI
registers do not always reveal the source declaration or parameter order.

## Operations and boundaries

* **Scalar arithmetic.** A32/T32 VFP and A64 support selected binary32
  and binary64 moves, loads and stores, addition, subtraction, multiplication,
  division, negation, absolute value, square root, precision changes and
  conversions from signed and unsigned integers. AArch64 also covers common
  indexed, pair and [PC-relative literal loads](https://www.scs.stanford.edu/~zyedidia/arm64/ldr_lit_fpsimd.html).
  Finite literals use round-trip precision. Signed zero is preserved.
  Non-finite literals use their IEEE bits.
* **Bits and rounding.** The IR distinguishes numeric conversion,
  [general-register FMOV](https://www.scs.stanford.edu/~zyedidia/arm64/fmov_float_gen.html)
  and fused arithmetic. The four A64 multiply-add sign combinations use
  `std::fma`. In particular [FMSUB](https://www.scs.stanford.edu/~zyedidia/arm64/fmsub_float.html)
  subtracts the product from the accumulator. VFP VMLA and VMLS remain
  separate arithmetic, while VFMA and VFMS use a fused result. An S write
  in A64 invalidates stale high bits of the previous D value.
* **Rounding to an integral floating-point value.** AArch64 scalar
  [FRINTM](https://www.scs.stanford.edu/~zyedidia/arm64/frintm_float.html),
  FRINTP, FRINTZ and [FRINTA](https://www.scs.stanford.edu/~zyedidia/arm64/frinta_float.html)
  use `std::floor`, `std::ceil`, `std::trunc` and `std::round` respectively.
  FRINTA rounds halfway cases away from zero. The result keeps its S or D precision.
* **Conversion to integers.** Scalar VFP [VCVT](https://support.arm.com/documentation/dui0646/c/The-Cortex-M7-Instruction-Set/Floating-point-instructions/VCVT-and-VCVTR-between-floating-point-and-integer)
  to a 32-bit integer and A64 [FCVTZS](https://www.scs.stanford.edu/~zyedidia/arm64/fcvtzs_float_int.html)
  and [FCVTZU](https://www.scs.stanford.edu/~zyedidia/arm64/fcvtzu_float_int.html)
  to W/X registers truncate toward zero. For ordinary non-trapping
  operation, NaNs yield zero and overflow saturates to the appropriate
  endpoint. See the [Arm FPToFixed pseudocode](https://www.scs.stanford.edu/~zyedidia/arm64/shared_pseudocode.html).
  The generated expression checks exact powers of two before the cast.
  For instance, converting `INT32_MAX` to a float can round up to
  2³¹, and converting that float straight back to a signed 32-bit
  integer has [undefined behavior in C++](https://eel.is/c++draft/conv.fpint).
  AArch64 FCVTMS/MU, FCVTPS/PU and FCVTAS/AU apply floor, ceiling or
  nearest with ties away from zero before checking the range. See
  [FCVTMS](https://www.scs.stanford.edu/~zyedidia/arm64/fcvtms_float.html)
  and [FCVTAS](https://www.scs.stanford.edu/~zyedidia/arm64/fcvtas_float.html).
  Fixed-point scaling, ties-to-even, VCVTR and modes depending on the
  floating-point control register stay outside these rules.
* **Comparisons.** A64 FCMP/FCMPE and FCSEL can recover a scalar choice.
  For [FCCMP](https://www.scs.stanford.edu/~zyedidia/arm64/fccmp_float.html)
  and [FCCMPE](https://www.scs.stanford.edu/~zyedidia/arm64/fccmpe_float.html)
  the old flags select between the new floating-point comparison and the
  encoded fallback NZCV bits. The analyzer models unordered results but
  does not simulate signaling exceptions. The scalar `movi dN, #0`
  encoding can supply a zero operand. Packed forms remain separate.
  ARM32 VCMP/VCMPE first set FPSCR flags, then VMRS transfers them to APSR.
  Unordered comparisons require their own case. Rewriting `!(x < y)` as
  `x >= y` would change the result for a NaN. See [Arm's VFP flag table](https://developer.arm.com/community/arm-community-blogs/b/architectures-and-processors-blog/posts/condition-codes-4-floating-point-comparisons-using-vfp).
* **Integers.** Both backends model RBIT, REV and REV16. A32/T32 also
  cover REVSH, UXTB16, BFI/BFC, SMULL/UMULL and A-profile SDIV/UDIV.
  Widening products read both sources before updating either destination.
  The generated divisions guard zero and signed overflow. See [Arm's
  division notes](https://developer.arm.com/community/arm-community-blogs/b/architectures-and-processors-blog/posts/divide-and-conquer).
  A64 adds REV32 on X registers, [SMULH](https://www.scs.stanford.edu/~zyedidia/arm64/smulh.html),
  [UMULH](https://www.scs.stanford.edu/~zyedidia/arm64/umulh.html) and an
  exact [FEAT_CSSC CTZ](https://www.scs.stanford.edu/~zyedidia/arm64/ctz.html)
  decoder for the bundled Capstone revision. High products occur in
  optimized division by constants.
* **Scalar integer operations in D registers.** AArch64 uses the same
  registers for doubles and 64-bit integer lanes. Snowman preserves the
  bits across transfers and recovers wrapping sums, differences, shifts,
  shift-and-adds and byte masks. For example, `ushr d0, d1, #64` clears
  the result, while `sshr d0, d1, #64` replicates the sign bit. The
  [packed encodings](arm64.md#what-is-modeled) become calls on both halves.
* **Extension and sign bits.** A32 and T32 rotate a full word before
  extending a byte or halfword. UXTAB, UXTAH, SXTAB and SXTAH add the
  result to the original 32-bit accumulator. The generated unsigned
  arithmetic preserves wraparound when C++ promotes a narrow operand to
  `int`. A64 CLS counts redundant sign bits in W and X registers. See
  the [operand examples and references](arm-source-study.md).
* **Stripped literal pools.** A linked ARM32 ELF with only dynamic
  symbols may still give an exported function's size. For an aligned
  A32 function up to 4 KiB, Snowman checks a limited straight-line pattern.
  Each trailing word after BX LR or a POP return must be targeted by
  a forward [PC-relative LDR](https://mikhailarkhipov.github.io/ARM-doc/A32/ldr_l.html).
  A conflicting mode boundary, an intervening function, a conditional
  branch or an unreferenced suffix word prevents this inference. The
  [pool fixtures](../tests/fixtures/arm_pools.S) include instructions
  whose bytes could also be data. Retain the matching unstripped file.

The implementation builds on Yegor Derevenets's ARM work, the recovered
A64 backend and the bundled Capstone authors' decoder. Ghidra's
[p-code operations](https://github.com/NationalSecurityAgency/ghidra/blob/master/Ghidra/Framework/SoftwareModeling/src/main/java/ghidra/program/model/pcode/PcodeOp.java)
illustrate why floating-point and integer operators need distinct
semantics. The [DecBench evaluation](https://decbench.com/data/) motivated
checking types, compilability and behavior separately. These fixtures
were written for Snowman. No third-party decompiler code was imported.

## Repeat the checks

Use the [Android build instructions](android-arm.md) with a recent
Clang and LLD including ARM, Thumb and AArch64. The host comparison needs
C++20 and, for the high-product tests, a compiler with 128-bit integer
support. The tests were developed with NDK Clang 21 and host GCC 13 on
x86-64 Linux. The ARM32 numeric fixture selects `-march=armv7ve` to
exercise hardware division. The separate `android-arm` suite keeps the
ordinary ARMv7-A target.

```sh
ctest --test-dir build -R '^(architectures|arm64|android-arm|arm-jni|arm-numeric|gui)$' -V
build/nocode/nocode build/tests/arm-numeric/aarch64-android/O2/stripped.so
build/nocode/nocode --print-instructions build/tests/arm-numeric/thumb-linux-hf/O2/program.elf
python3 tests/arm_numeric.py build/nocode/nocode "$LLVM_BIN" "$(command -v c++)" \
  build/tests/extended-numeric --extended --ubsan
```

The [driver](../tests/arm_numeric.py) builds six configurations. They
cover A32, Thumb-2 and AArch64 on Android and Linux. At `-O0`, `-O2`
and `-Os`, it creates 36 shared libraries, half stripped, plus six
position-independent executables at `-O2`. Extended mode adds `-O1`,
`-O3` and `-Oz` and links an executable at every level for 108 images.
All six configurations run when AArch64 is enabled. Disabling it retains
the four ARM32 configurations.

The [C source](../tests/fixtures/arm_numeric.c) has 42 common functions
and 72 AArch64 additions. The [host harness](../tests/fixtures/compare_arm_numeric.cpp)
compares unedited generated functions with the known source or explicit
machine results. Identical outputs in a configuration reuse the comparison.
Each run covers 289 integer boundary pairs, 2,744 floating-point boundary
triples, a cancellation case and 4,096 deterministic generated inputs.
The conversion reference applies the specified rounding and checks
integer endpoints, including values adjacent to each limit in both source
precisions. The tests include six positive and negative halfway cases and
their neighbors. The raw instruction test checks all 24 additional signed
and unsigned conversion encodings. The host checks all 24 results by
using the sign and magnitude of the fractional part to choose the
rounded integer independently. The sanitizer mode also enables
`float-cast-overflow`.
Floating-point arithmetic is checked bitwise except that two NaN results
match regardless of payload. Bit transfers must preserve all bits. The host
build disables implicit contraction. It supplies headers, one-bit aliases,
128-bit aliases and a fallback for [Clang's bit-reversal builtins](https://clang.llvm.org/docs/LanguageExtensions.html#builtin-bitreverse).
Only use these fixed, trusted examples for recompilation. No target code
is executed.

## Remaining limits

Packed ARM32 NEON, SVE, FP16, complex aggregates, variadic hard-float arguments,
full vector-lane aliasing, arbitrary FP control state and exception flags
remain outside these checks. ARM32 double transfers through arbitrary or
big-endian core pairs need additional modeling. Optimized bit manipulations
can obscure original floating-point types. A stripped library can contain
unmarked data outside the narrow pattern above. Host comparisons exercise
specific functions under ordinary IEEE arithmetic. They cannot establish
correctness for an entire application or rank decompilers.

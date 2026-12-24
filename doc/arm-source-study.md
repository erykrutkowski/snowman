# ARM and Android JNI source study

This review followed three questions in Snowman after RC2. Which register
gets extended in an ARM instruction? When can C++ simplification change the
result? When does an indirect call have enough evidence to identify a JNI
method? The examples below use the same inputs with RC2 and the development
build. The other projects were read as source references. No performance or
accuracy ranking follows from this review.

## A wrong answer in an ordinary ARM function

Consider `UXTAB r0, r0, r1, ROR #24` with R0 = `0x100` and R1 =
`0x02000000`. The rotated byte is 2. The result must be `0x102`. The
[recovered analyzer](https://github.com/erykrutkowski/snowman/blob/6fed71ccb650ebd1db1141676e1af8166835819e/src/nc/arch/arm/ArmInstructionAnalyzer.cpp#L500-L511)
narrowed the accumulator. RC2 returned `2` for this example. The development
build returns `0x102`. Both printed the same disassembly.

The [ARM implementation](../src/nc/arch/arm/ArmInstructionAnalyzer.cpp)
now reads the full source word, rotates it, extracts the byte or halfword,
extends it and then adds the full accumulator when present. This follows
[Arm's operand definitions](https://support.arm.com/documentation/dui0204/j/arm-and-thumb-instructions/packing-and-unpacking-instructions/sxt--sxta--uxt--and-uxta).
The [instruction tests](../tests/architectures.py) include Thumb-2 and both
byte orders of A32. Signed and unsigned add forms also have independent
[host comparisons](../tests/fixtures/compare_arm_numeric.cpp).

Two other errors would be easy to miss by checking the disassembly alone.

* **Integer promotion.** A byte or halfword that fits in `int` promotes
  to `int` under the [C++ promotion rules](https://eel.is/c%2B%2Bdraft/conv.prom).
  RC2 could discard the unsigned cast needed for a wrapping addition.
  Recompiling the new example with UBSan exposed signed overflow at
  `2147483647 + 1`. The LikeC fix is shared across targets. The extra
  unsigned arithmetic for register addition with an extended operand is
  confined to ARM.
* **AArch64 CLS.** [CLS](https://www.scs.stanford.edu/~zyedidia/arm64/cls_int.html)
  counts equal bits below the sign bit. The analyzer complements a negative
  input, counts leading zeros and subtracts one. Zero and all ones both give
  31 for W registers or 63 for X registers. The test forces the instruction
  on the input side and uses the host compiler's redundant-sign-bit builtins
  as a separate reference.

## A call that used to lose its arguments

In a named JNI function, the first argument points to an environment.
[GetArrayLength](https://docs.oracle.com/en/java/javase/26/docs/specs/jni/functions.html#getarraylength)
occupies slot 171. The byte displacement is 684 on ARM32 and 1368 on
AArch64. In the [example](../tests/fixtures/arm_jni_table.c) the owner is
unused and the array arrives in the third register.

| Input | RC2 expression | Development expression |
|---|---|---|
| ARM and Thumb-2 | `(*r0)->f2ac()` | `/* JNIEnv[171] GetArrayLength */ (*r0)->f2ac(r0, r2)` |
| AArch64 | `(*x0)->f558()` | `/* JNIEnv[171] GetArrayLength */ (*x0)->f558(x0, x2)` |

[ArmJni](../src/nc/core/ir/calling/ArmJni.cpp) checks the source of the
function pointer and the outgoing receiver. The signature analyzer supplies
the argument reads before liveness analysis so that a value passed through
unchanged survives. The output preserves the actual indirect access for
inspection. See [recognition limits and reproduction](android-arm.md#jnienv-table-calls).

## Sources and credit

The work extends SmartDec and Yegor Derevenets's Snowman. The links pin the
files used for comparison. The implementations and fixtures in this change
were written independently. No upstream source files or external runtimes
are bundled.

| Project and source | Observation and use in Snowman |
|---|---|
| Ghidra, [Thumb semantics](https://github.com/NationalSecurityAgency/ghidra/blob/f1a091f8f06510be8fd8c8173d24d64bdb7e7463/Ghidra/Processors/ARM/data/languages/ARMTHUMBinstructions.sinc#L4766-L4778) and [JNI archives](https://github.com/NationalSecurityAgency/ghidra/blob/f1a091f8f06510be8fd8c8173d24d64bdb7e7463/Ghidra/Processors/JVM/ghidra_scripts/CreateJNIGDTArchivesScript.java#L88-L103) | Check rotation before extension. Verify table layout against a compiled header. |
| Ayrx's [JNIAnalyzer](https://github.com/Ayrx/JNIAnalyzer/blob/7170ce6bd138caa6be702e357b3aeb74231ae12f/JNIAnalyzer/ghidra_scripts/JNIAnalyzer.java#L115-L135) | Method metadata distinguishes static and instance receivers. Keep the receiver's native position when that metadata is absent. |
| angr, [JNI table](https://github.com/angr/angr/blob/ac560a916741073ed1bf221aa62c3dccc28c8dc9/angr/procedures/java_jni/__init__.py#L216-L229) and [array procedures](https://github.com/angr/angr/blob/ac560a916741073ed1bf221aa62c3dccc28c8dc9/angr/procedures/java_jni/array_operations.py#L22-L36) | Include reserved slots in the numbering. Identifying a call does not determine the contents of a Java array. |
| RetDec, [ARM](https://github.com/avast/retdec/blob/9450585772e6f1c18e5f0b2ad5518a18d6bce71e/src/bin2llvmir/providers/calling_convention/arm/arm_conv.cpp) and [AArch64](https://github.com/avast/retdec/blob/9450585772e6f1c18e5f0b2ad5518a18d6bce71e/src/bin2llvmir/providers/calling_convention/arm64/arm64_conv.cpp#L15-L38) | Use the ABI's argument registers. Keep the AArch64 floating-point group independent of the integer group. |
| Rizin, [ARM extensions](https://github.com/rizinorg/rizin/blob/4cee650787051b0fc5ff6326cc205b32f9771042/librz/arch/isa/arm/arm_il32.c#L1251-L1284), [CLS](https://github.com/rizinorg/rizin/blob/4cee650787051b0fc5ff6326cc205b32f9771042/librz/arch/isa/arm/arm_il64.c#L1031-L1056) and [JNI definitions](https://github.com/rizinorg/rizin/blob/4cee650787051b0fc5ff6326cc205b32f9771042/librz/bin/d/jni.h#L169-L180) | Cross-check accumulator order, sign-bit counting and the first table fields. Snowman expresses CLS with its existing leading-zero operation. |
| [rz-ghidra](https://github.com/rizinorg/rz-ghidra/blob/2f54271fac069f8e98624021145b22234f973a89/src/RizinTypeFactory.cpp#L42-L69) | Structure fields carry names, types and offsets. Keep the original displacement visible while adding a method hint. |
| radare2, [JNI types](https://github.com/radareorg/radare2/blob/7cb65449a3786919df30daada1819fa2aee0b68e/libr/anal/d/types-jni.sdb.txt#L309) and [pancake's registration analysis](https://github.com/radareorg/radare2/blob/7cb65449a3786919df30daada1819fa2aee0b68e/libr/anal/p/anal_jni.c#L342-L376) | Scale a slot by pointer size. Discovering dynamic registrations requires additional evidence from method records and descriptors. |
| [r2dec](https://github.com/radareorg/r2dec-js/blob/32ada0dc8bffd1e3ec55d6134531eaae244502ed/js/libdec/arch/arm.js#L1398-L1402) and dmaivel's [libdecomp](https://github.com/dmaivel/libdecomp/blob/c71150869f63e0441531abadf17b12fb5711f235/include/libdecomp/backend/capstone.h#L48-L59) | The reviewed call classifiers differ on register branches. Include indirect BLR in the tests. Check [W and X widths](https://github.com/dmaivel/libdecomp/blob/c71150869f63e0441531abadf17b12fb5711f235/include/libdecomp/backend/capstone.h#L147-L156) separately for the final `jint` of RegisterNatives. |
| ljw097's Relic, [ARM](https://github.com/ljw097/relic/blob/42a3dd7e0ab1394ad57b207b87ff70c5074efd14/relic/decompiler/lift/arm.py#L858-L867) and [AArch64](https://github.com/ljw097/relic/blob/42a3dd7e0ab1394ad57b207b87ff70c5074efd14/relic/decompiler/lift/arm64.py#L527-L528) | Compare the extended source and the accumulator separately. Exercise both widths of the scalar CLS intrinsic. |
| [Rellic](https://github.com/lifting-bits/rellic/blob/370abaad86ae5adad82f85b81aff14557462b7f2/lib/AST/ExprCombine.cpp#L103-L139), a separate LLVM project | Its expression rewrites check the value category. Test the type of reconstructed expressions as well as their spelling. |
| rev.ng, [base ARM32](https://github.com/revng/revng/blob/2fa00cad77b2b466acebdb4a47e8b8ea57c7e849/share/revng/abi/AAPCS_softfloat.yml#L17-L38) and [AAPCS64](https://github.com/revng/revng/blob/2fa00cad77b2b466acebdb4a47e8b8ea57c7e849/share/revng/abi/AAPCS64.yml#L21-L41) | Distinguish register capacity and stack layout. An incoming fifth argument can supply the fourth outgoing argument on ARM32. |
| Hex-Rays, [public IDA SDK](https://github.com/HexRaysSA/ida-sdk/blob/04c0a982c80fd08388e7a3c26ff711fc1c38344d/README.md) and [call metadata](https://github.com/HexRaysSA/ida-sdk/blob/04c0a982c80fd08388e7a3c26ff711fc1c38344d/src/include/hexrays.hpp#L3452-L3464) | The public interface distinguishes fixed and variadic arguments. Skip variadic slots. The proprietary decompiler implementation was outside the review. |

## Validation and remaining work

The [optional NDK check](../tests/arm_jni.py) generated C and C++ callers
with Android's `jni.h`. With 28 methods, three instruction modes, two
languages and two symbol variants, RC2 produced 336 empty argument lists.
The build at `3769acc` identified all 336 calls and passed the argument
checks. The [seven negative examples](../tests/fixtures/arm_jni_calls.c)
received no JNI labels across 252 function instances at six optimization
levels. These numbers measure those generated patterns only. The
[later review](recovery-review.md) adds branch-protected builds.

The [numeric matrix](arm-numerics.md) compared 108 images against host
references. In the other regression checks, 224 additional x86 and MIPS
outputs, 21 regular results and 66 instruction listings matched RC2. Of 45
historical cases, 43 had identical results, including the expected rejection.
The two large x86-64 examples `011_cat` and `033_cat` retained more explicit
unsigned casts. Control-flow layout also varied across repeated runs of
each build. No claim of whole-program equivalence is made for those examples.

RC3 did not preserve the identity of an environment across branches and did
not read dynamic registrations. RC4 does both, as described below.

## RC4: whole libraries

The review above compared single instructions and calls. For RC4, the input
was five Android libraries, and the question was what makes their output
hard to read or wrong. The same projects were read again at the revisions
below. Snowman's implementation and the tests were written independently.

### Three wrong answers

The compiler turns `a % b` into a call of `__aeabi_idivmod` on ARM32. It
returns the quotient in R0 and the remainder in R1.

```cpp
// RC3
uint32_t rem(uint32_t r0, uint32_t r1) {
    __aeabi_idivmod(r0, r1);
    return r1;
}
// RC4
int32_t rem(uint32_t r0, uint32_t r1) {
    int64_t v3;

    v3 = __aeabi_idivmod(r0, r1);
    return static_cast<int32_t>(static_cast<uint64_t>(v3) >> 32);
}
```

RC3 returns `b`. Snowman now looks for a read of the next result register
after a call, and for a value that a function leaves there without a use of
its own. Ghidra describes the same pair as a joined location in its
[compiler specification](https://github.com/NationalSecurityAgency/ghidra/blob/c5dfd33d93f7368e8a8b569c18a5d33af834e4f8/Ghidra/Processors/ARM/data/languages/ARM_v45.cspec#L63).

In the second case, a function passes `&x` to another one and then reads `x`.
RC3 printed the value from before the call as a constant. A call now counts
as a possible write to variables whose address has escaped. Ghidra's
[AliasChecker](https://github.com/NationalSecurityAgency/ghidra/blob/c5dfd33d93f7368e8a8b569c18a5d33af834e4f8/Ghidra/Features/Decompiler/src/decompile/cpp/varmap.cc#L735-L800)
answers the same question from the lowest escaped stack address.

The third case is code that LLVM moved out of several functions at `-Oz`.

```asm
OUTLINED_FUNCTION_2:
    movk x8, #0xff80, lsl #32
    add  x9, x9, #0x80
    ret
```

The usual calling convention says that a call destroys X8 and X9 and gets its
arguments in X0 to X7. With it, the caller seems to use uninitialized
registers. Snowman copies such code back to each caller.

### Measurements

The table compares RC3 with RC4 on the same files. `libtiff`,
`libtifffactory`, `libtiffconverter` and `libtiffsaver` are AArch64 libraries
from an Android application. The last one is an ARMv7 build of libc++.
The inputs have not changed. Fewer functions mostly means that data, stubs and
parts of other functions are no longer listed as functions.

| Library | Inline assembly | `switch` | Jumps to bare addresses | Functions | Parameters | Named JNI calls |
|---|---:|---:|---:|---:|---:|---:|
| `libtiff` | 3,405 → 894 | 0 → 36 | 1,266 → 484 | 1,438 → 1,006 | 3,529 → 2,488 | 0 → 0 |
| `libtifffactory` | 1,413 → 134 | 0 → 27 | 1,059 → 153 | 900 → 581 | 1,907 → 936 | 0 → 6 |
| `libtiffconverter` | 2,091 → 766 | 0 → 20 | 1,866 → 556 | 1,984 → 1,458 | 5,113 → 3,332 | 1 → 29 |
| `libtiffsaver` | 52 → 13 | 0 → 1 | 39 → 0 | 47 → 15 | 111 → 33 | 0 → 65 |
| `libc++` | 4,206 → 1,933 | 0 → 59 | 1,858 → 1,106 | 4,479 → 4,265 | 14,119 → 5,919 | 0 → 0 |

In `libc++`, 1,814 of the remaining assembly statements are memory barriers.
For `libtiffconverter`, the declarations of 243 functions were compared
with their mangled C++ names or with the header of libpng. RC3 had the right number of parameters for 164
of them, RC4 for 226. The numbers describe these files. They are not a
ranking of decompilers, and no output of the other projects was measured.

### Sources and what they changed

| Project and source | Observation and use in Snowman |
|---|---|
| Ghidra, [parameter trials](https://github.com/NationalSecurityAgency/ghidra/blob/c5dfd33d93f7368e8a8b569c18a5d33af834e4f8/Ghidra/Features/Decompiler/src/decompile/cpp/fspec.cc#L836-L872) | An unused register before a used one is still a parameter. Snowman keeps the hole if an instruction proves a later argument, and not if only a call suggests it. |
| Ghidra, [functions that never return](https://github.com/NationalSecurityAgency/ghidra/blob/c5dfd33d93f7368e8a8b569c18a5d33af834e4f8/Ghidra/Features/Base/src/main/java/ghidra/app/plugin/core/analysis/FindNoReturnFunctionsAnalyzer.java#L335-L402) | Ghidra collects suspicious code after calls. Snowman starts from known names and follows the paths of their callers. |
| Ghidra, [VDUP](https://github.com/NationalSecurityAgency/ghidra/blob/c5dfd33d93f7368e8a8b569c18a5d33af834e4f8/Ghidra/Processors/ARM/data/languages/ARMneon.sinc#L2755-L2816) and Binary Ninja, [NEON moves](https://github.com/Vector35/binaryninja-api/blob/87aa4de424fe73ca528e86b00b5e3b146facf851/arch/armv7/il.cpp#L5228) | Model copies, constants and moves of elements, which are common in ordinary code. Leave arithmetic on lanes as text. |
| Binary Ninja, [exclusive loads](https://github.com/Vector35/binaryninja-api/blob/87aa4de424fe73ca528e86b00b5e3b146facf851/arch/arm64/il.cpp#L2175-L2182), and Rizin, [STREX](https://github.com/rizinorg/rizin/blob/c59f102f8d262e5c83ba5b879f979b2e0dfa3028/librz/arch/isa/arm/arm_il32.c#L1115-L1117) | The result of an exclusive store must stay unknown. Otherwise the retry loop disappears. |
| RetDec, [LDM and STM](https://github.com/avast/retdec/blob/9450585772e6f1c18e5f0b2ad5518a18d6bce71e/src/capstone2llvmir/arm/arm.cpp#L1253) | Check the four address modes and a base register inside the list separately. |
| angr, [jump tables](https://github.com/angr/angr/blob/81442ac0d5177fd5a386ff1052ae6d4399ff04ac/angr/analyses/cfg/indirect_jump_resolvers/jumptable.py#L1033) | The comparison before the jump gives the size. A small entry is valid for any value, so Snowman requires this comparison for tables of offsets. |
| radare2, [native method records](https://github.com/radareorg/radare2/blob/51fb2d7f802bff3241c13639ce2cbd5730de269a/libr/anal/p/anal_jni.c) | Search the relocated data for a name, a descriptor and a function, and check all three. |
| LLVM, [machine outliner](https://github.com/llvm/llvm-project/blob/llvmorg-21.1.0/llvm/lib/CodeGen/MachineOutliner.cpp) | The moved code has no frame and no calling convention of its own. |

### Remaining work

Snowman does not know the types of C++ objects, so a `JNIEnv` pointer in a
field of a class is lost. Names such as `__aeabi_idivmod` could be printed
as operators. NEON arithmetic needs a vector type in the output.

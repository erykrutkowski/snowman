# ARM64 support and validation

## Scope of the recovery

The 2022 ZIP and the preserved fork tips contain a bundled AArch64 decoder.
They have no corresponding architecture registration, instruction analyzer
or integer calling convention in Snowman's core. The history includes
Yegor Derevenets's initial ARM disassembler (`d92ba5a`), a change disabling
the ARM64 Capstone build (`37fe803`) and a subsequent Capstone update
(`f53c949`). Enabling only the decoder would leave Snowman unable to lift
the instructions to its intermediate representation.

The experimental implementation in `a0f0d68` follows the architecture
interfaces used by Yegor's ARM work and the MIPS work of Markus Gothe and
hlide. The new [instruction analyzer](../src/nc/arch/arm64/Arm64InstructionAnalyzer.cpp)
interprets fixed fields after Capstone decoding so aliases such as CMP
and SUBS can share semantics. The bundled Capstone code and its original
copyright notices are retained. The sanitizer fixes in `7e94176` address
instruction assembly and logical-immediate decoding.

## What is modeled

* Little-endian A64 instructions in ELF64, 64-bit Mach-O and PE32+.
  See the [Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst),
  [Apple CPU type definitions](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/machine.h)
  and [Microsoft PE machine codes](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format#machine-types).
* X and W register views, upper-half clearing on W writes, and distinct
  stack pointer and zero-register behavior for encoding 31. See
  [Arm's instruction set guide](https://developer.arm.com/-/media/Arm%20Developer%20Community/PDF/Learn%20the%20Architecture/Armv8-A%20Instruction%20Set%20Architecture.pdf).
* Common scalar cases of [AAPCS64](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst).
  X0 through X7 carry arguments, X0 carries a scalar result, X30 holds
  the link address and SP identifies stack arguments. S/D views of V0
  through V7 provide a separate argument group, with V0 used for a scalar
  floating-point result. Platform-specific calling conventions can differ.
* MOVZ/MOVN/MOVK, ADR/ADRP, common arithmetic and logical operations,
  condition flags, variable shifts, rotates, EXTR, signed and unsigned
  bit-field operations, extended register arithmetic, integer
  multiply-add/subtract including widening products, SMULH/UMULH,
  RBIT, REV, REV16, REV32, CLZ, CLS, CTZ and SDIV/UDIV,
  conditional compares (CCMP and CCMN), common loads and stores including
  extended register offsets, PC-relative integer literals and LDPSW,
  direct and register branches and calls, CBZ/CBNZ, TBZ/TBNZ, conditional
  branches, CSEL, CSINC, CSINV, CSNEG, their aliases and ordinary returns.
* Paired loads without writeback preserve the original base even if one
  of the destinations overlaps it. A read of TPIDR_EL0 is represented
  by `__arm_rsr64("3:3:13:0:2")`.
* [ADC](https://www.scs.stanford.edu/~zyedidia/arm64/adc.html), ADCS, SBC
  and [SBCS](https://www.scs.stanford.edu/~zyedidia/arm64/sbcs.html) read
  the old carry bit. Subtraction borrows one when C is clear. Only the
  flag-setting forms update NZCV. The result is calculated before any
  flag or overlapping destination is overwritten.
* The disassembler names BTI variants, PACIASP, PACIBSP, AUTIASP and
  AUTIBSP even when the bundled decoder reports a HINT. The C++ output
  leaves them out, since they do not change the result. MRS and MSR of the
  condition flags are supported.
* Scalar single and double precision, including fused multiply-add,
  comparisons (including FCCMP and FCCMPE), selects, bit transfers,
  explicit rounding, conversions to and from integers, indexed loads,
  pairs and literals.
* Scalar Advanced SIMD integer operations on D registers include ADD,
  SUB, SHL, SSHR, USHR, SSRA, USRA and MOVI byte masks. The shift-and-add
  forms read the previous destination. Right shifts by 64 produce zero
  or a sign mask without a C++ shift by the register width.
  See [the numeric examples and test matrix](arm-numerics.md).
* Vector registers as two halves of 64 bits. Copies, constants, moves of
  elements and bitwise operations become plain C++. Arithmetic on lanes
  becomes one call for each half, with the names from the
  [Arm C Language Extensions](https://github.com/ARM-software/acle), such as
  `vadd_u8(a, b)`. The operands are plain integers of 64 bits. LD2 to LD4 and
  ST2 to ST4 use `__deinterleave` and `__interleave` functions.
* Operations without a C++ operator use names from the standard library or
  the compiler, such as `std::rotr`, `std::fma` and `__builtin_bswap32`.
* Exclusive, ordered and atomic accesses, such as LDXR, STXR, LDAR, STLR,
  LDADD, SWP and CAS. A failing store shows as `__exclusive_store_failed()`.
  The memory order is not a part of the output. Barriers and hints stay
  visible as assembly.
* Authenticated calls, returns and loads of pointers. The output shows the
  operation without the check of the signature, and no instructions that only
  add or remove one.
* Jump tables with entries of 8, 16 or 32 bits, also if the address or the
  index was copied, spilled to the stack or loaded before a loop. Jumps to
  other functions, and calls through the PLT.
* Results of 32, 64 and 128 bits in X0 and X1. A register that only holds a
  leftover, a loop constant or a saved value is not a result. Unused parameters
  are kept if a later argument proves them.
* Variable arguments. A constant format string gives their number and types.
  Common functions of the C library have
  [known prototypes](../src/nc/core/ir/calling/LibraryFunctions.cpp).
* Structures, arrays and buffers on the stack, including those whose address
  is passed to a function or stored in memory.
* Exception handlers, and function boundaries from the unwinding tables in
  `.eh_frame`. Stripped files keep these tables.
* Code that LLVM moved out of several functions at `-Oz`. See the
  [machine outliner](https://github.com/llvm/llvm-project/blob/llvmorg-21.1.0/llvm/lib/CodeGen/MachineOutliner.cpp).
  Snowman recognizes it by its name, or in a stripped file by its use of
  registers that no function receives, and copies it back to its callers.
  The code can contain branches.
* Unmodeled instructions retain their assembly text. Their destination gets
  an unknown value. An undecodable
  aligned word is displayed as `.inst` with its raw value. A short
  trailing fragment is skipped.

This is a partial backend. It does not reconstruct `try` and `catch` blocks,
SVE, FP16, all floating-point operations, complex aggregate arguments or all
address modes. Handlers appear as code that reads `__exception_object()`.
Vector results stay in pairs of integers instead of vector types.
Big-endian and ILP32 AArch64 ELF files are rejected. The loader does not
provide full platform relocation or dynamic linking semantics. Inline
assembly can affect registers and memory in ways the analysis cannot
propagate. Inspect affected functions alongside the instruction listing.

## Reproduce the tests

Fresh builds include ARM64. For the cross-compiled cases, set the path to Clang
and LLD. Leave out `NC_TEST_LLVM_DIR` to run the hand-encoded tests alone.

```sh
cmake -S src -B build-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNC_QT5=ON -DNC_ENABLE_ARM64=ON -DNC_TEST_LLVM_DIR=/path/to/llvm/bin
cmake --build build-arm64 --parallel 4
ctest --test-dir build-arm64 --output-on-failure -R 'arm|targets'
build-arm64/nocode/nocode --print-instructions build-arm64/tests/arm64/O2/arm64.elf
build-arm64/nocode/nocode build-arm64/tests/arm64/O2/arm64.elf
```

[Hand-encoded fixtures](../tests/arm64.py) check high addresses, stack
pairs, upper-bit clearing, rotations, signed and unsigned comparisons,
branches, unknown words, alignment and invalid image classes.
[Cross-format tests](../tests/targets.py) use Clang and LLD to build three
AArch64 files with a known return value of 42.

The [differential test](../tests/arm64_corpus.py) cross-compiles
[24 C functions](../tests/fixtures/arm64.c) to AArch64 ELF at `-O0`
and `-O2`. It recompiles unedited pseudocode on the build host and
[compares it](../tests/fixtures/compare_arm64.cpp) with the original C
on that same host. The 23 argument-taking functions use 256 boundary pairs
and 4,096 deterministic input pairs at each optimization level. One
constant function is checked separately. The test also lifts
[ten Android assembly functions](../tests/fixtures/arm64_chain.S) and
checks the results and flags for both incoming carry values on every pair.
For example, the original
expression `(x >> 8) & 255` became a single UBFX instruction at `-O2`,
then decompiled to `return x0 >> 8 & 0xff;` with Clang 21 input.

The `arm-semantics` test covers instructions that a C compiler seldom uses.
It lifts [162 assembly functions](../tests/fixtures/arm64_semantics.S) and
[1,298 vector functions](../tests/fixtures/arm64_vector.S), compiles
the pseudocode for the host and compares checksums over many inputs with
[results from QEMU](../tests/fixtures/arm64_semantics.txt). See
[how to update them](tests.asciidoc).

`arm64-corpus` also compares [control flow](../tests/fixtures/arm64_flow.c) at
five optimization levels and [jump tables](../tests/fixtures/arm64_tables.S).
`arm64-random` and `arm64-random-numbers` generate C programs with loops,
switches, calls and memory accesses. They compile them at six levels and
compare the recompiled pseudocode with the original:

```sh
python3 tests/random_programs.py build-arm64/nocode/nocode /path/to/llvm/bin g++ build-arm64/random --seeds=0-99
python3 tests/random_programs.py build-arm64/nocode/nocode /path/to/llvm/bin g++ build-arm64/numbers --seeds=0-99 --numbers
```

`arm-calls` checks the prototypes of functions and the arguments of calls.
`arm-structure` limits the `goto` statements that are left in conditions,
loops and switches.

The tests check returned values on a finite sample. They cannot verify
all control flow, volatile side effects or ABI details. No AArch64
hardware or emulator is required to run them, and the foreign binaries are
never executed. The build host used for this recovery was x86-64 Linux.

The [Android ARM tests](android-arm.md) add AArch64 ELF shared libraries,
including stripped builds, signed indices, short-circuit conditions and
division edge cases. They also exercise the independent ARM32 backend.

# Engineering notes and credits

The [recovery record](recovery.md) identifies every branch and tag used here.
All short IDs below resolve locally in a full clone. Use `git show <id>` to
inspect a change with its original authorship, and `git log --follow -- <path>`
to trace a specific file. The reconstruction commits are adaptations and new
work. The original objects remain reachable under `archive/`.

The [author index](../AUTHORS.md) lists all 29 author names exactly as
recorded across the collected histories. The recovery verifier checks
the per-name counts against the pinned source objects.

## What came from each repository

### SmartDec and Snowman

The [SmartDec source](https://github.com/smartdec/smartdec) entered this
history in Pavel Yushchenko's `0852409`. Its copyright notices credit
Alexander Chernov, Katerina Troshina, Yegor Derevenets, Alexander Fokin,
Sergey Levin and Leonid Tsvetkov. [Yegor Derevenets's Snowman](https://github.com/yegord/snowman)
and its contributors supplied the decompilation pipeline, platform support,
analysis library, desktop UI, command line and integration code.
The [original license notices](licenses.asciidoc) apply, including the
separate terms for bundled components.

The ZIP commit `6fed71c` handles ELF files without section headers.
The earlier Yegor commit `73fb965`, available on an additional branch of
[PhoenixDigitalFX](https://github.com/PhoenixDigitalFX/snowman/tree/parse-elf-program-headers),
also processes program headers when sections are present. We kept the
later fallback so code described both ways is analyzed once. In `c485f2d`
the parser distinguishes byte-backed load segments from zero-filled tails,
checks file and address bounds and reads names in bounded chunks.

### [AmesianX](https://github.com/AmesianX/snowman)

* The `output-ranges` work of Fabian Freyer (`f3c0a0e`) and Yegor Derevenets
  (`0e5d74b`) inspired `aef2249`. The GUI and command line share the logic
  that finds an instruction for a syntax node. The CLI records spans while
  printing, without constructing a GUI document. This keeps Qt Widgets
  optional. The new text format is documented in the [README](../README.asciidoc).
* Alexey Svirchevsky's LE loader and relocation work (`9da21b9`, `40a53d9`)
  and the IDA byte-swap correction on `issue68` (`5309eb4`) already occur
  in the recovered history. The `highlighting` experiment overlaps with
  `78a6868`, `65bc90c` and `cd9edcd`, which supply stylesheet support and
  the dark theme. The master merge `be02226` connects the empty yegord
  root to an older checkout. That merge remains on its original branch.

### [x64dbg](https://github.com/x64dbg/snowman)

* Duncan Ogilvie (mrexodia / Mr. eXoDia) preserved breakpoints (`cfadae6`),
  selected disjoint regions (`d955e92`) and checked byte-source bounds
  (`96463a1`). These ideas inform `b6dfc7a`, `aef2249` and `369622b`.
  Both INT3 encodings survive. A repeatable CLI range extends s0i37's
  earlier `6b766ea` single-interval mode. The address lookup used by
  GUI navigation now finds an instruction when the requested address is
  inside its operand bytes.
* The `master` and `margins-fix` histories are included. The two
  `improvements` commits address TEST handling and initial search state.
  The recovered line already contains the equivalent TEST patch
  (`71e0fc8` and `a22a076`) and Yegor's search fixes (`79b026b`).
* `x64dbg-module` also carries the Windows debugger integration
  (`c03fcfa`) and Mattiwatti's application-local settings (`5f19db5`).
  They depend on the plugin's host and deployment conventions. That
  branch and its release tags are available separately. No Windows SDK
  or live debugger is required for the standalone build.

### [djaessel](https://github.com/djaessel/snowman)

* Johandros's `6974e56` tackles misplaced brackets on array members.
  In `987655b`, declarators are built from the type tree and the name,
  so arrays of pointers, pointers to arrays, callbacks, nested arrays
  and functions returning pointers retain their grouping. The same
  change escapes embedded assembly and comment terminators and corrects
  expression simplification.
* Johandros's `645e2f6` motivated the XMM work in `b6dfc7a`. Scalar
  MOVD/MOVQ transfers and packed register moves and logic are modeled
  using integer bits. A vector register alone gives insufficient evidence
  for a floating-point type. Unsupported packed memory operations and
  floating arithmetic can remain visible as assembly.
* The `classner` branch adds djaessel's ClassAnalyzer and GoToGo
  (`0929325`, `7aea97c`). Its earlier fallback `ec435c2` documents a
  crash. The integrated `--demangle` option in `aef2249` exposes the
  existing demangler's evidence alongside raw symbols. Speculative class
  declarations and goto rewriting remain on the experiment branch. The
  `new_features` duplicate-argument heuristic (`fb3a905`) would lose a real
  argument in calls like `add_pair(x, x)`. This has a regression fixture.
  The small master ignore-file change required no port.

### [Eveheeero](https://github.com/Eveheeero/snowman)

`old` is the exact recovery anchor. The current master reorganizes the
core, removes the build system and bundled components (`548c79f`,
`019c253`) and records analysis notes in `Note.md`. Its dataflow walkthrough
(`ee182d2`) helped focus the work on the transition from reaching definitions
to value propagation. The reconstruction retains the complete build and
tests that transition directly in `296410f` and `6636787`.

### [SerHack](https://github.com/serhack/snowman)

Despite a different root, the main tip differs from the recovered tree
at only 14 paths. The most relevant surviving core change from `06cc951`
through `cc1ee97` is an explicit conversion in `AbstractValue`. In
`296410f` both signed and unsigned wrappers are explicit and callers
select their interpretation. The build prefers Qt 5 and allows a Core-only
configuration. Upstream notices remain in place. `2a18ffb` makes the issue
tracker configurable and reports the active parsers and architectures.

### [lsm](https://github.com/lsm/snowman)

Lenar Safin's master is already in the base. The `delayslot` branch contains
119 commits outside it. `cd02985` ports architecture, register, disassembly
and calling convention work from Markus Gothe, markus and hlide
(`8222daf`, `3bd2965`, `213cd7b`, `19bc302`). Yegor's Allegrex experiment
(`1732a17`) is an additional reference for delayed control flow.

Enable with `-DNC_ENABLE_MIPS=ON`. The backend accepts a subset of 32-bit
O32 ELF in both byte orders. It reads fixed instruction fields so assembler
aliases cannot silently change operand roles. It models integer operations,
loads and stores, jumps, calls and ordinary branch slots. Branch conditions
and indirect targets are captured before the slot runs. Missing slots,
nested transfers, direct branches into slots and branch-likely forms are
rejected. The prototype does not implement MIPS16, microMIPS, Release 6,
N32/N64, the Allegrex extensions or general floating-point semantics. An
unmodeled scalar instruction can still appear as inline assembly.

## Research and new changes

### Recover values before rendering expressions

[Snowman's dataflow code](../src/nc/core/ir/dflow/AbstractValue.h) stores two
masks, one for bits that may be zero and one for bits that may be one.
For `((x & ~15UL) + 5UL) & 15UL`, all upper bits may vary. The low nibble
is always five. Treating the whole sum as unknown misses that result.

The new carry calculation in `296410f` uses the lowest and highest possible
operands to bound each incoming carry, informed by
[LLVM KnownBits](https://llvm.org/doxygen/KnownBits_8cpp_source.html).
Unknown operand bits stay unknown. A bit with fixed operands can be folded
when the carry agrees at both extremes. The operations use unsigned modular
arithmetic. Signed and unsigned comparisons use their own bounds.
Unsupported widths and undefined signed division stay conservative.

A separate negative-shift bug lost the offset of AH in EAX. Loading
`0x12345678` then reading AH yields `0x56`. The old output used two local
integers and pointer accesses. The fixed output is `return 86;`. With an
unknown input, `6636787` uses an unsigned shift and narrowing conversion
for contained integer register fields. It combines a low write with its
adjacent high zero only when both come from one instruction and describe
one live integer. This avoids applying register layout assumptions to
ordinary memory, pointers or unrelated stores.

### Preserve machine behavior

* `b6dfc7a` recognizes ENDBR32 and ENDBR64 and seeds function starts at
  decoded entry points and function symbols. `1c411e5` represents constant
  ROL/ROR using shifts, models carry and defined overflow, and leaves
  register-count rotates as assembly. The GCC example `rotate_fields`
  previously printed the rotate as inline assembly and returned the input.
  It now emits `return rdi << 9 | rdi >> 55;` for that sample. See the
  [Intel instruction reference](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf)
  and [rotate count and flag rules](https://www.felixcloutier.com/x86/rcl:rcr:rol:ror).
* The [MIPS32 instruction set](https://minnie.tuhs.org/CompArch/Resources/MD00086-2B-MIPS32BIS-AFP-02.50.pdf)
  motivates the pre-slot capture tests. One fixture overwrites the return
  register in the slot and another calculates the result there. UBSan
  caught signed shifts while assembling ARM instruction bytes. `0f3cc2a`
  corrects those byte operations in bundled Capstone for ARM and MIPS
  and retains decoder mode and architecture across moves.
* [ELF load segments](https://gabi.xinuos.com/elf/07-pheader.html) and
  [PE section headers](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format#section-table-section-headers)
  distinguish memory extent from file content. The LLD PE example had six
  code bytes in a 512-byte file block. Decoding the other 506 bytes created
  a false function full of breakpoints. `4a28a3c` limits automatic decoding
  to initialized, mapped bytes, retains zero-filled data and keeps 64-bit
  relocation addresses. It preserves actual INT3 instructions within code.

### Distinguish types, control flow and presentation

[Retypd](https://arxiv.org/abs/1603.05495) treats type recovery as a
constraint problem. The [Itanium C++ ABI](https://itanium-cxx-abi.github.io/cxx-abi/abi.html)
explains why a mangled name can identify an overload while a virtual call
can still have an uncertain target. The fixtures exercise overloads,
templates and a vtable. A demangled method name alone cannot establish
a class layout. The [C++ array](https://eel.is/c++draft/dcl.array) and
[pointer](https://eel.is/c++draft/dcl.ptr) declarator rules motivate
testing both `int32_t *p[4]` and `int32_t (*p)[4]`.

[Phoenix](https://www.usenix.org/conference/usenixsecurity13/technical-sessions/presentation/schwartz)
and [DREAM](https://net.cs.uni-bonn.de/fileadmin/ag/martini/Staff/yakdan/dream_ndss2015.pdf)
explore how to recover structured control flow while preserving behavior.
[SAILR](https://www.usenix.org/conference/usenixsecurity24/presentation/basque)
connects compiler optimizations to avoidable gotos. The practical choice
here was to keep Snowman's region analysis, preserve unresolved jumps,
and compare loops, switches, tail calls and repeated arguments at two
optimization levels. These algorithms are research references. No new
general structuring or class-recovery engine is claimed.

### Measure the limits

Inspired by the behavioral comparison goal of
[D-Helix](https://www.usenix.org/conference/usenixsecurity24/presentation/zou),
`f418795` and `6636787` recompile a deliberately small, fixed subset of
generated code and compare it with compiled originals. This is finite
differential testing. It cannot prove equivalence. The C++ class and
control-flow fixtures are structural checks. Indirect call targets, jump
tables, exact types and optimized-away parameters can still be wrong or
missing. See [running and extending tests](tests.asciidoc).

Build changes in `04abb14` isolate the legacy
[CMake policy override](https://cmake.org/cmake/help/latest/variable/CMAKE_POLICY_VERSION_MINIMUM.html)
to bundled Capstone, use modern Boost discovery, remove obsolete standard
library dependencies and support builds without Git metadata. `cbda2b6`
adds optional Clang/LLD cross-format examples. Binaries and generated output
stay in the build tree.

## Historical comparison

The last in-tree examples before the test repository split are still
present at `d002259`. The optional test in `4118f56` exercises 45 of them
without executing the input binaries. It exposed two additional problems
under sanitizers. Empty ELF symbols could reach a demangler that allocates
zero-length work arrays (`3ef10bd`). Packed COFF records placed some fields
at unaligned offsets. `795f442` also handles auxiliary records, checks the
string table and preserves the high bits of PE32+ symbol addresses.

A local comparison used an unmodified `6fed71c` CLI and the recovered
branch on x86-64 Linux. Both produced text on 44 inputs and rejected the
intentionally invalid ELF. For the 64-bit GCD example, the old base case
wrote two halves of a temporary using pointers. The recovery emits one
assignment, `rax3 = static_cast<uint32_t>(edi);`, while retaining the
recursive remainder calculation. Across this particular corpus, one run
counted 12,226 occurrences of `reinterpret_cast<` in the old output and
10,364 in the new output. The corresponding `static_cast<` counts were
240 and 1,366. These counts describe the change in representation.
They cannot tell whether a prototype, loop or data type is correct.

The recovery was checked with GCC 13 on Linux, both in a Qt 5 Release
build and in a CLI Debug build with address, leak and undefined-behavior
sanitizers. GCC 13 and Clang 21 both passed the native fixture comparison
at `-O0` and `-O2`. Clang 21 and LLD generated the cross-format inputs.
The default build from an exported source tree has no dependency on Git.
The GUI was compiled and linked. Interactive UI behavior and native
Windows, macOS, Qt 4, IDA and debugger plugin builds remain unverified.


## ARM64 follow-up

The archived tips had no A64 instruction analyzer. The initial backend
in `a0f0d68` follows Snowman's existing architecture interfaces, with an
independent integer implementation and common 64-bit executable formats.
The [ARM64 notes](arm64.md) cover the audit, sources, tests and limitations.
The new tests in `18c5d77` exposed signed shifts in the bundled decoder
and an unnecessary one-bit cast in comparisons. Changes `7e94176` and
`cd4a427` address these issues. The latter also names the callee lookup
key explicitly to avoid a GCC lifetime warning. The lookup already
returned a map value or a static default.

## Release candidate v0.2.0-rc.1

The new work in this release follows the original project interfaces.
In particular, the x86 analyzer already kept derived comparisons alongside
the flags and used extra basic blocks for conditional moves.

* `d1d5340` applies those ideas to A64 conditional selects. Separate writes
  preserve both inputs when a register is also the destination. Direct
  signed and unsigned comparisons avoid unnecessary subtraction. See
  [Arm's conditional operations guide](https://developer.arm.com/-/media/Files/pdf/graphics-and-multimedia/ARMv8_InstructionSetOverview.pdf#page=31).
* `94d767f` implements extended operands, register shifts, rotations and
  bit-field moves. The implementation uses the instruction fields for
  [EXTR](https://www.scs.stanford.edu/~zyedidia/arm64/extr.html),
  [SBFM](https://www.scs.stanford.edu/~zyedidia/arm64/sbfm.html),
  [BFM](https://www.scs.stanford.edu/~zyedidia/arm64/bfm.html) and
  [RORV](https://www.scs.stanford.edu/~zyedidia/arm64/rorv.html).
  Masking both rotate counts avoids shifting by the register width.
* `0dcc4c6` fixes an undefined shift seen when running regenerated C++
  through UBSan. The new comparison harness tests the emitted code at
  the same optimization level as the input. It checks 23 argument-taking
  functions over 4,292 pairs at each of two levels and one constant
  function separately. See [the ARM64 tests](arm64.md).
* `7b8e3f6` replaces C++ test assertions that disappeared under `NDEBUG`.
  The checks now report their file, line and failed expression in Release
  builds too. `bf40653` adds `--version` and uses the version file for
  a source export without Git metadata.
* `8234541` enables all eight architectures in fresh builds. The raw loader
  makes them accessible from the CLI even without an executable container.
  The [architecture test](../tests/architectures.py) checks a known result
  for each byte order and mode.
* `92cc93f` adds desktop startup checks, a Qt text comparison and an
  independent verifier for the compressed release files. The full Linux
  build runs twelve CTest suites with the LLVM and historical inputs enabled.
  The CLI sanitizer build runs eleven. See the [release runbook](releasing.md).

## Android ARM input improvements after v0.2.0-rc.1

* `06cfbe6` builds on Yegor Derevenets's ARM support and the bundled
  Capstone decoder. It follows ELF code and data markers, keeps Thumb IT
  predicates, handles two-operand instructions, fixes carry and index scaling,
  and adds a count-leading-zeros operation to the shared IR.
* `c3fcff7` extends the recovered AArch64 implementation with conditional
  comparisons, integer division, widening arithmetic and additional loads
  and stores. An optimized two-input test previously lost its second input
  at a CCMP. Both flag-setting paths now reach the following condition.
* `4da5d17` restores unused leading argument registers for conventional
  named ARM JNI methods when the body reads the first explicit argument.
* `da82c5a` adds a reproducible [Android comparison suite](android-arm.md)
  and makes it part of Linux package verification. The linked notes credit
  the specification, research and tool authors and explain the limits of
  the comparisons. The historical archive and published RC1 stay unchanged.

## Scalar ARM arithmetic and stripped executables

These are original changes on the recovered branch. The
[ARM numeric guide](arm-numerics.md) links the Arm specifications, Android
ABI documentation, Ghidra p-code reference and evaluation work behind them.

* `18779f9` extends the SmartDec and Snowman intermediate representation,
  dataflow, type analysis, LikeC generator and Qt inspector. Floating
  arithmetic, fused products and register bit transfers carry different
  semantics. Wide-product extraction keeps enough precision for the shift.
* `bc10f03` extends Yegor Derevenets's ARM analyzer and the ELF loader.
  It models scalar VFP, register pairs, bit and arithmetic operations,
  selects AAPCS-VFP from explicit ELF metadata, and identifies a limited
  trailing literal-pool pattern in stripped exports. Keeping a distinct
  default convention matters for Android libraries that use VFP hardware.
* `343c31e` builds on the recovered AArch64 implementation and the bundled
  Capstone decoder. It tracks overlapping S/D views, scalar memory,
  argument and result registers, explicit bit transfers and unordered
  comparisons. It adds high-half multiplication, reversals and CTZ.
  Packed vector operations stay visible as assembly.
* `095910b` adds the numeric comparison suite, positive and negative pool
  cases and a release verification requirement. Separate host comparisons
  cover signed zero, NaNs, fused rounding, width changes, integer boundaries
  and division exceptions. Only the repository's controlled examples are
  recompiled. The tests never execute a foreign binary.
* `2a95239` adds guards for non-trapping scalar VCVT, FCVTZS and FCVTZU.
  The earlier analyzer could print an unchanged input or an uninitialized
  result after an opaque conversion. The new comparison checks both sides
  of integer limits and enables the floating-point cast sanitizer. See
  [conversion semantics](arm-numerics.md#operations-and-boundaries).

## ARM address calculations, floating-point conditions and named JNI methods

The following changes were developed on `recovered` using the existing
SmartDec and Snowman analyses and independently written tests.

* `e1c3481` corrects undefined signed shifts in the bundled Capstone
  decoder by Nguyen Anh Quynh and contributors, including code derived
  from LLVM. Scaling a backwards branch or setting the sign of a negative
  floating-point constant now uses unsigned arithmetic. The regression
  tests include targets above 4 GiB.
* `ad82930` extends Yegor Derevenets's ARM analyzer and the recovered
  AArch64 backend. It preserves address inputs across paired loads and
  writeback, handles subtracted offsets and Thumb ADR alignment, and
  recognizes specific thread register reads. The [numeric tests](arm-numerics.md)
  also exercise compound comparisons where FCCMP or FCCMPE may replace
  the flags with an immediate instead of evaluating a second comparison.
* `fe7dc5e` builds on `4da5d17` and the Snowman signature analyzer.
  [Named JNI examples](android-arm.md#named-jni-methods) cover skipped
  arguments, overloaded names, mixed register groups and cases where the
  native layout is ambiguous. A separate control prevents a table offset
  from being mistaken for a string address on ARM. The test is required
  during Linux package verification.
* `ce088bd` updates the shared LikeC printer. Parentheses make the
  comparison operands of bitwise flag expressions explicit for readers
  and compilers. This affects formatting on any target and preserves
  the original expression tree.

## ARM extensions and JNI calls after RC2

The [source study](arm-source-study.md) records the reviewed revisions,
authors, examples, validation results and limits. These changes use the
existing SmartDec and Snowman analyses and independently written fixtures.

* `8e31ee8` corrects LikeC integer promotion across targets. UBSan exposed
  a signed overflow when the simplifier discarded a required unsigned cast.
* `b6eaeca` fixes the accumulator and rotation order in Yegor Derevenets's
  ARM backend, adds signed extend-and-add and models AArch64 CLS. Ghidra,
  Rizin and Relic provided independent instruction references.
* `3769acc` traces the incoming environment, table loads and receiver to
  recover fixed JNI argument reads and annotate the original call. The
  JNI specification, angr, Ghidra, JNIAnalyzer and radare2 informed the
  design. Tests compare C and C++ calls with Android NDK headers and
  exercise misleading offsets and receivers.

## Protected JNI entries, arithmetic and scalar SSE

These are new changes built on the SmartDec and Snowman code credited
in [AUTHORS.md](../AUTHORS.md). The [review](recovery-review.md) records
the baseline and test results. The references below describe instruction
behavior. All new examples were written for this repository.

* `22b2bf3` recognizes specific A64 HINT encodings in the bundled
  Capstone path. The earlier JNI recognizer stopped at a signing
  instruction in Android NDK wrappers. [BTI and PAC entry handling](android-arm.md#jnienv-table-calls)
  keeps the instruction visible and allows validation of the original
  arguments only when the marker is first.
* `8a003d7` corrects operand order when LikeC simplifies `(-7) + x`.
  The earlier rewrite could emit `7 - x`. Tests on two architectures
  now require `x - 7`. The most negative signed value is left alone.
* `c9a3ae8` separates incoming and outgoing carry in the original x86
  analyzer. [ADC](https://www.felixcloutier.com/x86/adc) can produce
  carry even if the result equals the left operand. [SBB](https://www.felixcloutier.com/x86/sbb)
  must read the old borrow. [SAHF](https://www.felixcloutier.com/x86/sahf)
  takes PF, AF, ZF and SF from bits 2, 4, 6 and 7. The udis86 mnemonic
  for [MOVSD](https://www.felixcloutier.com/x86/movsd) can denote either
  a string copy or a scalar XMM transfer. Scalar [MOVSS](https://www.felixcloutier.com/x86/movss)
  and MOVSD memory loads clear the remaining XMM bits. Register transfers
  preserve them. Scalar CMPSD stays explicit assembly. `627c1cd` checks
  the operands before creating a memory access and removes an implicit
  fallthrough warning from the shared string and SSE instruction cases.
* `32c31f4` extends the recovered [A64 analyzer](arm64.md) with both
  widths of ADC, ADCS, SBC and SBCS. The reference harness checks the
  opposite borrow conventions of ARM and x86 independently.
* `8c25dd7` adds [scalar rounding operations](arm-numerics.md) to
  Snowman's numeric IR. Rounding happens before saturation to keep
  negative fractions, ties and integer limits correct. `0dbed9e` exercises
  every signedness and precision combination against an independent
  reference using the signed fractional part.
* `b81d8e9` uses that numeric IR for twelve legacy SSE instructions,
  including [ADDSD](https://www.felixcloutier.com/x86/addsd) and
  [SQRTSS](https://www.felixcloutier.com/x86/sqrtss). The original
  historical double addition now has a scalar signature and expression.
  `42a9ef0` handles Clang's in-place [CVTSD2SS](https://www.felixcloutier.com/x86/cvtsd2ss)
  when the untouched fragment belongs to the exact input definition.
  A mixed or unrelated upper lane can still require the full register.
* `2785383` restores the machine width of byte and halfword additions
  and subtractions before equality tests. The native [flag comparisons](../tests/fixtures/compare_flags.cpp)
  caught a zero-flag error after C++ integer promotion. The test compares
  both incoming carry values and checks the result, carry, zero, sign
  and overflow independently.

## RC3 instruction review and package checks

The [Ghidra SLEIGH guide](https://github.com/NationalSecurityAgency/ghidra/blob/master/Ghidra/Features/Decompiler/src/main/doc/sleigh.xml)
and [Remill's instruction guide](https://github.com/lifting-bits/remill/blob/master/docs/ADD_AN_INSTRUCTION.md)
informed the review of encoded operands, side effects and independent
reference checks. [Scalable Validation of Binary Lifters](https://sushant94.me/publications/20pldi.pdf)
motivated testing individual outputs and flags as well as composed
operations. These are differential tests with finite inputs. The changes
below are local implementations in Snowman's existing IR.

* `44c1f40` keeps integer zero distinct from a function at address zero.
  Direct calls still resolve. A floating-point constant returned as raw
  bits now uses its exact representation. `8a84976` checks the two zero
  arguments in Yegor Derevenets's historical structure-call example.
* `b966ae2` models 64-bit scalar integer instructions in AArch64 D
  registers. [SSHR](https://www.scs.stanford.edu/~zyedidia/arm64/sshr_advsimd.html)
  and [USHR](https://www.scs.stanford.edu/~zyedidia/arm64/ushr_advsimd.html)
  allow a shift by 64. The IR handles this at decode time to keep C++
  shifts defined. [MOVI](https://www.scs.stanford.edu/~zyedidia/arm64/movi_advsimd.html)
  expands each bit of the immediate to a byte. Nine [machine examples](../tests/fixtures/arm_numeric.c)
  exercise masks, shifts, accumulations and wrapping sums and differences.
* `3a20d95` separates the carry input from flag writes in the original
  A32 and Thumb analyzer. The bundled decoder can indicate a flag write
  on an A32 ADC whose S bit is clear. See [Arm's ADC encodings](https://support.arm.com/documentation/ddi0597/2025-12/Base-Instructions/ADC--ADCS--register---Add-with-Carry--register--)
  and the [ARMv7 reference](https://documentation-service.arm.com/static/5f8daeb7f86e16515cdb8c4e#page=300).
  Consecutive instructions now distinguish a preserved carry from an
  updated one. Both cases are in the [carry tests](../tests/fixtures/arm_chain.S).
* `96a3600` reuses the AArch64 high-product IR for one-operand x86
  [MUL](https://www.felixcloutier.com/x86/mul) and
  [IMUL](https://www.felixcloutier.com/x86/imul). The upper result used
  to be an opaque intrinsic. A separate low-word operation wraps without
  signed C++ overflow. The native [assembly checks](../tests/fixtures/lanes.S)
  observe both halves, overlapping inputs, CF and OF. The 32-bit and
  64-bit [BSWAP](https://www.felixcloutier.com/x86/bswap) forms now
  use the shared byte-swap operation. The 16-bit result stays undefined.
* `a2c0fbc` checks the three distribution filenames and the Linux
  archive contents before extraction. The source archive must still
  match the tagged Git export byte for byte.

## RC4 Android libraries and results in several registers

The review started with whole libraries for `arm64-v8a` and `armeabi-v7a`.
The [source study](arm-source-study.md#rc4-whole-libraries) names the
projects and revisions that were compared, and what each of them changed.
No code was copied from them. All changes extend the SmartDec and Snowman
analyses credited in [AUTHORS.md](../AUTHORS.md).

* `0f9127b` restores the C numeric locale after Qt has set the one of
  the user. Constants had a decimal comma, and operands were not parsed.
* `1b8cde6` and `9ec216d` print literals and sums with the
  type that C++ gives them. An unsigned literal changed signed comparisons.
  A signed sum that wraps around is undefined.
* `373ffab`, `6d4313b` and `cf6360a` extend both analyzers. An instruction
  that stays as text now defines an unknown value. New
  [assembly fixtures](tests.asciidoc) compare 551 functions with QEMU.
* `470faba` and `17f262e` recover jump tables, imports, linker thunks and
  tail calls. They end paths after functions that never return.
  `9247de5` does the same for jumps through function pointers.
* `7e20e43` and `d3962a9` follow argument registers from the entry of a
  function. They separate proven reads from guesses about calls, and
  a variadic prologue from unused parameters.
* `e84b75c` orders terms and functions by their creation. Several passes
  used the order of addresses in memory, which differs in each run.
* `f35023f` and `10a08ac` correct memory accesses. Two loads of different
  size through a pointer shared one type. A call did not change variables
  whose address it received.
* `6a92958` replaces the recognition of single JNI calls by an analysis of
  the whole program. The JNI specification and `jni.h` define the table.
* `0640807` accounts for registers that ARM code pushes or pops only to
  move the stack pointer.
* `80612b9` and `5a8f982` fix the spelling of calls and pointers.
* `e6cbe34` and `c8b323b` concern stripped files. The first skips
  constants between A64 functions. The second finds the instruction set of
  ARM32 functions from the branches between them.
* `aeb6424` recovers results in R0:R1, R0 to R3 and X0:X1. The pairs
  follow the [procedure call standard](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
  and the [run-time ABI](https://github.com/ARM-software/abi-aa/blob/main/rtabi32/rtabi32.rst).
* `e65907d` copies code moved by LLVM's machine outliner back to its callers.
* `d18fe2a` removes a signed overflow from the bundled Capstone printer
  by Nguyen Anh Quynh and contributors. The sanitizer build found it.

## RC5: ARM calls, vectors and control flow

* `bb49218` prints vector instructions as calls on 64-bit halves. The names
  follow the [Arm C Language Extensions](https://github.com/ARM-software/acle).
  1,298 functions agree with QEMU. `8035ef3` and `af17ebf` replace assembly
  for bit operations, pointer authentication and landing pads.
* `a8db50f`, `1b4a4bb`, `20c4187`, `40fc689`, `ed86731` and `f89b0bf` find more
  jump tables. Compilers load the address before a loop, spill it, or keep the
  table far from the jump. `51be343` and `0b94f5e` make the dataflow analysis
  faster, which larger functions need.
* `520be62` keeps exception handlers. `d6ce47c` reads `.eh_frame` for the start
  and the end of functions, as [LLVM's unwinder](https://github.com/llvm/llvm-project/blob/llvmorg-21.1.0/libunwind/src/DwarfParser.hpp) does.
* `5efe1cf` and `ab4ac1d` separate addresses from numbers, and show structures
  and buffers that a function passes by address.
* `052afc1` adds random programs. They found several of the mistakes below
  that no fixture covered.
* `5476e7e` corrects a wrong result that RC4 also has. In a list of local
  variables, a loop lost the assignment `item = item->next`.
* `24505fc` extends `e65907d` to outlined code with several basic blocks.
* `d0a1b6f` and `1e52185` recover variable arguments from format strings,
  library prototypes and the size of results.
* `2145bdd` removes conditions with a known result and jumps to jumps. It
  prints `else if`, and keeps a floating-point type for numbers that share a
  structure with pointers.
* `f5a1218` corrects the sign of register offsets in the bundled Capstone.
  RC4 printed `ldrh r0, [r1, r2]` as a load from `r1 - r2`. The same applied to
  LDRSB, LDRSH, LDRD, STRH and STRD.
* `7702679` and `d4e47f8` bring the work on switches, tail calls and dead code
  to 32-bit ARM, and `3529840` recognizes more arrays in its stack frames.
  `1950a50` runs the random programs for ARM and Thumb. They found all four.
* `7a3a2bf` finds the end of a table that no instruction checks. LLVM's
  [constant islands](https://github.com/llvm/llvm-project/blob/llvmorg-21.1.0/llvm/lib/Target/ARM/ARMConstantIslandPass.cpp)
  put it between the jump and the first branch. `a2c8510` corrects a mistake
  in `d4e47f8` that printed some returns as calls.

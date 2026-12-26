# Recovery review and regression results

## RC5

The baseline is the RC4 release at `fc6707f`. The review compared both versions
on generated programs, eight runtime libraries of NDK 30 and other Android
libraries. The [engineering notes](engineering.md#rc5-arm-calls-vectors-and-control-flow)
list the changes.

| Check | Observation |
| --- | --- |
| Random programs | 1,080 programs for AArch64, ARM and Thumb, at six optimization levels. RC4 recovers 142 with the right results, RC5 1,078. No program got worse. In the two others, the output copies the return address without using it. |
| x86 | 40 programs for x86-64 and 40 for i686. RC5 recovers five that RC4 did not, all for x86-64, and none got worse. The others fail in both versions. |
| Instructions | The recovered C++ of 349 A32, 269 T32, 162 A64 and 1,298 A64 vector functions gives the results of QEMU. |
| OpenMP runtime, AArch64 | 271 instructions stay as assembly, 5,605 in RC4. There are 6,681 `goto` statements, 9,750 in RC4. No computed jump is left. |
| OpenMP runtime, ARM32 | 4,205 `goto` statements, 10,578 in RC4. 17 jumps to computed or unknown addresses are left, 280 in RC4. |
| Time | The two OpenMP files need 13 to 23 percent more processor time than with RC4, and slightly less memory. |

The new tests found mistakes that were older than RC5, for example the sign
of register offsets, and one that its development added. That rule took a
return for a call if LR had held a variable. No fixture covered it, but a
random program did.

## RC4

The baseline is the RC3 release at `0b0f168`. The review covered the code
added since the recovery and the older parts that it uses, with whole Android
libraries as input. The [engineering notes](engineering.md#rc4-android-libraries-and-results-in-several-registers)
list the changes, and the [source study](arm-source-study.md#rc4-whole-libraries)
shows examples and measurements.

| Check | Observation |
| --- | --- |
| Instructions | The recovered C++ of 205 A32, 189 T32 and 157 A64 assembly functions gives the results of QEMU, for normal and stripped files, also under UBSan. |
| [Android and JNI](android-arm.md) | All modes and optimization levels passed. All 229 functions of `JNIEnv` and five of `JavaVM` agree with `jni.h` of NDK 30 in name, order and kinds of parameters. |
| [ARM numerics](arm-numerics.md) | All 108 images passed under UBSan. |
| Stripped ARM32 files | Twelve generated libraries were compared with their unstripped builds. RC3 decoded 28 to 37 percent of the instructions as intended in four mixed libraries, 19 percent in four Thumb libraries and 99.8 percent in four ARM libraries. RC4 decodes at least 99.3 percent in the first group and 100 percent in the others. |
| Repeated runs | Five runs of RC4 were identical for each of 81 historical and generated files. RC3 varied for `011_cat`, `031_hello_debug_win64` and `033_cat`. |
| Other targets | Of the same 81 files, 37 match RC3 exactly. No file changed its exit status. The changes in the smaller ones were read. They are names of functions and variables, `&v4` in place of pointer arithmetic, signed literals, parameters read at the function entry, and fewer copies. |

Two results of the review concern the tests. An early version of a fixture
separated instructions by semicolons in a macro argument, so they were
never assembled inside the function. The reference program had the same
gap, and the test passed. The current macros take each instruction as a
string. The other one is a rule from the RC4 development that took unused
parameters for a variadic prologue. A historical x86-64 example showed it.

A checksum test samples inputs. It does not prove that two functions are
equivalent. The output of whole libraries was not compiled again.

## RC3

The baseline is `054b420` on `recovered`, four commits after the RC2
development tree. Code and test changes end at `2785383`.
The [engineering notes](engineering.md#protected-jni-entries-arithmetic-and-scalar-sse)
identify each follow-up patch and its sources. All behavioral comparisons
use the repository's controlled C, C++ and assembly examples. The foreign
executables are inputs to Snowman. Only the host references and recompiled
output run on the test machine.

| Check | Observation |
| --- | --- |
| [Android NDK calls](android-arm.md#jnienv-table-calls) | The baseline recognized 336 ordinary calls. It printed empty argument lists at all 112 branch-protected sites. All 448 sites now pass name, slot and argument checks. All 252 negative cases remain unlabelled. |
| [ARM64 integer arithmetic](arm64.md) | Ten new functions check 32-bit and 64-bit results and NZCV conditions. Each gets both initial carry values for 4,352 input pairs at each of two host optimization levels. The original 24 C functions still pass. |
| [ARM numerics](arm-numerics.md) | All 108 Android and Linux images passed across ARM, Thumb and AArch64. AArch64 now includes 98 functions. All 24 new conversions are compared with an independent reference. |
| [x86-64](tests.asciidoc) | Recompiled integer, transfer and flag expressions agree with native code at `-O0` and `-O2`. Additional flag checks cover every pair of bytes and 121 halfword pairs. Twelve scalar SSE functions match on 4,240 pairs per level. Clang input also passed across Android and Linux at six optimization levels with both symbol variants. |
| [Desktop, CLI and history](releasing.md) | The Qt build passed 15 suites, the instrumented CLI passed 14 and the ARM64-disabled CLI passed 12. Five Qt document checks matched CLI text. Repeated CLI checks include the earlier Thumb crash case. |

An example of the protected AArch64 case is the compiler-generated
`GetArrayLength` wrapper. Snowman used to print `(*x0)->f558()` after the
entry hint. It now prints
`/* JNIEnv[171] GetArrayLength */ (*x0)->f558(x0, x2)`. This depends on
the actual table and argument reads. An unrelated hint or receiver
prevents the match.

For the historical x86-64 double addition, scalar MOVSD previously
produced a spurious memory copy and ADDSD remained assembly. The output
now includes the full expression.

```cpp
double f(double a1, double a2) {
    return a1 + a2;
}
```

The exhaustive 8-bit test exposed a second issue. With a borrow of one,
`0 - 255 - 1` wraps to zero in a byte. C++ promotes the calculation to
`int`, so comparing the unconverted expression with zero got the flag
wrong. The new comparison narrows to the original width. Testing both
incoming carry values, both operations and five outputs gives 1,310,720
native byte comparisons plus 2,420 halfword comparisons.

### Baseline comparison and limits

Of 23 generated test images, 19 produced byte-identical pseudocode.
The four changes were the new SSE and expanded register fixtures at two
optimization levels. All 68 instruction listings in that comparison
matched, including the 45 historical cases. An additional 96 x86 and
128 MIPS comparisons of pseudocode and listings matched.

Of 45 historical results, 40 were identical, including the expected
rejection. Case 030 changed the grouping of carry arithmetic. Case 031
changed borrow expressions and scalar moves, with resulting differences
in declarations and numbering. Case 053 is the double addition above.
In cases 011 and 033, repeated runs of each build already differed in
control-flow layout. Those two remain an open reproducibility issue.
The comparison covers output and selected functions. It cannot establish
whole-program equivalence.

The ARM backend still has gaps in packed vector instructions, floating-point
control state and authentication semantics. JNI recognition is limited
to supported entry-block patterns. The SSE tests cover legacy scalar
operations in the ordinary floating-point environment. They do not verify
packed arithmetic, AVX, floating-point exception flags or a complete C++
class reconstruction.

## Prior commits reviewed

This inventory covers Eryk Dawid Rutkowski's commits through `054b420`
and the publication history through `be36a0c`. Both identity fields were
checked. Replaying all 57 single-parent diffs against their parents in
a temporary Git index reproduced each recorded tree. Each of the three
merges was compared with the development tree selected for publication.
The [recovery verifier](../tools/verify_recovery.py) also matched the
original 975 historical commits, 29 author counts and 1,032 ZIP paths.

The table maps each earlier patch to its review focus or follow-up.
Runtime tests cover the integrated baseline and updated checkout.
Individual historical revisions were not separately built or released.

| Commit | Area | Check or remaining consideration |
| --- | --- | --- |
| `04abb14` | Build compatibility | Qt Widgets and Core-only configurations both compile with CMake 4. |
| `296410f` | Partial values | The dataflow suite checks known bits and bounds. Carry-in still needed separate lifting in the x86 backend. |
| `987655b` | C++ declarations | Printer tests cover nested declarators. Negative addition needed the independent fix in `8a003d7`. |
| `aef2249` | Source mapping | Check command-line ranges and the Qt document against the same instructions. |
| `c485f2d` | ELF segments | The image suite covers stripped section headers and boundary failures. A load segment alone cannot recover symbols. |
| `b6dfc7a` | Function boundaries and x86 | The corpus checks function entries and compiler output. XMM transfers still needed disambiguation. |
| `cd02985` | MIPS32 | Delay-slot tests and 128 additional comparisons cover both byte orders. Keep the O32 scope. |
| `0f3cc2a` | Capstone input bytes | The ARM and MIPS decoders ran with sanitizers and both input byte orders. |
| `1c411e5` | x86 rotates | The integer corpus compares the rotate expression against compiled C. Variable rotate coverage remains separate. |
| `f418795` | Host comparisons | The original two optimization levels now include scalar and carry cases. |
| `369622b` | Instruction lookup | The instruction and image tests check address containment and range limits. |
| `6636787` | Subregister reads | Check shifts and casts against the byte and bit extraction cases. Preserve XMM lane widths separately. |
| `2a18ffb` | Build-specific targets | The configurations register 15, 14 and 12 tests. The CLI target list is also checked. |
| `921ee86` | Archive pins | The recovery verifier compares ZIP contents and modes and checks the eight source clones. |
| `4a28a3c` | PE section sizes | The generated image tests cover virtual bounds and 64-bit addresses. |
| `cbda2b6` | Foreign formats | Clang and LLD generated ELF, Mach-O and PE test images for the targets suite. |
| `3ef10bd` | Empty symbol names | Keep empty names out of the demangler. Retain the C++ overload checks for valid names. |
| `795f442` | Packed COFF records | The image suite ran under sanitizers to check alignment and address width. |
| `4118f56` | Historical tests | The 45 cases still include one deliberate rejection. The double-addition case now also checks the expression. |
| `a1446e0` | Lineage and fork instructions | Check archive references against the recovery verifier. Preserve the original contributor index. |
| `cd4a427` | Callee IDs and one-bit casts | Sanitizer, comparison and printer tests exercise signature lookup and condition emission. |
| `7e94176` | A64 decoder arithmetic | The raw A64 and instrumented image tests exercise encoded bytes and bit counts. |
| `a0f0d68` | Initial A64 backend | Check all three image families and the separate ARM64-disabled build. |
| `18c5d77` | A64 reference C | The original 24 functions still match. Added carry cases and integer boundaries. |
| `d29792d` | Contributor index | All 29 historical names and their commit counts match the pinned objects. |
| `18bfdc0` | A64 documentation | Retain the partial-backend warning and distinguish decoding from semantic recovery. |
| `191e7f3` | Initial publication merge | Its tree matches `18bfdc0`. |
| `d1d5340` | Conditional selects | Compare signed and unsigned choices against the host C functions. |
| `94d767f` | Bit fields and extensions | The A64 tests cover field extraction, variable shift limits and register width changes. |
| `0dcc4c6` | Unsigned shifts | Check output for redundant masks and run the compiled examples under UBSan. |
| `7b8e3f6` | Release assertions | The release build runs the native dataflow, printer and instruction tests with their checks active. |
| `bf40653` | Version reporting | The CLI reports the reachable tag and development hash. See the [build note](build.asciidoc) on branch ancestry. |
| `8234541` | Flat input | All eight enabled targets recover 42. A disabled backend is excluded from the command-line list. |
| `ac001af` | RC1 packaging | The runbook retains the archive and checksum checks. Distribution files are outside this review. |
| `92cc93f` | GUI and package tests | Replayed the Qt text comparison locally. Desktop packaging remains a release-time check. |
| `e8732f7` | Release runbook | Updated the NDK report count to include branch protection. |
| `68718ab` | RC1 merge | Its tree matches `e8732f7`. |
| `06cfbe6` | ARM and Thumb | Test mode transitions, IT predicates, pool boundaries and the previous Thumb abort case. |
| `c3fcff7` | A64 conditional compare and division | Android tests exercise signed indices, short-circuit conditions and division edge cases. |
| `4da5d17` | Leading JNI arguments | Keep skipped environment and receiver positions when supported by the signature and actual reads. |
| `da82c5a` | Android comparisons | Normal and stripped outputs are tested across ARM, Thumb and A64. |
| `2ac1578` | Android documentation | Retain the cautions about missing mapping symbols and incomplete type recovery. |
| `18779f9` | Shared numeric IR | Reused scalar operations for SSE. The new rounding operations have separate type, dataflow and code generation handling. |
| `bc10f03` | VFP and ARM32 register pairs | The matrix covers ARM and Thumb with Android and Linux hard-float conventions. |
| `343c31e` | A64 scalar FP and integer products | Compare arithmetic, bit transfers, fused expressions and high products with host references. |
| `095910b` | Numeric comparison driver | Run six modes at six optimization levels across three image variants. |
| `c30f34d` | Numeric coverage notes | Updated the function count and documented which modes remain opaque. |
| `2a95239` | Saturating conversions | Check NaN, infinity and neighboring values at each integer bound. Apply directed rounding before the range tests. |
| `0bc6c85` | Conversion provenance | Keep the machine result distinct from an out-of-range C cast in the reference program. |
| `e1c3481` | Negative displacements | The sanitizer suite exercises backwards branches and high addresses. |
| `ad82930` | ARM address updates and conditional FP | Check base overlap, writeback and unordered comparison behavior separately. |
| `fe7dc5e` | JNI descriptors | The JNI suite exercises escaped names, aliases, argument gaps and independent float registers. |
| `ce088bd` | Comparison precedence | Printer tests and recompiled flag expressions cover comparisons combined by bitwise operators. |
| `29b6ef3` | ARM and JNI validation notes | The current guides retain the distinction between name hints and proven argument flow. |
| `829e321` | RC2 preparation | The release tree remains pinned. The new tests and code follow RC2 on the development branch. |
| `be36a0c` | RC2 merge | Its tree matches `829e321` and the RC2 tag resolves to this merge. |
| `8e31ee8` | Integer promotion | Keep the unsigned cast when a promoted narrow operand participates in wrapping arithmetic. |
| `b6eaeca` | Extend-and-add and CLS | Tests cover rotation before extension, accumulator order and sign-bit counts at both A64 widths. |
| `3769acc` | JNI table recognition | Verified the initial 336 call sites. The entry-marker exception now recovers another 112. |
| `054b420` | Source comparison | The original RC2 comparison remains dated to its baseline. The new comparison below starts at this commit. |

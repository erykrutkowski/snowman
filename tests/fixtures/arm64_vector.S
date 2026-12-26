/* Each function takes X0-X3 and returns X0. QEMU supplies the reference
 * results; see semantics.py. V0 and V1 hold the arguments, V2 and V3 other
 * combinations of them. The result is in V0. */
.arch armv8.2-a+simd+crypto+crc+rdm+dotprod
.text

.macro begin name
.global \name
.type \name, %function
\name:
.endm

.macro end name
    ret
.size \name, .-\name
.endm

.macro load
    fmov d0, x0
    fmov d1, x2
    mov v0.d[1], x1
    mov v1.d[1], x3
    eor x9, x0, x3, ror #17
    add x10, x1, x2
    fmov d2, x9
    mov v2.d[1], x10
    fmov d3, x10
    mov v3.d[1], x1
.endm

.macro fold
    fmov x0, d0
    mov x9, v0.d[1]
    eor x0, x0, x9, ror #13
.endm

/* Finite numbers of both signs with a fraction. */
.macro numbers type, bits
    scvtf v0.\type, v0.\type, #\bits
    scvtf v1.\type, v1.\type, #\bits
    scvtf v2.\type, v2.\type, #\bits
    scvtf v3.\type, v3.\type, #\bits
.endm

/* A processor chooses the bits of a new NaN. Replace each NaN by zero. */
.macro clean type
    fcmeq v3.\type, v0.\type, v0.\type
    and v0.16b, v0.16b, v3.16b
.endm

.macro lanes name, insn:vararg
begin \name
    load
    .irp code, \insn
    \code
    .endr
    fold
end \name
.endm


/* The same operation for each arrangement. */
.macro three op, types:vararg
.irp t, \types
    lanes \op\()_\t, "\op v0.\t, v1.\t, v2.\t"
.endr
.endm
.macro two op, types:vararg
.irp t, \types
    lanes \op\()_\t, "\op v0.\t, v2.\t"
.endr
.endm
.macro zero op, types:vararg
.irp t, \types
    lanes \op\()z_\t, "\op v0.\t, v2.\t, #0"
.endr
.endm
.macro shift op, type, amounts:vararg
.irp n, \amounts
    lanes \op\()_\type\()_\n, "\op v0.\type, v2.\type, #\n"
.endr
.endm
.macro long3 op, wide, narrow, full
    lanes \op\()_\narrow, "\op v0.\wide, v1.\narrow, v2.\narrow"
    lanes \op\()2_\full, "\op\()2 v0.\wide, v1.\full, v2.\full"
.endm
.macro wide3 op, wide, narrow, full
    lanes \op\()_\narrow, "\op v0.\wide, v1.\wide, v2.\narrow"
    lanes \op\()2_\full, "\op\()2 v0.\wide, v1.\wide, v2.\full"
.endm
.macro narrow3 op, wide, narrow, full
    lanes \op\()_\narrow, "\op v0.\narrow, v1.\wide, v2.\wide"
    lanes \op\()2_\full, "\op\()2 v0.\full, v1.\wide, v2.\wide"
.endm
.macro longs op
    long3 \op, 8h, 8b, 16b
    long3 \op, 4s, 4h, 8h
    long3 \op, 2d, 2s, 4s
.endm

.irp op, add, sub, cmeq, cmgt, cmge, cmhi, cmhs, cmtst, addp, sshl, ushl, srshl, urshl, sqshl, uqshl, sqrshl, uqrshl, sqadd, uqadd, sqsub, uqsub
    three \op, 8b, 16b, 4h, 8h, 2s, 4s, 2d
.endr
.irp op, mul, mla, mls, smax, smin, umax, umin, smaxp, sminp, umaxp, uminp, sabd, uabd, saba, uaba, shadd, uhadd, srhadd, urhadd, shsub, uhsub
    three \op, 8b, 16b, 4h, 8h, 2s, 4s
.endr
.irp op, sqdmulh, sqrdmulh, sqrdmlah, sqrdmlsh
    three \op, 4h, 8h, 2s, 4s
.endr
three pmul, 8b, 16b
.irp op, uzp1, uzp2, trn1, trn2, zip1, zip2
    three \op, 8b, 16b, 4h, 8h, 2s, 4s, 2d
.endr
.irp op, abs, neg, sqabs, sqneg, suqadd, usqadd
    two \op, 8b, 16b, 4h, 8h, 2s, 4s, 2d
.endr
.irp op, cls, clz
    two \op, 8b, 16b, 4h, 8h, 2s, 4s
.endr
.irp op, cnt, rbit, rev16
    two \op, 8b, 16b
.endr
two rev32, 8b, 16b, 4h, 8h
two rev64, 8b, 16b, 4h, 8h, 2s, 4s
.irp op, cmeq, cmgt, cmge, cmle, cmlt
    zero \op, 8b, 16b, 4h, 8h, 2s, 4s, 2d
.endr

.irp op, sshr, ushr, ssra, usra, srshr, urshr, srsra, ursra, sri
    shift \op, 8b, 1, 8
    shift \op, 16b, 3
    shift \op, 8h, 5, 16
    shift \op, 4h, 7
    shift \op, 4s, 9, 32
    shift \op, 2s, 31
    shift \op, 2d, 1, 33, 64
.endr
.irp op, shl, sli, sqshl, uqshl, sqshlu
    shift \op, 8b, 0, 7
    shift \op, 16b, 3
    shift \op, 8h, 5, 15
    shift \op, 4h, 7
    shift \op, 4s, 9, 31
    shift \op, 2s, 1
    shift \op, 2d, 1, 33, 63
.endr

.irp op, saddl, uaddl, ssubl, usubl, sabdl, uabdl, sabal, uabal, smull, umull, smlal, umlal, smlsl, umlsl
    longs \op
.endr
.irp op, sqdmull, sqdmlal, sqdmlsl
    long3 \op, 4s, 4h, 8h
    long3 \op, 2d, 2s, 4s
.endr
long3 pmull, 8h, 8b, 16b
long3 pmull, 1q, 1d, 2d
.irp op, saddw, uaddw, ssubw, usubw
    wide3 \op, 8h, 8b, 16b
    wide3 \op, 4s, 4h, 8h
    wide3 \op, 2d, 2s, 4s
.endr
.irp op, addhn, subhn, raddhn, rsubhn
    narrow3 \op, 8h, 8b, 16b
    narrow3 \op, 4s, 4h, 8h
    narrow3 \op, 2d, 2s, 4s
.endr
.irp op, xtn, sqxtn, uqxtn, sqxtun
    lanes \op\()_8b, "\op v0.8b, v2.8h"
    lanes \op\()2_16b, "\op\()2 v0.16b, v2.8h"
    lanes \op\()_4h, "\op v0.4h, v2.4s"
    lanes \op\()2_8h, "\op\()2 v0.8h, v2.4s"
    lanes \op\()_2s, "\op v0.2s, v2.2d"
    lanes \op\()2_4s, "\op\()2 v0.4s, v2.2d"
.endr
.irp op, shrn, rshrn, sqshrn, uqshrn, sqrshrn, uqrshrn, sqshrun, sqrshrun
    lanes \op\()_8b, "\op v0.8b, v2.8h, #3"
    lanes \op\()2_16b, "\op\()2 v0.16b, v2.8h, #8"
    lanes \op\()_4h, "\op v0.4h, v2.4s, #16"
    lanes \op\()2_8h, "\op\()2 v0.8h, v2.4s, #5"
    lanes \op\()_2s, "\op v0.2s, v2.2d, #32"
    lanes \op\()2_4s, "\op\()2 v0.4s, v2.2d, #9"
.endr
.irp op, sshll, ushll
    lanes \op\()_8b, "\op v0.8h, v2.8b, #0"
    lanes \op\()2_16b, "\op\()2 v0.8h, v2.16b, #7"
    lanes \op\()_4h, "\op v0.4s, v2.4h, #3"
    lanes \op\()2_8h, "\op\()2 v0.4s, v2.8h, #0"
    lanes \op\()_2s, "\op v0.2d, v2.2s, #0"
    lanes \op\()2_4s, "\op\()2 v0.2d, v2.4s, #31"
.endr
lanes shll_8b, "shll v0.8h, v2.8b, #8"
lanes shll2_8h, "shll2 v0.4s, v2.8h, #16"
lanes shll_2s, "shll v0.2d, v2.2s, #32"

.irp op, saddlp, uaddlp, sadalp, uadalp
    lanes \op\()_8b, "\op v0.4h, v2.8b"
    lanes \op\()_16b, "\op v0.8h, v2.16b"
    lanes \op\()_4h, "\op v0.2s, v2.4h"
    lanes \op\()_8h, "\op v0.4s, v2.8h"
    lanes \op\()_2s, "\op v0.1d, v2.2s"
    lanes \op\()_4s, "\op v0.2d, v2.4s"
.endr
.irp op, addv, smaxv, sminv, umaxv, uminv
    lanes \op\()_8b, "\op b0, v2.8b"
    lanes \op\()_16b, "\op b0, v2.16b"
    lanes \op\()_4h, "\op h0, v2.4h"
    lanes \op\()_8h, "\op h0, v2.8h"
    lanes \op\()_4s, "\op s0, v2.4s"
.endr
.irp op, saddlv, uaddlv
    lanes \op\()_8b, "\op h0, v2.8b"
    lanes \op\()_16b, "\op h0, v2.16b"
    lanes \op\()_4h, "\op s0, v2.4h"
    lanes \op\()_8h, "\op s0, v2.8h"
    lanes \op\()_4s, "\op d0, v2.4s"
.endr

/* One element as the second operand. */
.irp op, mul, mla, mls, sqdmulh, sqrdmulh, sqrdmlah, sqrdmlsh
    lanes \op\()_4h_lane, "\op v0.4h, v1.4h, v2.h[2]"
    lanes \op\()_8h_lane, "\op v0.8h, v1.8h, v2.h[7]"
    lanes \op\()_2s_lane, "\op v0.2s, v1.2s, v2.s[1]"
    lanes \op\()_4s_lane, "\op v0.4s, v1.4s, v2.s[2]"
.endr
.irp op, smull, umull, smlal, umlal, smlsl, umlsl, sqdmull, sqdmlal, sqdmlsl
    lanes \op\()_4h_lane, "\op v0.4s, v1.4h, v2.h[5]"
    lanes \op\()2_8h_lane, "\op\()2 v0.4s, v1.8h, v2.h[0]"
    lanes \op\()_2s_lane, "\op v0.2d, v1.2s, v2.s[3]"
    lanes \op\()2_4s_lane, "\op\()2 v0.2d, v1.4s, v2.s[0]"
.endr
.irp op, sdot, udot
    lanes \op\()_2s, "\op v0.2s, v1.8b, v2.8b"
    lanes \op\()_4s, "\op v0.4s, v1.16b, v2.16b"
    lanes \op\()_4s_lane, "\op v0.4s, v1.16b, v2.4b[3]"
.endr

/* Moves of elements. */
lanes ext_8b, "ext v0.8b, v1.8b, v2.8b, #3"
lanes ext_16b_5, "ext v0.16b, v1.16b, v2.16b, #5"
lanes ext_16b_8, "ext v0.16b, v1.16b, v2.16b, #8"
lanes ext_16b_11, "ext v0.16b, v0.16b, v2.16b, #11"
lanes tbl1_8b, "tbl v0.8b, {v1.16b}, v2.8b"
lanes tbl1_16b, "tbl v0.16b, {v1.16b}, v0.16b"
lanes tbl2_16b, "movi v3.16b, #31", "and v3.16b, v2.16b, v3.16b", "tbl v0.16b, {v0.16b, v1.16b}, v3.16b"
lanes tbl3_16b, "movi v3.16b, #63", "and v3.16b, v3.16b, v2.16b", "tbl v0.16b, {v0.16b, v1.16b, v2.16b}, v3.16b"
lanes tbx1_16b, "movi v3.16b, #31", "and v3.16b, v2.16b, v3.16b", "tbx v0.16b, {v1.16b}, v3.16b"
lanes tbx4_8b, "movi v4.16b, #127", "and v4.16b, v4.16b, v2.16b", "tbx v0.8b, {v0.16b, v1.16b, v2.16b, v3.16b}, v4.8b"
lanes ins_b, "mov v0.b[13], v2.b[2]"
lanes ins_h, "mov v0.h[1], v2.h[6]"
lanes ins_s, "mov v0.s[3], v2.s[1]"
lanes ins_d, "mov v0.d[0], v2.d[1]"
lanes dup_b, "dup v0.16b, v2.b[9]"
lanes dup_h, "dup v0.4h, v2.h[3]"
lanes dup_s, "dup v0.4s, v2.s[2]"

/* Scalar forms. */
.macro scalar op, r
    lanes \op\()_scalar_\r, "\op \r\()0, \r\()1, \r\()2"
.endm
.irp op, sqadd, uqadd, sqsub, uqsub, sqshl, uqshl, sqrshl, uqrshl
    scalar \op, b
    scalar \op, h
    scalar \op, s
    scalar \op, d
.endr
.irp op, cmeq, cmgt, cmge, cmhi, cmhs, cmtst, sshl, ushl, srshl, urshl
    lanes \op\()_scalar_d, "\op d0, d1, d2"
.endr
.irp op, cmeq, cmgt, cmge, cmle, cmlt
    lanes \op\()z_scalar_d, "\op d0, d2, #0"
.endr
lanes abs_scalar_d, "abs d0, d2"
lanes neg_scalar_d, "neg d0, d2"
lanes sqxtn_scalar_b, "sqxtn b0, h2"
lanes uqxtn_scalar_h, "uqxtn h0, s2"
lanes sqxtun_scalar_s, "sqxtun s0, d2"
lanes sqshrn_scalar_h, "sqshrn h0, s2, #5"
lanes sqdmulh_scalar_h, "sqdmulh h0, h1, h2"
lanes sqrdmulh_scalar_s, "sqrdmulh s0, s1, v2.s[2]"
lanes sqdmull_scalar_h, "sqdmull s0, h1, h2"
lanes sqdmlal_scalar_s, "sqdmlal d0, s1, v2.s[1]"
lanes sli_scalar_d, "sli d0, d2, #7"
lanes sri_scalar_d, "sri d0, d2, #7"
lanes addp_scalar_d, "addp d0, v2.2d"

/* Numbers. */
.macro real name, type, bits, insn:vararg
begin \name\()_\type
    load
    numbers \type, \bits
    .irp code, \insn
    \code
    .endr
    clean \type
    fold
end \name\()_\type
.endm
.macro reals op, operands
    real \op, 4s, 13, "\op v0.4s, v1.4s, v2.4s"
    real \op, 2d, 33, "\op v0.2d, v1.2d, v2.2d"
.endm
.macro real2 op
    real \op, 4s, 13, "\op v0.4s, v2.4s"
    real \op, 2d, 33, "\op v0.2d, v2.2d"
.endm
.irp op, fadd, fsub, fmul, fdiv, fmla, fmls, fabd, fmax, fmin, fmaxnm, fminnm, fmulx, faddp, fmaxp, fminp, fmaxnmp, fminnmp, fcmeq, fcmgt, fcmge, facgt, facge, frecps, frsqrts
    reals \op
.endr
.irp op, fabs, fneg, fsqrt, frintn, frintm, frintp, frintz, frinta, frintx, frinti, fcvtzs, fcvtzu, fcvtns, fcvtnu, fcvtms, fcvtmu, fcvtps, fcvtpu, fcvtas, fcvtau
    real2 \op
.endr
.irp op, fcmeq, fcmgt, fcmge, fcmle, fcmlt
    real \op\()z, 4s, 13, "\op v0.4s, v2.4s, #0.0"
    real \op\()z, 2d, 33, "\op v0.2d, v2.2d, #0.0"
.endr
.irp op, fmul, fmla, fmls, fmulx
    real \op\()_lane, 4s, 13, "\op v0.4s, v1.4s, v2.s[3]"
    real \op\()_lane, 2d, 33, "\op v0.2d, v1.2d, v2.d[1]"
    real \op\()_scalar_lane, 4s, 13, "\op s0, s1, v2.s[1]"
    real \op\()_scalar_lane, 2d, 33, "\op d0, d1, v2.d[1]"
.endr
.irp op, faddp, fmaxp, fminp, fmaxnmp, fminnmp
    real \op\()_scalar, 4s, 13, "\op s0, v2.2s"
    real \op\()_scalar, 2d, 33, "\op d0, v2.2d"
.endr
.irp op, fmaxv, fminv, fmaxnmv, fminnmv
    real \op, 4s, 13, "\op s0, v2.4s"
.endr
.irp op, fabd, fmax, fmin, fmaxnm, fminnm, fcmeq, fcmgt, fcmge, facgt, facge, fmulx
    real \op\()_scalar, 4s, 13, "\op s0, s1, s2"
    real \op\()_scalar, 2d, 33, "\op d0, d1, d2"
.endr
.irp op, fcvtzs, fcvtzu, fcvtns, fcvtmu, fcvtps, fcvtas, frintn, frintx, frinti
    real \op\()_scalar, 4s, 13, "\op s0, s2"
    real \op\()_scalar, 2d, 33, "\op d0, d2"
.endr
real fcvtl, 4s, 13, "fcvtl v0.2d, v2.2s"
real fcvtl2, 4s, 13, "fcvtl2 v0.2d, v2.4s"
real fcvtn, 2d, 33, "fcvtn v0.2s, v2.2d"
real fcvtn2, 2d, 33, "fcvtn2 v0.4s, v2.2d"
real fcvtn_half, 4s, 25, "fcvtn v0.4h, v2.4s"
real fcvtl_half, 4s, 25, "fcvtn v1.4h, v2.4s", "fcvtl v0.4s, v1.4h"
real fcvtzs_fixed, 4s, 20, "fcvtzs v0.4s, v2.4s, #5"
real fcvtzu_fixed, 2d, 40, "fcvtzu v0.2d, v2.2d, #9"
real fcvtzs_general, 2d, 40, "fcvtzs w9, d2, #7", "fcvtzu x10, d2, #11", "fmov d0, x9", "mov v0.d[1], x10"
real fcvtns_general, 4s, 13, "fcvtns w9, s2", "fcvtnu x10, s2", "fmov d0, x9", "mov v0.d[1], x10"
lanes scvtf_4s, "scvtf v0.4s, v2.4s"
lanes ucvtf_4s, "ucvtf v0.4s, v2.4s"
lanes scvtf_2d, "scvtf v0.2d, v2.2d"
lanes ucvtf_2d, "ucvtf v0.2d, v2.2d"
lanes scvtf_fixed_4s, "scvtf v0.4s, v2.4s, #3"
lanes ucvtf_fixed_2d, "ucvtf v0.2d, v2.2d, #64"
lanes scvtf_fixed_w, "scvtf s0, w1, #5"
lanes ucvtf_fixed_x, "ucvtf d0, x1, #64"
lanes ucvtf_fixed_w, "ucvtf d0, w1, #1"

/* Memory. */
.macro memory name, insn:vararg
begin \name
    sub sp, sp, #96
    load
    stp q0, q1, [sp]
    stp q2, q3, [sp, #32]
    stp q3, q0, [sp, #64]
    mov x11, sp
    .irp code, \insn
    \code
    .endr
    eor v0.16b, v0.16b, v1.16b
    rev64 v2.8h, v2.8h
    eor v0.16b, v0.16b, v2.16b
    ext v3.16b, v3.16b, v3.16b, #3
    eor v0.16b, v0.16b, v3.16b
    ldp q4, q5, [sp]
    ldp q6, q7, [sp, #32]
    ext v5.16b, v5.16b, v5.16b, #1
    eor v0.16b, v0.16b, v4.16b
    eor v0.16b, v0.16b, v5.16b
    ext v6.16b, v6.16b, v6.16b, #2
    eor v0.16b, v0.16b, v6.16b
    ext v7.16b, v7.16b, v7.16b, #5
    eor v0.16b, v0.16b, v7.16b
    add sp, sp, #96
    fold
end \name
.endm
.irp t, 8b, 16b, 4h, 8h, 2s, 4s
    memory ld2_\t, "ld2 {v0.\t, v1.\t}, [x11]"
    memory ld3_\t, "ld3 {v0.\t, v1.\t, v2.\t}, [x11]"
    memory ld4_\t, "ld4 {v0.\t, v1.\t, v2.\t, v3.\t}, [x11]"
    memory st2_\t, "st2 {v0.\t, v1.\t}, [x11]"
    memory st3_\t, "st3 {v0.\t, v1.\t, v2.\t}, [x11]"
    memory st4_\t, "st4 {v0.\t, v1.\t, v2.\t, v3.\t}, [x11]"
.endr
memory ld2_2d, "ld2 {v0.2d, v1.2d}, [x11], #32"
memory ld4_2d, "ld4 {v0.2d, v1.2d, v2.2d, v3.2d}, [x11], #64"
memory st3_2d, "st3 {v0.2d, v1.2d, v2.2d}, [x11], #48"
memory ld1_b, "ld1 {v0.b}[11], [x11]"
memory ld1_h, "add x11, x11, #6", "ld1 {v1.h}[2], [x11], #2", "ld1 {v1.h}[7], [x11]"
memory ld1_s, "add x11, x11, #4", "ld1 {v1.s}[3], [x11]"
memory ld1_d, "add x11, x11, #40", "ld1 {v1.d}[1], [x11]"
memory st1_b, "add x11, x11, #9", "st1 {v2.b}[14], [x11]"
memory st1_s, "add x11, x11, #20", "st1 {v2.s}[2], [x11], #4", "st1 {v2.d}[1], [x11]"
memory ld2_h_single, "ld2 {v1.h, v2.h}[5], [x11]"
memory st3_b_single, "add x11, x11, #1", "st3 {v1.b, v2.b, v3.b}[6], [x11]"
memory ld1r_8b, "add x11, x11, #3", "ld1r {v0.8b}, [x11]"
memory ld1r_4s, "add x11, x11, #12", "ld1r {v1.4s}, [x11]"
memory ld2r_8h, "add x11, x11, #18", "ld2r {v1.8h, v2.8h}, [x11]"
memory ld1r_2d, "add x11, x11, #24", "ld1r {v2.2d}, [x11]"
memory ldr_b, "ldr b1, [x11, #13]", "str b2, [x11, #30]"
memory ldr_h, "ldr h1, [x11, #14]", "str h2, [x11, #30]"
memory ldur_h, "ldur h1, [x11, #17]", "stur b1, [x11, #33]"

/* Cryptography and checksums. */
.macro plain name, insn
begin \name
    \insn
end \name
.endm
.irp size, b, h, w
    plain crc32\size, "crc32\size w0, w0, w1"
    plain crc32c\size, "crc32c\size w0, w0, w1"
.endr
plain crc32x, "crc32x w0, w0, x1"
plain crc32cx, "crc32cx w0, w0, x1"

/* Typical loops of a vectorizing compiler. */
begin sum_bytes
    sub sp, sp, #64
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    stp x1, x3, [sp, #32]
    stp x0, x2, [sp, #48]
    mov x9, sp
    movi v2.2d, #0
    mov x10, #4
1:  ldr q0, [x9], #16
    subs x10, x10, #1
    uaddlp v0.8h, v0.16b
    uadalp v2.4s, v0.8h
    b.ne 1b
    addv s2, v2.4s
    fmov w0, s2
    add sp, sp, #64
end sum_bytes

begin find_byte
    sub sp, sp, #32
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    mov x9, #0
    movi v1.16b, #0x55
1:  ldr q0, [sp, x9]
    cmeq v0.16b, v0.16b, v1.16b
    shrn v0.8b, v0.8h, #4
    fmov x10, d0
    cbnz x10, 2f
    add x9, x9, #16
    cmp x9, #32
    b.ne 1b
    mov x0, #-1
    b 3f
2:  rbit x10, x10
    clz x10, x10
    add x0, x9, x10, lsr #2
3:  add sp, sp, #32
end find_byte

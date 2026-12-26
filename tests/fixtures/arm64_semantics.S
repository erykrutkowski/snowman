/* Each function takes X0-X3 and returns X0. QEMU supplies the reference
 * results; see semantics.py. */
.arch armv8.5-a+lse+rcpc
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

/* Fold every condition code into the result. */
.macro flags
    cset x9, mi
    cset x10, eq
    orr x9, x9, x10, lsl #1
    cset x10, cs
    orr x9, x9, x10, lsl #2
    cset x10, vs
    orr x9, x9, x10, lsl #3
    cset x10, lt
    orr x9, x9, x10, lsl #4
    cset x10, le
    orr x9, x9, x10, lsl #5
    cset x10, ls
    orr x9, x9, x10, lsl #6
    eor x0, x0, x9, lsl #8
.endm

/* One instruction. */
.macro plain name, insn:vararg
begin \name
    \insn
end \name
.endm

/* One instruction that also writes the flags. */
.macro flagged name, insn:vararg
begin \name
    cmp x0, #1
    \insn
    flags
end \name
.endm

/* One vector instruction. V0 = {x0, x1}, V1 = {x2, x3}, V2 = {x1, x2}.
 * The result covers both halves of V0. */
.macro vector name, insn:vararg
begin \name
    fmov d0, x0
    mov v0.d[1], x1
    fmov d1, x2
    mov v1.d[1], x3
    fmov d2, x1
    mov v2.d[1], x2
    \insn
    fmov x0, d0
    umov x1, v0.d[1]
    eor x0, x0, x1, ror #13
end \name
.endm

/* Atomic operation on a stack slot that initially contains X1. */
.macro atomic name, insn:vararg
begin \name
    str x1, [sp, #-16]!
    mov x4, x2
    mov x5, x0
    \insn
    ldr x6, [sp], #16
    eor x0, x5, x6, ror #7
    eor x0, x0, x4, ror #3
end \name
.endm

plain add_shifted, add x0, x1, x2, lsl #7
plain sub_word_asr, sub w0, w1, w2, asr #3
plain add_uxtb, add x0, x1, w2, uxtb #2
plain add_sxth, add x0, x1, w2, sxth #1
plain add_sxtw, add x0, x1, w2, sxtw #3
plain sub_uxtw, sub x0, x1, w2, uxtw
flagged adds_x, adds x0, x1, x2
flagged adds_w, adds w0, w1, w2
flagged subs_x, subs x0, x1, x2
flagged subs_w, subs w0, w1, w2
flagged subs_zero, subs x0, x1, #0
flagged adds_zero, adds w0, w1, #0
flagged cmn_imm, cmn x1, #200
flagged cmn_word, cmn w1, #1
flagged ands_x, ands x0, x1, x2
flagged bics_w, bics w0, w1, w2, ror #5
flagged tst_imm, tst x1, #0xff00ff00ff00ff00
flagged adcs_x, adcs x0, x1, x2
flagged adcs_w, adcs w0, w1, w2
flagged sbcs_x, sbcs x0, x1, x2
flagged sbcs_w, sbcs w0, w1, w2
flagged ngcs_x, ngcs x0, x1
flagged adc_x, adc x0, x1, x2
flagged sbc_w, sbc w0, w1, w2
flagged ccmp_reg, ccmp x1, x2, #5, hi
flagged ccmp_imm, ccmp w1, #7, #10, eq
flagged ccmn_reg, ccmn x1, x2, #3, lt
flagged ccmn_imm, ccmn w1, #1, #12, ge
flagged csel_x, csel x0, x1, x2, ls
flagged csinc_w, csinc w0, w1, w2, gt
flagged csinv_x, csinv x0, x1, x2, vs
flagged csneg_w, csneg w0, w1, w2, pl
flagged csetm_x, csetm x0, le
plain orn_x, orn x0, x1, x2, lsr #9
plain eon_w, eon w0, w1, w2, lsl #31
plain eor_imm, eor x0, x1, #0x7ffffffffffffffe
plain ubfx_x, ubfx x0, x1, #17, #20
plain sbfx_w, sbfx w0, w1, #3, #11
plain ubfiz_x, ubfiz x0, x1, #40, #13
plain sbfiz_x, sbfiz x0, x1, #5, #32
plain bfi_x, bfi x0, x1, #21, #17
plain bfxil_w, bfxil w0, w1, #7, #9
plain extr_x, extr x0, x1, x2, #23
plain ror_w, ror w0, w1, #11
plain lslv_x, lsl x0, x1, x2
plain asrv_w, asr w0, w1, w2
plain rorv_x, ror x0, x1, x2
plain madd_x, madd x0, x1, x2, x3
plain msub_w, msub w0, w1, w2, w3
plain smaddl, smaddl x0, w1, w2, x3
plain umsubl, umsubl x0, w1, w2, x3
plain smulh_x, smulh x0, x1, x2
plain umulh_x, umulh x0, x1, x2
plain sdiv_x, sdiv x0, x1, x2
plain sdiv_w, sdiv w0, w1, w2
plain udiv_x, udiv x0, x1, x2
plain rbit_x, rbit x0, x1
plain rev16_x, rev16 x0, x1
plain rev32_x, rev32 x0, x1
plain rev_w, rev w0, w1
plain clz_x, clz x0, x1
plain cls_w, cls w0, w1

vector movi_zero, movi v0.2d, #0
vector movi_word, movi v0.4s, #0x5a, lsl #16
vector movi_msl, movi v0.2s, #0x5a, msl #8
vector movi_half, movi v0.8h, #0x81, lsl #8
vector movi_byte, movi v0.16b, #0x93
vector movi_mask, movi v0.2d, #0xff00ffff0000ff00
vector mvni_word, mvni v0.4s, #0x7f, lsl #24
vector mvni_msl, mvni v0.4s, #0x7f, msl #16
vector orr_imm, orr v0.4s, #0x81, lsl #8
vector bic_imm, bic v0.8h, #0xf0
vector fmov_word, fmov v0.4s, #-0.5
vector fmov_long, fmov v0.2d, #3.0
vector mov_full, mov v0.16b, v1.16b
vector mov_half, mov v0.8b, v1.8b
vector and_v, and v0.16b, v1.16b, v2.16b
vector bic_v, bic v0.16b, v1.16b, v2.16b
vector orr_v, orr v0.8b, v1.8b, v2.8b
vector orn_v, orn v0.16b, v1.16b, v2.16b
vector eor_v, eor v0.16b, v0.16b, v2.16b
vector eor_same, eor v0.16b, v1.16b, v1.16b
vector bsl_v, bsl v0.16b, v1.16b, v2.16b
vector bit_v, bit v0.16b, v1.16b, v2.16b
vector bif_v, bif v0.16b, v1.16b, v2.16b
vector not_v, not v0.16b, v1.16b
vector add_2d, add v0.2d, v1.2d, v2.2d
vector sub_2d, sub v0.2d, v1.2d, v2.2d
vector dup_byte, dup v0.16b, w2
vector dup_half, dup v0.4h, w2
vector dup_word, dup v0.4s, w2
vector dup_long, dup v0.2d, x2
vector dup_lane_b, dup v0.16b, v1.b[11]
vector dup_lane_h, dup v0.8h, v1.h[2]
vector dup_lane_s, dup v0.2s, v1.s[3]
vector dup_lane_d, dup v0.2d, v1.d[1]
vector dup_scalar_s, mov s0, v1.s[2]
vector dup_scalar_d, mov d0, v1.d[1]
vector ins_byte, mov v0.b[9], w2
vector ins_half, mov v0.h[1], w2
vector ins_word, mov v0.s[3], w2
vector ins_long, mov v0.d[0], x2
vector ins_elem_b, mov v0.b[2], v1.b[13]
vector ins_elem_h, mov v0.h[6], v1.h[1]
vector ins_elem_s, mov v0.s[0], v1.s[3]
vector ins_elem_d, mov v0.d[1], v1.d[0]
/* Bits 32 to 63 have no defined value after a write to an S register. */
.macro clears
    fmov s0, s1
    fmov w0, s0
    fmov d0, x0
.endm
vector scalar_clears, clears
vector double_clears, fmov d0, d1

.macro lane name, insn:vararg
begin \name
    fmov d1, x1
    mov v1.d[1], x2
    \insn
end \name
.endm
lane umov_b, umov w0, v1.b[13]
lane umov_h, umov w0, v1.h[2]
lane umov_s, umov w0, v1.s[3]
lane smov_b, smov w0, v1.b[9]
lane smov_h, smov x0, v1.h[5]
lane smov_s, smov x0, v1.s[1]

begin quad_pair
    sub sp, sp, #64
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    ldp q0, q1, [sp]
    stp q1, q0, [sp, #32]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    add sp, sp, #64
    eor x0, x4, x5, ror #5
    eor x0, x0, x6, ror #11
    eor x0, x0, x7, ror #17
end quad_pair

begin quad_modes
    sub sp, sp, #64
    stp x0, x1, [sp, #16]
    add x9, sp, #16
    ldr q0, [x9], #16
    str q0, [x9, #16]!
    ldur q2, [x9]
    mov x10, #1
    str q2, [sp, x10, lsl #4]
    ldp x4, x5, [sp, #16]
    mov x11, sp
    sub x9, x9, x11
    add sp, sp, #64
    eor x0, x4, x5, ror #5
    add x0, x0, x9
end quad_modes

begin ld1_two
    sub sp, sp, #64
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    mov x9, sp
    ld1 {v0.16b, v1.16b}, [x9], #32
    st1 {v1.2d}, [x9], #16
    st1 {v0.8b}, [x9]
    ldp x4, x5, [sp, #32]
    ldr x6, [sp, #48]
    mov x11, sp
    sub x9, x9, x11
    add sp, sp, #64
    eor x0, x4, x5, ror #5
    eor x0, x0, x6, ror #11
    add x0, x0, x9
end ld1_two

atomic ldar_x, ldar x5, [sp]
atomic ldarb_w, ldarb w5, [sp]
atomic ldapr_w, ldapr w5, [sp]
atomic ldaprh_w, ldaprh w5, [sp]
atomic stlr_x, stlr x0, [sp]
atomic stlrh_w, stlrh w0, [sp]
atomic ldadd_x, ldadd x4, x5, [sp]
atomic ldaddal_w, ldaddal w4, w5, [sp]
atomic ldaddb_w, ldaddb w4, w5, [sp]
atomic ldclr_x, ldclra x4, x5, [sp]
atomic ldeor_x, ldeorl x4, x5, [sp]
atomic ldset_h, ldseth w4, w5, [sp]
atomic stadd_x, stadd x4, [sp]
atomic swp_x, swpal x4, x5, [sp]
atomic swp_alias, swp x4, x4, [sp]
atomic swp_b, swpb w4, w5, [sp]
atomic cas_x, casal x4, x5, [sp]
atomic cas_w, cas w4, w5, [sp]
atomic cas_b, casb w4, w5, [sp]

begin cas_equal
    str x1, [sp, #-16]!
    mov x4, x1
    casal x4, x2, [sp]
    ldr x0, [sp], #16
    add x0, x0, x4
end cas_equal

begin exclusive_add
    str x1, [sp, #-16]!
1:  ldaxr x4, [sp]
    add x4, x4, x2
    stlxr w5, x4, [sp]
    cbnz w5, 1b
    dmb ish
    ldr x0, [sp], #16
    add x0, x0, w5, uxtw
end exclusive_add

begin exclusive_byte
    str x1, [sp, #-16]!
1:  ldxrb w4, [sp]
    eor w4, w4, w2
    stxrb w5, w4, [sp]
    cbnz w5, 1b
    ldr x0, [sp], #16
    add x0, x0, x4
end exclusive_byte

begin exclusive_pair
    stp x1, x2, [sp, #-16]!
1:  ldaxp x4, x5, [sp]
    add x4, x4, x3
    stlxp w6, x5, x4, [sp]
    cbnz w6, 1b
    ldp x7, x8, [sp], #16
    eor x0, x7, x8, ror #9
end exclusive_pair

begin exclusive_compare
    str x1, [sp, #-16]!
1:  ldaxr x4, [sp]
    cmp x4, x2
    b.ne 2f
    stxr w5, x3, [sp]
    cbnz w5, 1b
    b 3f
2:  clrex
3:  ldr x0, [sp], #16
    add x0, x0, x4
end exclusive_compare

begin hints
    prfm pldl1keep, [x0]
    yield
    dsb sy
    isb
    add x0, x0, x1
end hints

/* XPACLRI removes the signature from X30. This address has none. */
begin strip_signature
    mov x5, x30
    and x30, x1, #0xffffffff
    hint #7
    add x0, x30, x0
    mov x30, x5
end strip_signature

.macro float name, insn:vararg
begin \name
    scvtf d0, w0
    scvtf d1, w1
    scvtf d2, w2
    \insn
    fmov x0, d0
end \name
.endm
float fadd_d, fadd d0, d1, d2
float fmsub_d, fmsub d0, d1, d2, d0
float fnmul_d, fnmul d0, d1, d2
float fcvtzs_d, fcvtzs x0, d1
.macro round_trip
    fcvt s0, d1
    fcvt d0, s0
.endm
float float_single, round_trip
begin fcmp_d
    scvtf d1, x1
    scvtf d2, x2
    fcmp d1, d2
    flags
end fcmp_d

// Results of 128 bits use X0 and X1.
begin split_pair
    eor x2, x0, x1, lsl #3
    add x0, x0, x1
    mov x1, x2
end split_pair

.macro caller name, target, insn
begin \name
    stp x29, x30, [sp, #-16]!
    bl \target
    \insn
    ldp x29, x30, [sp], #16
end \name
.endm
caller upper_word, split_pair, "mov x0, x1"
caller both_words, split_pair, "eor x0, x0, x1, ror #7"
caller lower_word, split_pair, "add x0, x0, #1"
caller pass_pair, split_pair
caller upper_of_passed, pass_pair, "mvn x0, x1"

// LLVM moves repeated code out of functions at -Oz. It ignores the calling
// convention and works on the registers and the frame of its callers.
.macro moved name, first, second
.type \name, %function
\name:
    \first
    \second
    ret
.size \name, .-\name
.endm
moved moved_sum, "add x9, x9, x10, lsl #2", "eor x19, x19, x9"
moved moved_alloc, "sub sp, sp, #32", "stp x0, x1, [sp, #8]"
moved moved_free, "ldr x11, [sp, #16]", "add sp, sp, #32"

begin outlined
    stp x19, x30, [sp, #-16]!
    mov x9, x0
    mov x10, x1
    mov x19, x2
    bl moved_sum
    bl moved_alloc
    bl moved_free
    eor x0, x19, x9, ror #3
    add x0, x0, x11, lsl #1
    ldp x19, x30, [sp], #16
end outlined

// The moved code can also select a value, and return flags.
.type moved_limit, %function
moved_limit:
    fcmp d0, d8
    fcsel d0, d0, d8, mi
    fcmp d0, d9
    ret
.size moved_limit, .-moved_limit
.type moved_test, %function
moved_test:
    fcmp d0, d1
    fcsel d0, d1, d0, mi
    fcmp d0, d2
    ret
.size moved_test, .-moved_test

begin outlined_select
    stp x29, x30, [sp, #-32]!
    stp d8, d9, [sp, #16]
    scvtf d0, w0
    scvtf d8, w1
    scvtf d9, w2
    bl moved_limit
    cset w9, gt
    fneg d0, d0
    bl moved_limit
    cinc w9, w9, mi
    fcvtzs x0, d0
    add x0, x9, x0, lsl #2
    ldp d8, d9, [sp, #16]
    ldp x29, x30, [sp], #32
end outlined_select
begin outlined_flags
    str x30, [sp, #-16]!
    scvtf d0, w0
    scvtf d1, w1
    scvtf d2, w2
    bl moved_test
    fcsel d2, d1, d0, gt
    bl moved_test
    cset w0, eq
    fcvtzs x1, d2
    add x0, x0, x1, lsl #1
    ldr x30, [sp], #16
end outlined_flags

// GCC keeps arguments in place if it knows that the callee ignores them.
begin simple_leaf
    add x0, x0, x0, lsl #1
end simple_leaf
begin surviving
    stp x29, x30, [sp, #-16]!
    bl simple_leaf
    eor x0, x0, x3, lsl #2
    sub x0, x0, x1
    ldp x29, x30, [sp], #16
end surviving

// LLVM saves the flags in a register when it needs them again.
begin saved_flags
    cmp x0, x1
    mrs x9, nzcv
    cmp w2, w3
    csel x10, x0, x2, lt
    msr nzcv, x9
    csel x11, x1, x3, hi
    cset w12, vs
    add x0, x10, x11, lsl #3
    adc x0, x0, x12
    eor x0, x0, x9, lsr #28
end saved_flags
begin flags_from_integer
    lsl x9, x0, #28
    msr nzcv, x9
    csinv x0, x1, x2, le
    cinc x0, x0, ls
    cneg x0, x0, mi
    msr nzcv, xzr
    cinc x0, x0, cc
end flags_from_integer

.section .note.GNU-stack,"",%progbits

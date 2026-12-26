/* Each function takes R0-R3 and returns R0. The same source is assembled as
 * A32 and T32. QEMU supplies the reference results; see semantics.py. */
.syntax unified
.arch armv7-a
.arch_extension idiv
.fpu neon
#ifdef __thumb__
.thumb
#else
.arm
#endif
.text

.macro begin name
.global \name
.type \name, %function
\name:
.endm

.macro end name
    bx lr
.size \name, .-\name
.endm

/* Give C and V an input-dependent value. */
.macro seed reg
    cmp \reg, #1
.endm

/* Fold every condition code into the result. */
.macro flags
    mov r12, #0
    it mi
    orrmi r12, r12, #0x100
    it eq
    orreq r12, r12, #0x200
    it cs
    orrcs r12, r12, #0x400
    it vs
    orrvs r12, r12, #0x800
    it lt
    orrlt r12, r12, #0x1000
    it le
    orrle r12, r12, #0x2000
    it ls
    orrls r12, r12, #0x4000
    eor r0, r0, r12
.endm

/* An immediate shift, plain and with flags. */
.macro shift name, insn:vararg
begin \name
    seed r0
    \insn
    flags
end \name
.endm

shift lsls_imm, lsls r0, r1, #5
shift lsrs_imm, lsrs r0, r1, #7
shift lsrs_32, lsrs r0, r1, #32
shift asrs_imm, asrs r0, r1, #9
shift asrs_32, asrs r0, r1, #32
shift rors_imm, rors r0, r1, #3
shift lsl_plain, lsl r0, r1, #31
shift lsr_32_plain, lsr r0, r1, #32
shift asr_32_plain, asr r0, r1, #32
shift rrx_plain, rrx r0, r1
shift rrxs_flags, rrxs r0, r1
shift rrxs_same, rrxs r0, r0
shift lsls_reg, lsls r0, r1, r2
shift lsrs_reg, lsrs r0, r1, r2
shift asrs_reg, asrs r0, r1, r2
shift rors_reg, rors r0, r1, r2
shift lsls_alias, lsls r0, r1, r0
shift rors_alias, rors r0, r0, r1

/* Operands that pass through the barrel shifter. */
shift add_lsl, add r0, r1, r2, lsl #4
shift adds_lsr, adds r0, r1, r2, lsr #32
shift subs_asr, subs r0, r1, r2, asr #32
shift adds_rrx, adds r0, r1, r2, rrx
shift sub_ror, sub r0, r1, r2, ror #11
shift adc_lsl, adc r0, r1, r2, lsl #1
shift adcs_rrx, adcs r0, r1, r2, rrx
shift sbcs_asr, sbcs r0, r1, r2, asr #3
shift sbcs_plain, sbcs r0, r1, r2
shift rsbs_imm, rsbs r0, r1, #0
shift rsbs_lsl, rsbs r0, r1, r2, lsl #3
shift cmp_lsl, cmp r1, r2, lsl #2
shift cmn_ror, cmn r1, r2, ror #5
shift ands_lsl, ands r0, r1, r2, lsl #4
shift ands_ror, ands r0, r1, r2, ror #1
shift ands_rrx, ands r0, r1, r2, rrx
shift ands_plain, ands r0, r1, r2
shift ands_same, ands r0, r0, r1
shift bics_lsr, bics r0, r1, r2, lsr #32
shift bics_imm, bics r0, r1, #0x3fc00
shift orrs_asr, orrs r0, r1, r2, asr #32
shift orr_plain, orr r0, r1, r2, asr #8
shift eors_ror, eors r0, r1, r2, ror #31
shift eors_imm, eors r0, r1, #0xc0000000
shift eors_low, eors r0, r1, #0xff
shift movs_high, movs r0, #0x80000000
shift movs_low, movs r0, #0x7f
shift mvns_plain, mvns r0, r1
shift mvns_lsl, mvns r0, r1, lsl #1
shift mvns_imm, mvns r0, #0x3fc00
shift tst_lsl, tst r1, r2, lsl #7
shift tst_imm, tst r1, #0x80000000
shift tst_rrx, tst r1, r2, rrx
shift teq_plain, teq r1, r2
shift teq_ror, teq r1, r2, ror #4
shift teq_imm, teq r1, #0xff000000
shift muls_flags, muls r0, r1, r0

#ifndef __thumb__
/* A32 shifts most operands by a register too. */
shift adds_lsl_reg, adds r0, r1, r2, lsl r0
shift add_lsr_reg, add r0, r1, r2, lsr r0
shift subs_asr_reg, subs r0, r1, r2, asr r0
shift sub_ror_reg, sub r0, r1, r2, ror r0
shift ands_lsl_reg, ands r0, r1, r2, lsl r0
shift orrs_lsr_reg, orrs r0, r1, r2, lsr r0
shift eors_asr_reg, eors r0, r1, r2, asr r0
shift bics_ror_reg, bics r0, r1, r2, ror r0
shift mvns_lsl_reg, mvns r0, r1, lsl r2
shift tst_ror_reg, tst r1, r2, ror r0
shift teq_lsr_reg, teq r1, r2, lsr r0
shift cmp_asr_reg, cmp r1, r2, asr r0
shift adcs_lsl_reg, adcs r0, r1, r2, lsl r0
shift rscs_plain, rscs r0, r1, r2
shift rscs_rrx, rscs r0, r1, r2, rrx
shift mlas_flags, mlas r0, r1, r2, r0
shift umulls_flags, umulls r0, r1, r2, r1
shift smlals_flags, smlals r0, r1, r2, r1
#else
shift orns_lsl, orns r0, r1, r2, lsl #3
shift orn_plain, orn r0, r1, r2
shift orns_imm, orns r0, r1, #0x3fc00
#endif

/* Multiplies. Keep R0 as a parameter even when the operation overwrites it. */
.macro product name, insn:vararg
begin \name
    cmp r0, #3
    \insn
    it eq
    addeq r0, r0, #1
end \name
.endm
.macro product64 name, insn:vararg
begin \name
    cmp r0, #3
    \insn
    eor r0, r0, r1, ror #13
    it eq
    addeq r0, r0, #1
end \name
.endm
product mla_plain, mla r0, r1, r2, r3
product mls_plain, mls r0, r1, r2, r3
product smmul_plain, smmul r0, r1, r2
product smmulr_plain, smmulr r0, r1, r2
product smmla_plain, smmla r0, r1, r2, r3
product smmlar_plain, smmlar r0, r1, r2, r3
product smmls_plain, smmls r0, r1, r2, r3
product smmlsr_plain, smmlsr r0, r1, r2, r3
product smulbb_plain, smulbb r0, r1, r2
product smulbt_plain, smulbt r0, r1, r2
product smultb_plain, smultb r0, r1, r2
product smultt_plain, smultt r0, r1, r2
product smlabb_plain, smlabb r0, r1, r2, r3
product smlabt_plain, smlabt r0, r1, r2, r3
product smlatb_plain, smlatb r0, r1, r2, r3
product smlatt_plain, smlatt r0, r1, r2, r3
product smulwb_plain, smulwb r0, r1, r2
product smulwt_plain, smulwt r0, r1, r2
product smlawb_plain, smlawb r0, r1, r2, r3
product smlawt_plain, smlawt r0, r1, r2, r3
product64 umull_plain, umull r0, r1, r1, r2
product64 smull_plain, smull r1, r0, r1, r2
product64 umull_alias, umull r0, r1, r1, r0
product64 umlal_even, umlal r0, r1, r2, r3
product64 smlal_even, smlal r0, r1, r2, r3
product64 umlal_odd, umlal r1, r0, r2, r3
product64 smlal_odd, smlal r1, r0, r2, r3
product64 umlal_alias, umlal r0, r1, r1, r0
product64 umaal_plain, umaal r0, r1, r2, r3
product64 umaal_odd, umaal r1, r0, r2, r3
product64 smlalbb_plain, smlalbb r0, r1, r2, r3
product64 smlalbt_plain, smlalbt r0, r1, r2, r3
product64 smlaltb_plain, smlaltb r0, r1, r2, r3
product64 smlaltt_plain, smlaltt r0, r1, r2, r3

/* Saturation and packing. */
product ssat_8, ssat r0, #8, r0
product ssat_1, ssat r0, #1, r1
product ssat_32, ssat r0, #32, r1
product ssat_lsl, ssat r0, #16, r1, lsl #3
product ssat_asr, ssat r0, #12, r1, asr #5
product usat_8, usat r0, #8, r0
product usat_0, usat r0, #0, r1
product usat_31, usat r0, #31, r1
product usat_asr, usat r0, #16, r1, asr #15
product qadd_plain, qadd r0, r1, r2
product qsub_plain, qsub r0, r1, r2
product qsub_alias, qsub r0, r1, r0
product pkhbt_plain, pkhbt r0, r1, r2
product pkhbt_lsl, pkhbt r0, r1, r2, lsl #9
product pkhtb_asr, pkhtb r0, r1, r2, asr #7
product pkhtb_32, pkhtb r0, r1, r2, asr #32
product uxtb16_plain, uxtb16 r0, r1

/* Multiple transfers. Read back through a different addressing mode. */
begin stm_ia
    sub sp, sp, #16
    stm sp, {r0, r1, r2, r3}
    ldr r12, [sp, #4]
    ldr r1, [sp, #12]
    ldr r0, [sp]
    sub r0, r0, r12
    eor r0, r0, r1
    add sp, sp, #16
end stm_ia

begin ldm_writeback
    push {r4, r5, r6, r7}
    push {r0, r1, r2, r3}
    mov r7, sp
    ldm r7!, {r4, r5}
    ldm r7, {r6, r7}
    sub r0, r4, r5
    eor r0, r0, r6
    sub r0, r0, r7
    add sp, sp, #16
    pop {r4, r5, r6, r7}
end ldm_writeback

begin ldmdb_epilogue
    push {r4, r11, lr}
    add r11, sp, #8
    sub r4, r1, r0
    eor r0, r4, r2
    sub r0, r0, r3
    ldmdb r11, {r4, r11}
    add sp, sp, #8
    pop {lr}
end ldmdb_epilogue

begin ldmdb_return
    push {r4, r11, lr}
    add r11, sp, #12
    sub r4, r1, r0
    eor r0, r4, r2
    ldmdb r11, {r4, r11, lr}
    add sp, sp, #12
end ldmdb_return

#ifndef __thumb__
begin stm_ib
    sub sp, sp, #20
    stmib sp, {r0, r1, r2, r3}
    add r12, sp, #16
    ldmda r12, {r0, r1}
    ldmib sp, {r2, r3}
    sub r0, r0, r1
    eor r0, r0, r2
    sub r0, r0, r3
    add sp, sp, #20
end stm_ib

begin stm_da
    sub sp, sp, #16
    add r12, sp, #12
    stmda r12!, {r0, r1, r2, r3}
    ldr r0, [r12, #4]
    ldr r1, [r12, #16]
    sub r0, r0, r1
    add sp, sp, #16
end stm_da
#endif

begin vpush_vpop
    vpush {d8, d9}
    push {r0, r1}
    ldr r0, [sp, #4]
    add sp, sp, #8
    vpop {d8, d9}
    sub r0, r0, r2
end vpush_vpop

/* An atomic update must keep both its store and its retry loop. */
begin exclusive_add
    push {r0}
1:  ldrex r2, [sp]
    add r2, r2, r1
    strex r12, r2, [sp]
    cmp r12, #0
    bne 1b
    dmb ish
    pop {r0}
end exclusive_add

begin exclusive_byte
    push {r0}
1:  ldrexb r2, [sp]
    add r2, r2, r1
    strexb r12, r2, [sp]
    cmp r12, #0
    bne 1b
    clrex
    pop {r0}
end exclusive_byte

/* Relative switches. T32 uses byte and halfword tables. A32 adds an offset. */
begin switch_table
    cmp r0, #5
    bhi .Lother
#ifdef __thumb__
    tbb [pc, r0]
.Ltable:
    .byte (.Lcase0 - .Ltable) / 2
    .byte (.Lcase1 - .Ltable) / 2
    .byte (.Lcase2 - .Ltable) / 2
    .byte (.Lother - .Ltable) / 2
    .byte (.Lcase1 - .Ltable) / 2
    .byte (.Lcase5 - .Ltable) / 2
#else
    add r12, pc, #4
    ldr r3, [r12, r0, lsl #2]
    add pc, r12, r3
.Ltable:
    .word .Lcase0 - .Ltable
    .word .Lcase1 - .Ltable
    .word .Lcase2 - .Ltable
    .word .Lother - .Ltable
    .word .Lcase1 - .Ltable
    .word .Lcase5 - .Ltable
#endif
.Lcase0:
    add r0, r1, #1
    bx lr
.Lcase1:
    eor r0, r1, r2
    bx lr
.Lcase2:
    sub r0, r1, r2
    bx lr
.Lcase5:
    mul r0, r1, r2
    bx lr
.Lother:
    mov r0, #77
end switch_table

#ifdef __thumb__
begin switch_half
    cmp r0, #3
    bhi .Lhother
    tbh [pc, r0, lsl #1]
.Lhtable:
    .hword (.Lhcase0 - .Lhtable) / 2
    .hword (.Lhcase1 - .Lhtable) / 2
    .hword (.Lhother - .Lhtable) / 2
    .hword (.Lhcase0 - .Lhtable) / 2
.Lhcase0:
    add r0, r1, #9
    bx lr
.Lhcase1:
    eors r0, r1, r2
    bx lr
.Lhother:
    movs r0, #11
end switch_half
#endif

/* Advanced SIMD. The compiler copies, clears and combines memory with it. */
.macro reduce
    vmov r0, r1, d16
    vmov r2, r3, d17
    eor r0, r0, r1, ror #9
    eor r0, r0, r2, ror #17
    eor r0, r0, r3, ror #23
.endm

/* Three input registers Q9, Q10 and Q8, and the result in Q8. */
.macro vector name, insn:vararg
begin \name
    vmov d18, r0, r1
    vmov d19, r2, r3
    vmov d20, r3, r1
    vmov d21, r0, r2
    vmov d16, r1, r2
    vmov d17, r3, r0
    \insn
    reduce
end \name
.endm

vector vmov_q, vmov q8, q9
vector vmov_d, vmov d17, d18
vector vand_q, vand q8, q9, q10
vector vbic_q, vbic q8, q9, q10
vector vorr_q, vorr q8, q9, q10
vector vorr_d, vorr d16, d18, d21
vector vorn_q, vorn q8, q9, q10
vector veor_q, veor q8, q9, q10
vector veor_same, veor q8, q9, q9
vector vbsl_q, vbsl q8, q9, q10
vector vbit_q, vbit q8, q9, q10
vector vbif_q, vbif q8, q9, q10
vector vadd_i64, vadd.i64 q8, q9, q10
vector vsub_i64, vsub.i64 q8, q9, q10
vector vadd_i64_d, vadd.i64 d17, d18, d20
vector vshl_i64, vshl.i64 q8, q9, #13
vector vshr_u64, vshr.u64 q8, q9, #29
vector vshr_s64, vshr.s64 q8, q9, #41
vector vmov_i32, vmov.i32 q8, #0
vector vmov_i32_shift, vmov.i32 q8, #0x4300
vector vmov_i32_ones, vmov.i32 d17, #0x12ffff
vector vmov_i16, vmov.i16 q8, #0x5a00
vector vmov_i8, vmov.i8 q8, #0xc3
vector vmov_i64, vmov.i64 q8, #0xff0000ff00ffff00
vector vmov_f32, vmov.f32 q8, #1.5
vector vmov_f32_d, vmov.f32 d16, #-0.25
vector vmvn_i32, vmvn.i32 q8, #0x7f0000
vector vmvn_i16, vmvn.i16 d16, #0x33
vector vorr_imm, vorr.i32 q8, #0x120000
vector vbic_imm, vbic.i16 q8, #0xf1
vector vdup_32, vdup.32 q8, r2
vector vdup_16, vdup.16 q8, r1
vector vdup_8, vdup.8 d17, r3
vector vdup_lane32, vdup.32 q8, d19[1]
vector vdup_lane16, vdup.16 q8, d17[2]
vector vdup_lane8, vdup.8 q8, d16[5]
vector vmov_to_lane32, vmov.32 d16[1], r3
vector vmov_to_lane16, vmov.16 d17[2], r0
vector vmov_to_lane8, vmov.8 d16[6], r2

.macro fromlane name, insn:vararg
begin \name
    vmov d16, r0, r1
    vmov d7, r2, r3
    \insn
end \name
.endm
fromlane vmov_from_lane32, vmov.32 r0, d16[1]
fromlane vmov_from_lane32_low, vmov.32 r0, d7[0]
fromlane vmov_from_u16, vmov.u16 r0, d16[3]
fromlane vmov_from_s16, vmov.s16 r0, d7[1]
fromlane vmov_from_u8, vmov.u8 r0, d16[5]
fromlane vmov_from_s8, vmov.s8 r0, d7[2]
fromlane vmov_swapped, vmov r1, r0, d16
fromlane vmov_odd_pair, vmov r3, r0, d7

.macro clear
    vmov.i8 q14, #0x11
    vst1.8 {d28, d29}, [r12]
    add r12, r12, #16
    vst1.8 {d28, d29}, [r12]
    sub r12, r12, #16
.endm

/* A frame with the arguments, and eight more words to overwrite. */
/* The instructions follow the name. A semicolon would end the macro call. */
.macro frame name, first, second, third
begin \name
    sub sp, sp, #64
    stm sp, {r0-r3}
    add r12, sp, #16
    stm r12, {r0-r3}
    add r12, sp, #32
    mov r1, sp
    clear
    \first
    \second
    \third
    ldr r0, [sp, #32]
    ldr r2, [sp, #36]
    eor r0, r0, r2, ror #5
    ldr r2, [sp, #44]
    eor r0, r0, r2, ror #11
    ldr r2, [sp, #56]
    eor r0, r0, r2, ror #19
    mov r2, sp
    sub r1, r1, r2
    add r0, r0, r1
    sub r12, r12, r2
    add r0, r0, r12, lsl #8
    add sp, sp, #64
end \name
.endm

frame vst1_copy, "vld1.32 {d16, d17}, [r1]", "vst1.32 {d16, d17}, [r12]"
frame vst1_copy4, "vld1.8 {d16-d19}, [r1]!", "vst1.8 {d16-d19}, [r12]!"
frame vst1_copy3, "mov r2, #8", "vld1.64 {d4-d6}, [r1], r2", "vst1.16 {d4-d6}, [r12], r2"
frame vst1_copy1, "vld1.16 {d31}, [r1]!", "vst1.16 {d31}, [r12]!"
frame vld1_lane, "vld1.32 {d28[1]}, [r1]!", "vst1.32 {d28}, [r12]"
frame vld1_lane16, "vld1.16 {d29[2]}, [r1]", "vst1.32 {d28, d29}, [r12]"
frame vld1_lane8, "vld1.8 {d28[3]}, [r1]!", "vst1.32 {d28, d29}, [r12]"
frame vst1_lane, "vld1.32 {d16, d17}, [r1]", "vst1.32 {d17[1]}, [r12]!"
frame vst1_lane16, "vld1.32 {d16, d17}, [r1]", "vst1.16 {d16[3]}, [r12]"
frame vst1_lane8, "vld1.32 {d16, d17}, [r1]", "vst1.8 {d17[6]}, [r12]!"
frame vld1_all, "vld1.32 {d16[], d17[]}, [r1]!", "vst1.32 {d16, d17}, [r12]"
frame vld1_all8, "vld1.8 {d16[]}, [r1]", "vst1.32 {d16}, [r12]"
frame vld1_all16, "vld1.16 {d16[], d17[]}, [r1]", "vst1.32 {d16, d17}, [r12]"

/* Every addressing form of loads and stores. R12 points to the middle of the
 * frame, and R2 is an offset of up to three words that can be subtracted. */
.macro memory name, insn:vararg
begin \name
    sub sp, sp, #40
    stm sp, {r0-r3}
    str r1, [sp, #32]
    eor r3, r3, r0, ror #7
    add r12, sp, #16
    stm r12, {r0-r3}
    and r2, r2, #12
    mov r3, r12
    \insn
    eor r0, r0, r1, ror #3
    ldr r1, [sp, #8]
    eor r0, r0, r1, ror #6
    ldr r1, [sp, #12]
    eor r0, r0, r1, ror #9
    ldr r1, [sp, #16]
    eor r0, r0, r1, ror #12
    ldr r1, [sp, #20]
    eor r0, r0, r1, ror #15
    ldr r1, [sp, #24]
    eor r0, r0, r1, ror #18
    sub r12, r12, r3
    add r0, r0, r12, lsl #8
    add sp, sp, #40
end \name
.endm

.macro steps first, second, third
    \first
    \second
    \third
.endm

.macro forms op, registers:vararg
memory \op\()_imm, \op \registers, [r12, #8]
memory \op\()_imm_sub, \op \registers, [r12, #-8]
memory \op\()_imm_pre, \op \registers, [r12, #4]!
memory \op\()_imm_pre_sub, \op \registers, [r12, #-4]!
memory \op\()_imm_post, \op \registers, [r12], #4
memory \op\()_imm_post_sub, \op \registers, [r12], #-4
.endm
.irp op, ldr, ldrb, ldrh, ldrsb, ldrsh, str, strb, strh
forms \op, r0
memory \op\()_reg, \op r0, [r12, r2]
.endr
forms ldrd, r0, r1
forms strd, r0, r1

#ifdef __thumb__
.irp op, ldr, ldrb, ldrh, ldrsb, ldrsh, str, strb, strh
memory \op\()_reg_shift, steps "lsr r2, r2, #1", "\op r0, [r12, r2, lsl #1]"
.endr
#else
.macro register_forms op, registers:vararg
memory \op\()_reg_sub, \op \registers, [r12, -r2]
memory \op\()_reg_pre, \op \registers, [r12, r2]!
memory \op\()_reg_pre_sub, \op \registers, [r12, -r2]!
memory \op\()_reg_post, \op \registers, [r12], r2
memory \op\()_reg_post_sub, \op \registers, [r12], -r2
.endm
.irp op, ldr, ldrb, ldrh, ldrsb, ldrsh, str, strb, strh
register_forms \op, r0
.endr
memory ldrd_reg, ldrd r0, r1, [r12, r2]
memory strd_reg, strd r0, r1, [r12, r2]
register_forms ldrd, r0, r1
register_forms strd, r0, r1
.irp op, ldr, ldrb, str, strb
memory \op\()_shift, \op r0, [r12, r2, lsr #1]
memory \op\()_shift_sub, \op r0, [r12, -r2, lsr #1]
memory \op\()_shift_pre_sub, \op r0, [r12, -r2, lsr #1]!
memory \op\()_shift_post, \op r0, [r12], r2, asr #1
memory \op\()_shift_post_sub, \op r0, [r12], -r2, lsl #1
.endr
#endif
.irp op, vldr, vstr
memory \op\()_sub, steps "vmov d16, r0, r1", "\op d16, [r12, #-8]", "vmov r0, r1, d16"
memory \op\()_word, steps "vmov s0, r0", "\op s0, [r12, #-4]", "vmov r0, s0"
.endr

/* Results of 64 bits use R0 and R1. The run-time library returns a quotient
 * in R0 and R1, and a remainder in R2 and R3. */
begin split_pair
    eor r2, r0, r1, lsl #3
    add r0, r0, r1
    mov r1, r2
end split_pair

begin split_four
    push {r4, lr}
    add r4, r0, r2
    eor r3, r1, r2, ror #3
    sub r2, r0, r1
    mov r1, #5
    mov r0, r4
    pop {r4, pc}
.size split_four, .-split_four

.macro caller name, target, first, second
begin \name
    push {r4, lr}
    bl \target
    \first
    \second
    pop {r4, pc}
.size \name, .-\name
.endm
caller upper_word, split_pair, "mov r0, r1"
caller both_words, split_pair, "eor r0, r0, r1, ror #7"
caller lower_word, split_pair, "add r0, r0, #1"
caller pass_pair, split_pair
caller upper_of_passed, pass_pair, "mvn r0, r1"
caller third_word, split_four, "mov r0, r2"
caller last_words, split_four, "add r0, r3, r2, lsl #1"

/* GCC keeps arguments in place if it knows that the callee ignores them. */
begin simple_leaf
    add r0, r0, r0, lsl #1
end simple_leaf
begin surviving
    push {r4, lr}
    bl simple_leaf
    eor r0, r0, r3, lsl #2
    sub r0, r0, r1
    pop {r4, pc}
.size surviving, .-surviving

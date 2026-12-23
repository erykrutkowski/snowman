/* CMP sets C to the third argument, which the host constrains to 0 or 1. */
.syntax unified
.text
#ifdef __thumb__
.thumb
#else
.arm
#endif
.macro start name
.global \name
.type \name, %function
#ifdef __thumb__
.thumb_func
#endif
\name:
    cmp r2, #1
.endm
.macro finish name
    bx lr
.size \name, .-\name
.endm
.macro check_flag name, op, cond
start \name
    \op r0, r0, r1
    mov r0, #0
#ifdef __thumb__
    it \cond
#endif
    mov\cond r0, #1
finish \name
.endm

start carry_sum
    adc r0, r0, r1
finish carry_sum
start borrow_diff
    sbc r0, r0, r1
finish borrow_diff
start keep_carry
    adc r0, r0, r1
    adc r0, r0, r1
finish keep_carry
start chain_carry
    adcs r0, r0, r1
    adc r0, r0, r1
finish chain_carry
start chain_borrow
    sbcs r0, r0, r1
    sbc r0, r0, r1
finish chain_borrow
check_flag sum_overflow, adcs, vs
check_flag diff_overflow, sbcs, vs
check_flag sum_zero, adcs, eq
check_flag diff_negative, sbcs, mi
#ifndef __thumb__
start reverse_borrow
    rsc r0, r0, r1
finish reverse_borrow
#endif

/* Functions that store registers without using them. The original functions are
 * in the comments. */
    .text

    .macro function name
    .p2align 2
    .globl \name
    .type \name, %function
\name:
    .endm

/* void release(void *p) { free(p); } */
    function release
    bti c
    b free

/* Every program with exceptions saves the state of the processor. This
 * does not mean that its caller passes 16 arguments. */
    function save_state
    stp x0, x1, [x0, #0]
    stp x2, x3, [x0, #16]
    stp x4, x5, [x0, #32]
    stp x6, x7, [x0, #48]
    stp x8, x9, [x0, #64]
    stp x10, x11, [x0, #80]
    stp x12, x13, [x0, #96]
    stp x14, x15, [x0, #112]
    stp x16, x17, [x0, #128]
    stp x18, x19, [x0, #144]
    stp x20, x21, [x0, #160]
    stp x22, x23, [x0, #176]
    stp x24, x25, [x0, #192]
    stp x26, x27, [x0, #208]
    stp x28, x29, [x0, #224]
    str x30, [x0, #0xf0]
    mov x1, sp
    str x1, [x0, #0xf8]
    str x30, [x0, #0x100]
    stp d0, d1, [x0, #272]
    stp d2, d3, [x0, #288]
    stp d4, d5, [x0, #304]
    stp d6, d7, [x0, #320]
    stp d8, d9, [x0, #336]
    stp d10, d11, [x0, #352]
    stp d12, d13, [x0, #368]
    stp d14, d15, [x0, #384]
    stp d16, d17, [x0, #400]
    stp d18, d19, [x0, #416]
    stp d20, d21, [x0, #432]
    stp d22, d23, [x0, #448]
    stp d24, d25, [x0, #464]
    stp d26, d27, [x0, #480]
    stp d28, d29, [x0, #496]
    str d30, [x0, #512]
    str d31, [x0, #520]
    mov x0, #0
    ret

/* int raise_error(void *error) */
    function raise_error
    stp x29, x30, [sp, #-0x20]!
    str x19, [sp, #0x10]
    mov x29, sp
    sub sp, sp, #0x220
    mov x19, x0
    mov x0, sp
    bl save_state
    mov x0, sp
    mov x1, x19
    bl unwind
    add sp, sp, #0x220
    ldr x19, [sp, #0x10]
    ldp x29, x30, [sp], #0x20
    ret

/* void release_all(void *a, void *b): the last call is no use of d0. */
    function release_all
    stp x29, x30, [sp, #-0x20]!
    str x19, [sp, #0x10]
    mov x29, sp
    mov x19, x1
    bl release
    cbz x19, 1f
    mov x0, x19
    bl release
    ldr x19, [sp, #0x10]
    ldp x29, x30, [sp], #0x20
    ret
1:  mov x0, x19
    bl raise_error
    ldr x19, [sp, #0x10]
    ldp x29, x30, [sp], #0x20
    ret

/* double average(int n, ...): GCC only saves the registers that va_arg
 * of this function can need, here q0-q7. */
    function average
    sub sp, sp, #160
    mov w1, -128
    add x2, sp, 160
    stp x2, x2, [sp]
    str x2, [sp, 16]
    stp wzr, w1, [sp, 24]
    str q0, [sp, 32]
    movi d0, #0
    str q1, [sp, 48]
    str q2, [sp, 64]
    str q3, [sp, 80]
    str q4, [sp, 96]
    str q5, [sp, 112]
    str q6, [sp, 128]
    str q7, [sp, 144]
    cmp w0, 0
    ble .L2
    mov x3, x2
    mov x6, x2
    mov w2, 0
    b .L6
.L10:
    mov x4, x3
    add w2, w2, 1
    add x3, x3, 8
    ldr d1, [x4]
    fadd d0, d0, d1
    cmp w0, w2
    beq .L2
.L6:
    add w5, w1, 16
    tbz w1, #31, .L10
    add x4, x6, w1, sxtw
    mov w1, w5
    cmp w5, 0
    bgt .L10
    ldr d1, [x4]
    add w2, w2, 1
    fadd d0, d0, d1
    cmp w0, w2
    bne .L6
.L2:
    scvtf d1, w0
    add sp, sp, 160
    fdiv d0, d0, d1
    ret

/* int total(int n, ...): here x1-x7. */
    function total
    sub sp, sp, #96
    mov w9, w0
    add x10, sp, 32
    add x0, sp, 96
    mov w8, -56
    stp x0, x0, [sp]
    str x10, [sp, 16]
    stp w8, wzr, [sp, 24]
    stp x1, x2, [sp, 40]
    stp x3, x4, [sp, 56]
    stp x5, x6, [sp, 72]
    str x7, [sp, 88]
    cmp w9, 0
    ble .L19
    mov x3, x0
    mov x6, x0
    mov w1, w8
    mov w2, 0
    mov w0, 0
    b .L18
.L22:
    mov x4, x3
    add w2, w2, 1
    add x3, x3, 8
    ldr w4, [x4]
    add w0, w0, w4
    cmp w9, w2
    beq .L13
.L18:
    add w5, w1, 8
    tbz w1, #31, .L22
    add x4, x6, w1, sxtw
    mov w1, w5
    cmp w5, 0
    bgt .L22
    ldr w4, [x4]
    add w2, w2, 1
    add w0, w0, w4
    cmp w9, w2
    bne .L18
.L13:
    add sp, sp, 96
    ret
.L19:
    mov w0, 0
    add sp, sp, 96
    ret

/* double three_numbers(double a, double b, int c) */
    function three_numbers
    str x30, [sp, #-0x10]!
    scvtf d2, w0
    mov w0, #3
    bl average
    ldr x30, [sp], #0x10
    ret

/* void blend(float *a, const float *b, int n). The constant of the loop stays
 * in the register of a result and of the first number. */
    function blend
    cmp w2, #1
    b.lt 2f
    movi v0.4s, #0x3f, lsl #24
    mov x8, xzr
    mov w9, w2
1:  ldr q1, [x0]
    ldr q2, [x1], #0x10
    add x8, x8, #4
    fmla v1.4s, v0.4s, v2.4s
    cmp x8, x9
    str q1, [x0], #0x10
    b.lo 1b
2:  ret

    .section .note.GNU-stack,"",%progbits

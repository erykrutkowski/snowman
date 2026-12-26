/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

/* Forms of switches, calls and dead code that compilers use on 32-bit ARM. */
    .syntax unified
    .text
    .arm

.macro begin name
    .p2align 2
    .globl \name
    .type \name, %function
\name:
.endm

.macro end name
    .size \name, .-\name
.endm

/* The table follows the jump, and the branches follow the table. */
.macro table name, targets:vararg
.L\name:
.irp target, \targets
    .word \target - .L\name
.endr
.endm

.macro branches name
.irp number, 1, 2, 3, 4
.L\name\number:
    mov r0, #10 * \number
    bx lr
.endr
.L\name\()_default:
    mov r0, #0
    bx lr
.endm

/* The largest index is not a valid immediate, so only its upper bits are checked. */
begin upper_bits
    lsr r1, r0, #1
    cmp r1, #3
    bhi .Lupper_default
    add r1, pc, #4
    ldr r0, [r1, r0, lsl #2]
    add pc, r1, r0
    table upper, .Lupper1, .Lupper2, .Lupper3, .Lupper4, .Lupper1, .Lupper2, .Lupper3, .Lupper4
    branches upper
end upper_bits

/* r0 % 5 needs no check. The first branch shows where the table ends. */
begin remainder
    movw r1, #0xcccd
    movt r1, #0xcccc
    umull r2, r1, r0, r1
    lsr r1, r1, #2
    add r1, r1, r1, lsl #2
    sub r0, r0, r1
    add r1, pc, #4
    ldr r0, [r1, r0, lsl #2]
    add pc, r1, r0
    table remainder, .Lremainder1, .Lremainder2, .Lremainder3, .Lremainder4, .Lremainder_default
    branches remainder
end remainder

/* The same in Thumb code, with padding after five entries of one byte. */
    .thumb
begin remainder_bytes
    movw r1, #0xcccd
    movt r1, #0xcccc
    umull r2, r1, r0, r1
    lsrs r1, r1, #2
    add.w r1, r1, r1, lsl #2
    subs r0, r0, r1
    tbb [pc, r0]
.Lremainder_bytes:
.irp target, .Lremainder_bytes1, .Lremainder_bytes2, .Lremainder_bytes3, .Lremainder_bytes4, .Lremainder_bytes_default
    .byte (\target - .Lremainder_bytes) / 2
.endr
    .p2align 1
    branches remainder_bytes
end remainder_bytes
    .arm

/* The compiler knows that the quotient fits into 16 bits. */
begin low_bits
    movw r2, #0xffff
    orr r0, r0, #1
    udiv r0, r2, r0
    uxth r1, r0
    cmp r1, #3
    bhi .Llow_default
    add r1, pc, #4
    ldr r0, [r1, r0, lsl #2]
    add pc, r1, r0
    table low, .Llow1, .Llow2, .Llow3, .Llow4
    branches low
end low_bits

/* The check uses the argument, the table uses a copy from before the loop. */
begin copied
    mov r3, r0
1:  subs r1, r1, #1
    bgt 1b
    cmp r0, #3
    bhi .Lcopied_default
    add r1, pc, #4
    ldr r2, [r1, r3, lsl #2]
    add pc, r1, r2
    table copied, .Lcopied1, .Lcopied2, .Lcopied3, .Lcopied4
    branches copied
end copied

/* The index is loaded from the stack twice. */
begin reloaded
    sub sp, sp, #8
    add r0, r0, #1
    str r0, [sp, #4]
    cmp r1, #0
    beq 1f
    add r0, r0, r1
    str r0, [sp, #4]
1:  ldr r2, [sp, #4]
    cmp r2, #3
    bhi 2f
    add r1, pc, #12
    ldr r3, [sp, #4]
    ldr r3, [r1, r3, lsl #2]
    str r1, [sp]
    add pc, r1, r3
    table reloaded, .Lreloaded1, .Lreloaded2, .Lreloaded1, .Lreloaded2
.Lreloaded1:
    mov r0, #10
    add sp, sp, #8
    bx lr
.Lreloaded2:
    mov r0, #20
    add sp, sp, #8
    bx lr
2:  mov r0, #0
    add sp, sp, #8
    bx lr
end reloaded

/* The odd values are not possible. Their branch is empty and ends the function. */
begin impossible
    and r0, r0, #6
    add r1, pc, #4
    ldr r0, [r1, r0, lsl #2]
    add pc, r1, r0
    table impossible, .Lone, .Lend, .Ltwo, .Lend, .Lone, .Lend, .Ltwo
.Lone:
    ldr r0, .Lend
    bx lr
.Ltwo:
    mov r0, #20
    bx lr
.Lend:
    .word 0x0003ffff
end impossible

begin impossible_next
    and r0, r0, #2
    add r1, pc, #4
    ldr r0, [r1, r0, lsl #2]
    add pc, r1, r0
    table impossible_next, .Lthree, dispatch, .Lfour
.Lthree:
    mov r0, #30
    bx lr
.Lfour:
    mov r0, #40
    bx lr
end impossible_next

/* The next function is aligned, so the impossible value leads to a NOP. */
begin impossible_padding
    and r0, r0, #2
    add r1, pc, #4
    ldr r0, [r1, r0, lsl #2]
    add pc, r1, r0
    table impossible_padding, .Lfive, .Lpadding, .Lsix
.Lfive:
    mov r0, #50
    bx lr
.Lsix:
    mov r0, #60
    bx lr
end impossible_padding
.Lpadding:
    nop

/* LR holds a variable before the stack frame is released. This is no tail call. */
begin reused_link
    push {r4, lr}
    sub sp, sp, #8
    str r1, [sp, #4]
    mov r1, #3
    bl upper_bits
    ldr lr, [sp, #4]
    eor r0, r0, lr
    add sp, sp, #8
    pop {r4, pc}
end reused_link

/* A call through a table of functions, after the stack frame is released. */
begin dispatch
    push {r4, lr}
    mov r4, r1
    bl upper_bits
    ldr r2, .Lhandlers
.Lpc:
    ldr r2, [pc, r2]
    mov r1, r4
    ldr r2, [r2, r0, lsl #2]
    pop {r4, lr}
    bx r2
.Lhandlers:
    .word handlers - .Lpc - 8
end dispatch

/* Another basic block loads the pointer. */
begin notify
    ldr r1, [r0]
    cmp r1, #0
    beq 1f
    ldr r2, [r0, #4]
    tst r2, #1
    beq 2f
    cmp r2, #10
    bxne r1
1:  bx lr
2:  add r0, r0, #4
    bx r1
end notify

/* A pointer to a member function. Bit 0 of the second word marks a virtual one. */
begin call_member
    ldr r2, [r0, #4]
    ldr r3, [r0, #8]
    ldr r0, [r0]
    tst r3, #1
    beq 1f
    ldr r1, [r0]
    ldr r2, [r1, r2]
1:  bx r2
end call_member

/* Old code returns through another register. */
begin old_return
    push {r4, lr}
    mov r4, r0
    bl upper_bits
    add r0, r0, r4
    pop {r4}
    pop {r1}
    bx r1
end old_return

/* Never returns, but the callers do not know it. */
begin fail
    push {r11, lr}
    bl abort
end fail

begin checked
    push {r4, lr}
    cmp r0, #0
    bne 1f
    mov r0, #7
    bl fail
    ldr r4, [r0, #4]
    cmp r4, #0
    bne 2f
    b 1f
1:  ldr r0, [r0]
2:  add r0, r0, #1
    pop {r4, pc}
end checked

    .data
    .p2align 2
handlers:
    .word 0
    .size handlers, .-handlers

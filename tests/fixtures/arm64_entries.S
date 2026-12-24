/* Keep the table access identical, changing only the entry instructions. */
.text
.macro entry suffix, first, last
.global Java_sample_Entry_\suffix
.type Java_sample_Entry_\suffix, %function
Java_sample_Entry_\suffix:
    hint #\first
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    ldr x8, [x0]
    mov x1, x2
    ldr x8, [x8, #1368]
    blr x8
    add w0, w0, #1
    ldp x29, x30, [sp], #16
    hint #\last
    ret
.size Java_sample_Entry_\suffix, .-Java_sample_Entry_\suffix
.endm

entry signedA, 25, 29
entry signedB, 27, 31
entry landing, 34, 0
entry opaque, 1, 0
entry unrelated, 29, 0

/* A system call can change registers. */
.global Java_sample_Entry_system
.type Java_sample_Entry_system, %function
Java_sample_Entry_system:
    svc #0
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    ldr x8, [x0]
    mov x1, x2
    ldr x8, [x8, #1368]
    blr x8
    add w0, w0, #1
    ldp x29, x30, [sp], #16
    ret
.size Java_sample_Entry_system, .-Java_sample_Entry_system

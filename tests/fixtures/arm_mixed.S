/* One section with mixed instruction sets and an embedded literal pool. */
.syntax unified
.text
.arm
.global arm_before
.type arm_before, %function
arm_before:
    mov r0, #17
    bx lr
.size arm_before, .-arm_before

.thumb
.global thumb_middle
.type thumb_middle, %function
.thumb_func
thumb_middle:
    movs r0, #35
    add.w r0, r0, #7
    bx lr
.size thumb_middle, .-thumb_middle

.word 0x11223344

.arm
.global arm_after
.type arm_after, %function
arm_after:
    mov r0, #23
    bx lr
.size arm_after, .-arm_after

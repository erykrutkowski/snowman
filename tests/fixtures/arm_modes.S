/* Only entry() is exported. In a stripped file the direct branches are the
 * sole evidence for the instruction set of the other functions. */
.syntax unified
.text

.macro function name, state
.p2align 2
.\state
.type \name, %function
\name:
.endm

function thumb_first, thumb
    push {r4, lr}
    movs r4, #3
    muls r0, r4, r0
    pop {r4, pc}
.size thumb_first, .-thumb_first

function thumb_second, thumb
    adds r0, #5
    b.w thumb_first
.size thumb_second, .-thumb_second

.global entry
function entry, thumb
    push {r4, lr}
    bl thumb_second
    mov r4, r0
    blx arm_first
    add r0, r4
    pop {r4, pc}
.size entry, .-entry

function arm_first, arm
    push {r4, lr}
    mov r4, r0
    bl arm_second
    blx thumb_last
    add r0, r0, r4
    pop {r4, pc}
.size arm_first, .-arm_first

function arm_second, arm
    eor r0, r0, r0, lsr #3
    bx lr
.size arm_second, .-arm_second

function thumb_last, thumb
    lsls r0, r0, #2
    subs r0, #9
    bx lr
.size thumb_last, .-thumb_last

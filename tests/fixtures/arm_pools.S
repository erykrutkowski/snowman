/* All suffix words decode as MOV. Only the first pool can be inferred
 * after stripping removes the A32 mapping symbols. */
.syntax unified
.text
.arm

.global single_pool
.type single_pool, %function
single_pool:
    ldr r0, [pc, #0]
    bx lr
    .word 0xe3a0002a
.size single_pool, .-single_pool

.global branch_target
.type branch_target, %function
branch_target:
    ldr r0, [pc, #4]
    beq .Ltarget
    bx lr
.Ltarget:
    mov r0, #42
.size branch_target, .-branch_target

.global outer_func
.type outer_func, %function
outer_func:
    ldr r0, [pc, #0]
    bx lr
.global inner_func
.type inner_func, %function
inner_func:
    mov r0, #42
.size inner_func, .-inner_func
.size outer_func, .-outer_func

.global incomplete_pool
.type incomplete_pool, %function
incomplete_pool:
    ldr r0, [pc, #0]
    bx lr
    mov r0, #42
    mov r1, #42
.size incomplete_pool, .-incomplete_pool

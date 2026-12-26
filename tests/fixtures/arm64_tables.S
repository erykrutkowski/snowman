/* What compilers do when a function needs more registers than there are, and
 * what they place between functions. The original functions are in
 * compare_arm64_tables.cpp. */
.text

.macro function name, global=1
.p2align 2
.if \global
.global \name
.endif
.type \name, %function
\name:
.cfi_startproc
.endm

.macro end name
.cfi_endproc
.size \name, .-\name
.endm

.macro prologue
    stp x29, x30, [sp, #-64]!
    .cfi_def_cfa_offset 64
    .cfi_offset 29, -64
    .cfi_offset 30, -56
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    .cfi_offset 19, -48
    .cfi_offset 20, -40
    .cfi_offset 21, -32
    .cfi_offset 22, -24
.endm

.macro epilogue
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x29, x30, [sp], #64
    ret
.endm

/* Applies operation W3 to X19. X20 is the number of the step, X22 the operand. */
.macro branches name, done
    br x3
.L\name\()_add:
    add x19, x19, x22
    b \done
.L\name\()_xor:
    eor x19, x19, x22
    b \done
.L\name\()_triple:
    add x19, x19, x19, lsl #1
    b \done
.L\name\()_step:
    sub x19, x19, x20
    b \done
.L\name\()_invert:
    mvn x19, x19
.endm

.macro table name
.section .rodata
.L\name:
    .byte (.L\name\()_add - .L\name\()_add) / 4
    .byte (.L\name\()_xor - .L\name\()_add) / 4
    .byte (.L\name\()_triple - .L\name\()_add) / 4
    .byte (.L\name\()_step - .L\name\()_add) / 4
    .byte (.L\name\()_invert - .L\name\()_add) / 4
.text
.endm

function rotate 0
    ror x0, x0, #4
    ret
end rotate

/* The address of the table is in the stack frame. The call of abort() seems to
 * lead to the loop without a store of the address. */
function spilled_table
    prologue
    mov x21, x0
    mov x22, x1
    mov x19, #0
    mov x20, #0
    cmn x1, #1
    b.eq 5f
    adrp x2, .Lspilled
    add x2, x2, :lo12:.Lspilled
    str x2, [x29, #48]
1:  mov x0, x21
    bl rotate
    mov x21, x0
    and w3, w0, #7
    cmp w3, #4
    b.hi 2f
    ldr x4, [x29, #48]
    ldrb w3, [x4, w3, uxtw]
    adr x4, .Lspilled_add
    add x3, x4, w3, sxtb #2
    branches spilled, 2f
2:  add x20, x20, #1
    cmp x20, #16
    b.ne 1b
    mov x0, x19
    epilogue
5:  cmp x0, #0
    b.ne 6f
    mov x0, #7
    epilogue
6:  bl abort
    b 2b
end spilled_table
table spilled

/* The address of the table is in a preserved vector register. */
function vector_table
    prologue
    str d9, [sp, #56]
    .cfi_offset 73, -8
    mov x21, x0
    mov x22, x1
    mov x19, #1
    mov x20, #0
    adrp x2, .Lvector
    add x2, x2, :lo12:.Lvector
    fmov d9, x2
1:  mov x0, x21
    bl rotate
    mov x21, x0
    and w3, w0, #7
    cmp w3, #4
    b.hi 2f
    fmov x4, d9
    ldrb w3, [x4, w3, uxtw]
    adr x4, .Lvector_add
    add x3, x4, w3, sxtb #2
    branches vector, 2f
2:  add x20, x20, #1
    cmp x20, #16
    b.ne 1b
    mov x0, x19
    ldr d9, [sp, #56]
    epilogue
end vector_table
table vector

/* The check compares the low half of the index, and a mask extends it. The two
 * instructions that compute the address are far from each other. */
function masked_index
    prologue
    adrp x21, .Lmasked
    mov x22, x1
    mov x19, x0
    mov x20, #0
    cbz x0, 3f
    add x21, x21, :lo12:.Lmasked
1:  lsr x3, x0, x20
    and x3, x3, #7
    cmp w3, #4
    b.ls 4f
2:  add x20, x20, #1
    cmp x20, #48
    b.lo 1b
    mov x0, x19
3:  epilogue
4:  and x4, x3, #0xffffffff
    adr x5, .Lmasked_add
    ldrb w6, [x21, x4]
    add x3, x5, x6, lsl #2
    branches masked, 2b
    b 2b
end masked_index
table masked

/* A pointer that moves down in a buffer above the saved registers. */
function descending
    sub sp, sp, #96
    .cfi_def_cfa_offset 96
    stp x19, x30, [sp]
    .cfi_offset 19, -96
    .cfi_offset 30, -88
    add x2, sp, #80
    mov x3, #8
1:  str x0, [x2, #-8]!
    add x0, x0, x1
    subs x3, x3, #1
    b.ne 1b
    and x1, x1, #7
    add x2, sp, #16
    ldr x19, [x2, x1, lsl #3]
    mov x0, x19
    bl rotate
    ldp x19, x30, [sp]
    add sp, sp, #96
    ret
end descending

/* Only a jump leads to this function, and it has no name. */
.p2align 2
.Lreset:
    str xzr, [x0, #8]
    b shared_end
    .size .Lreset, .-.Lreset

function shared_end
    ldr x1, [x0]
    add x1, x1, #1
    str x1, [x0]
    ret
end shared_end

function local_tail 0
    add x0, x0, x1, lsl #2
    stp x29, x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    bl rotate
    ldp x29, x30, [sp], #16
    ret
end local_tail

function tail_calls
    cmp x0, x1
    b.eq 1f
    mov x1, #3
    b local_tail
1:  add x0, x0, #1
    ret
end tail_calls

/* The index in the table of virtual functions is in a register. */
function virtual_tail
    ldr x9, [x0]
    mov w8, #5
    ldr x2, [x9, x8, lsl #3]
    br x2
end virtual_tail

/* The unwinder never returns from this function, although it contains RET. */
function resume 0
    ldr x1, [x0, #16]
    ldp x29, x30, [x0]
    mov sp, x1
    ret
end resume

function first_cleanup
    prologue
    mov x19, x0
    ldr x0, [x0]
    cbz x0, 1f
    epilogue
1:  mov x0, x19
    str xzr, [x19, #24]
    bl resume
end first_cleanup

function second_cleanup
    prologue
    mov x19, x0
    ldr x0, [x0, #8]
    cbz x0, 1f
    epilogue
1:  mov x0, x19
    str xzr, [x19, #32]
    bl resume
end second_cleanup

/* This function has no name in a stripped file. */
function hidden 0
    mov w0, #42
    ret
end hidden

/* Seldom executed code of a function, with the same frame. */
function has_cold_part
    stp x29, x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset 29, -16
    .cfi_offset 30, -8
    mov x2, x0
    cbz x1, .Lcold
.Lcold_return:
    udiv x0, x2, x1
    ldp x29, x30, [sp], #16
    ret
end has_cold_part

function constants_user
    adr x2, .Lconstants
    and x0, x0, #255
    ldrb w0, [x2, x0]
    add x0, x0, x1
    ret
end constants_user

/* Some of these words look like branches to the functions above. */
.Lconstants:
    .set value, 0
    .rept 256
    .byte value
    .set value, value + 1
    .endr

function after_constants
    eor x0, x0, x1
    ret
end after_constants

.p2align 2
.type has_cold_part.part, %function
has_cold_part.part:
.cfi_startproc
.cfi_def_cfa_offset 16
.cfi_offset 29, -16
.cfi_offset 30, -8
.Lcold:
    mov x1, #10
    add x2, x2, #100
    b .Lcold_return
.cfi_endproc
.size has_cold_part.part, .-has_cold_part.part

.data
.p2align 3
    .xword .Lreset, hidden

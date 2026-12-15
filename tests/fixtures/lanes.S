.text
.globl read_high
.type read_high, @function
read_high:
    mov $0x12345678, %eax
    movzbl %ah, %eax
    ret
.size read_high, .-read_high

.globl vector_roundtrip
.type vector_roundtrip, @function
vector_roundtrip:
    mov $42, %eax
    movd %eax, %xmm1
    xor %eax, %eax
    movaps %xmm1, %xmm0
    movd %xmm0, %eax
    ret
.size vector_roundtrip, .-vector_roundtrip

.globl extract_byte
.type extract_byte, @function
extract_byte:
    mov %rdi, %rax
    movzbl %ah, %eax
    ret
.size extract_byte, .-extract_byte

.globl extract_bit
.type extract_bit, @function
extract_bit:
    mov %rdi, %rax
    movzbl %ah, %eax
    and $1, %eax
    add $84, %eax
    ret
.size extract_bit, .-extract_bit

.globl clear_high
.type clear_high, @function
clear_high:
    mov %edi, %eax
    ret
.size clear_high, .-clear_high
.section .note.GNU-stack,"",@progbits

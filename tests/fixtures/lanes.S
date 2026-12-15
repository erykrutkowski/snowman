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
.section .note.GNU-stack,"",@progbits

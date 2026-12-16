/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include <nc/arch/x86/X86Instruction.h>
#include <nc/core/arch/Instructions.h>

#include "Check.h"

int main() {
    nc::core::arch::Instructions instructions;
    const unsigned char code[] = {0xb8, 42, 0, 0, 0, 0xc3};
    using nc::arch::x86::X86Instruction;
    auto move = std::make_shared<X86Instruction>(64, 10, 5, code);
    auto ret = std::make_shared<X86Instruction>(64, 17, 1, code + 5);
    TEST_CHECK(!instructions.getCovering(10));
    instructions.add(move);
    instructions.add(ret);
    TEST_CHECK(!instructions.getCovering(9));
    TEST_CHECK(instructions.getCovering(10) == move);
    TEST_CHECK(instructions.getCovering(14) == move);
    TEST_CHECK(!instructions.getCovering(15));
    TEST_CHECK(instructions.getCovering(17) == ret);
    TEST_CHECK(!instructions.getCovering(18));
    instructions.remove(ret.get());
    TEST_CHECK(instructions.getCovering(12) == move);
}

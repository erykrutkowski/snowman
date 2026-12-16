/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Arm64Architecture.h"

#include <cstdint>

#include <nc/common/CheckedCast.h>
#include <nc/common/make_unique.h>
#include <nc/core/ir/Program.h>
#include <nc/core/irgen/Expressions.h>

namespace nc { namespace arch { namespace arm64 {

namespace {

using namespace core::irgen::expressions;
using Word = std::uint32_t;
using Bits = std::uint64_t;

class Factory: public ExpressionFactory<Factory> {
public:
    explicit Factory(const Arm64Architecture *architecture): ExpressionFactory<Factory>(architecture) {}

    template<class E>
    TermExpression value(E expression) const {
        computeSize(expression, 0);
        return term(createTerm(expression));
    }
};

std::int64_t signedField(Word field, unsigned width) {
    const Word sign = Word(1) << (width - 1);
    return static_cast<std::int64_t>(field ^ sign) - sign;
}

Bits lowMask(unsigned count) {
    return count == 64 ? ~Bits(0) : (Bits(1) << count) - 1;
}

// A logical immediate is a rotated run of ones repeated across the register.
// Decode the element size from N:NOT(imms). Zero is never a valid mask.
Bits logicalMask(Word word, unsigned width) {
    const unsigned s = (word >> 10) & 63;
    const unsigned r = (word >> 16) & 63;
    const unsigned shape = ((word >> 16) & 64) | (~s & 63);
    unsigned element = 64;
    while (element > shape) {
        element >>= 1;
    }
    if (element < 2 || element > width || (s % element) == element - 1) {
        return 0;
    }
    Bits result = 0;
    for (unsigned bit = 0; bit < width; ++bit) {
        if ((bit + r) % element <= s % element) {
            result |= Bits(1) << bit;
        }
    }
    return result;
}

// Decode fields after Capstone validates the instruction. This keeps aliases
// such as CMP/SUBS and MOV/ORR independent of the disassembler's spelling.
class Lifter {
    using Block = ExpressionFactoryCallback<Factory>;
    Factory factory;
    Block append;
    core::ir::Program *program;
    const Instruction *instruction;
    const Bits pc;
    const Word word;
    const unsigned rd, rn, rm, width;

    TermExpression read(unsigned index, unsigned size, bool stack = false) const {
        if (index == 31 && !stack) {
            return factory.value(constant(0, size));
        }
        const int base = size == 32 ? Registers::W0 : Registers::X0;
        return factory.value(regizter(Registers::getRegister(base + index)));
    }

    // A write to Wn defines all of Xn, including the zeroed upper half.
    template<class E>
    void writeTo(const Block &out, unsigned index, E expression, bool stack = false) const {
        if (index == 31 && !stack) {
            return;
        }
        const auto dest = regizter(Registers::getRegister(Registers::X0 + index));
        auto value = factory.value(std::move(expression));
        if (value.size() < 64) {
            out[dest ^= zero_extend(std::move(value), 64)];
        } else {
            out[dest ^= std::move(value)];
        }
    }

    template<class E>
    void write(unsigned index, E expression, bool stack = false) const {
        writeTo(append, index, std::move(expression), stack);
    }

    TermExpression shifted(unsigned type, unsigned amount) const {
        auto source = read(rm, width);
        const auto count = constant(amount, width);
        if (!amount) return source;
        switch (type) {
            case 0: return factory.value(source << count);
            case 1: return factory.value(unsigned_(source) >> count);
            case 2: return factory.value(signed_(source) >> count);
            default: return factory.value((unsigned_(source) >> count) | (source << constant(width - amount, width)));
        }
    }

    void signAndZero(const TermExpression &result) const {
        append[regizter(Registers::nf()) ^= signed_(result) < constant(0)];
        append[regizter(Registers::zf()) ^= result == constant(0)];
    }

    // As in the x86 lifter, keep derived comparisons alongside the flags.
    // SUBS can express them directly without a potentially overflowing
    // subtraction in the generated C++. Other flag writers must refresh them.
    void comparisonsFromFlags() const {
        const auto z = regizter(Registers::zf());
        const auto less = regizter(Registers::less());
        append[less ^= regizter(Registers::nf()) ^ regizter(Registers::vf())];
        append[regizter(Registers::less_equal()) ^= less | z];
        append[regizter(Registers::below_equal()) ^= ~regizter(Registers::cf()) | z];
    }

    TermExpression extended() const {
        const unsigned option = (word >> 13) & 7;
        const unsigned size = 8u << (option & 3);
        const unsigned amount = (word >> 10) & 7;
        auto value = read(rm, size == 64 ? width : 32);
        if (size < 32) value = factory.value(truncate(value, size));
        if (size < width) {
            value = (option & 4) ? factory.value(sign_extend(value, width))
                                 : factory.value(zero_extend(value, width));
        }
        return amount ? factory.value(value << constant(amount, width)) : std::move(value);
    }

    void arithmetic(TermExpression right, bool allowStack) const {
        const bool sub = word & (1u << 30);
        const bool flags = word & (1u << 29);
        auto left = read(rn, width, allowStack);
        auto result = sub ? factory.value(left - right) : factory.value(left + right);
        if (flags) {
            // Derive flags before overwriting either input, including CMP/CMN.
            if (sub) {
                append[regizter(Registers::nf()) ^= signed_(result) < constant(0)];
                append[regizter(Registers::zf()) ^= left == right];
                append[regizter(Registers::cf()) ^= ~(unsigned_(left) < right)];
                append[regizter(Registers::vf()) ^= (signed_(left) < right) ^ regizter(Registers::nf())];
                append[regizter(Registers::less()) ^= signed_(left) < right];
                append[regizter(Registers::less_equal()) ^= signed_(left) <= right];
                append[regizter(Registers::below_equal()) ^= unsigned_(left) <= right];
            } else {
                signAndZero(result);
                append[regizter(Registers::cf()) ^= unsigned_(result) < left];
                append[regizter(Registers::vf()) ^= signed_((left ^ result) & (right ^ result)) < constant(0)];
                comparisonsFromFlags();
            }
        }
        write(rd, std::move(result), allowStack && !flags);
    }

    void variableShift() const {
        auto value = read(rn, width);
        const auto mask = constant(width - 1, width);
        const auto count = factory.value(read(rm, width) & mask);
        switch ((word >> 10) & 3) {
            case 0: write(rd, value << count); break;
            case 1: write(rd, unsigned_(value) >> count); break;
            case 2: write(rd, signed_(value) >> count); break;
            case 3: {
                // RORV by zero must not shift either operand by its width.
                const auto back = (constant(width, width) - count) & mask;
                write(rd, (unsigned_(value) >> count) | (value << back));
                break;
            }
        }
    }

    void bitfield() const {
        const unsigned op = (word >> 29) & 3;
        const unsigned r = (word >> 16) & 63;
        const unsigned s = (word >> 10) & 63;
        const auto src = read(rn, width);
        if (s == width - 1 && op != 1) {
            if (op == 0) write(rd, signed_(src) >> constant(r, width));
            else write(rd, unsigned_(src) >> constant(r, width));
            return;
        }

        // A wrapping field moves the low s+1 bits up to position width-r.
        // A non-wrapping field extracts bits r..s into the low bits.
        const unsigned count = s < r ? s + 1 : s - r + 1;
        const unsigned offset = s < r ? width - r : 0;
        auto field = r && !offset ? factory.value(unsigned_(src) >> constant(r, width)) : src;
        if (op == 0 && (count == 8 || count == 16 || count == 32)) {
            field = factory.value(sign_extend(truncate(field, count), width));
        } else {
            field = factory.value(field & constant(lowMask(count), width));
            if (op == 0) {
                // Sign-extend a nonstandard width without inventing a C++ type.
                const auto sign = constant(Bits(1) << (count - 1), width);
                field = factory.value((field ^ sign) - sign);
            }
        }
        if (offset) field = factory.value(field << constant(offset, width));
        if (op == 1) {
            const auto preserve = constant(~(lowMask(count) << offset), width);
            field = factory.value((read(rd, width) & preserve) | field);
        }
        write(rd, std::move(field));
    }

    bool logical(bool immediate) const {
        const unsigned operation = (word >> 29) & 3;
        const Bits mask = immediate ? logicalMask(word, width) : 0;
        if (immediate && !mask) return false;
        auto left = read(rn, width);
        auto right = immediate ? factory.value(constant(mask, width))
                               : shifted((word >> 22) & 3, (word >> 10) & 63);
        if (!immediate && (word & (1u << 21))) {
            right = factory.value(~right);
        }
        auto result = operation == 1 ? factory.value(left | right) :
                      operation == 2 ? factory.value(left ^ right) : factory.value(left & right);
        if (operation == 3) {
            signAndZero(result);
            append[regizter(Registers::cf()) ^= constant(0, 1)];
            append[regizter(Registers::vf()) ^= constant(0, 1)];
            comparisonsFromFlags();
        }
        write(rd, std::move(result), immediate && operation != 3);
        return true;
    }

    TermExpression condition(unsigned code) const {
        const auto n = regizter(Registers::nf());
        const auto z = regizter(Registers::zf());
        const auto c = regizter(Registers::cf());
        const auto v = regizter(Registers::vf());
        switch (code) {
            case 0: return factory.value(z);
            case 1: return factory.value(~z);
            case 2: return factory.value(c);
            case 3: return factory.value(~c);
            case 4: return factory.value(n);
            case 5: return factory.value(~n);
            case 6: return factory.value(v);
            case 7: return factory.value(~v);
            case 8: return factory.value(~regizter(Registers::below_equal()));
            case 9: return factory.value(regizter(Registers::below_equal()));
            case 10: return factory.value(~regizter(Registers::less()));
            case 11: return factory.value(regizter(Registers::less()));
            case 12: return factory.value(~regizter(Registers::less_equal()));
            case 13: return factory.value(regizter(Registers::less_equal()));
            default: return factory.value(constant(1, 1));
        }
    }

    void branch(TermExpression taken, std::int64_t offset) const {
        append[jump(std::move(taken), constant(pc + offset * 4, 64), program->createBasicBlock(pc + 4))];
    }

    void conditionalSelect() {
        if (rd == 31) return;
        const unsigned cond = (word >> 12) & 15;
        const unsigned op = ((word >> 29) & 2) | ((word >> 10) & 1);
        if (cond >= 14) {
            write(rd, read(rn, width));
            return;
        }
        // CSET and CSETM use the inverse condition with two zero registers.
        if (rn == 31 && rm == 31 && (op == 1 || op == 2)) {
            auto bit = zero_extend(condition(cond ^ 1), width);
            if (op == 1) write(rd, bit);
            else write(rd, -bit);
            return;
        }

        // Keep the writes on separate paths. Either source may alias Rd, and
        // even selecting Wd itself must clear the upper half of Xd.
        Block yes(factory, program->createBasicBlock(), instruction);
        Block no(factory, program->createBasicBlock(), instruction);
        auto *next = program->createBasicBlock(pc + 4);
        append[jump(condition(cond), yes.basicBlock(), no.basicBlock())];
        writeTo(yes, rd, read(rn, width));
        yes[jump(next)];
        auto other = read(rm, width);
        switch (op) {
            case 0: writeTo(no, rd, other); break; // CSEL
            case 1: writeTo(no, rd, other + constant(1, width)); break; // CSINC
            case 2: writeTo(no, rd, ~other); break; // CSINV
            case 3: writeTo(no, rd, -other); break; // CSNEG
        }
        no[jump(next)];
    }

    bool memory(bool pair, bool scaled) const {
        const unsigned operation = (word >> 22) & 3;
        const unsigned mode = pair ? (word >> 23) & 3 : scaled ? 2 : (word >> 10) & 3;
        const unsigned second = (word >> 10) & 31;
        const unsigned size = pair ? (word >> 31 ? 64 : 32) : 8u << (word >> 30);
        const bool load = pair ? (operation & 1) : operation != 0;
        const bool update = mode == 1 || mode == 3;
        if (pair && (word & (1u << 30))) return false; // LDPSW or reserved
        if (!pair && !scaled && mode == 2) return false; // unprivileged transfer
        if (!pair && operation >= 2 && size == 64) return false; // prefetch
        if (load && (rd == 31 || (pair && (second == 31 || second == rd)))) return false;
        if (rn != 31 && (update || (load && pair)) && (rn == rd || (pair && rn == second))) return false;

        const auto offset = pair ? signedField((word >> 15) & 127, 7) * (size / 8) :
                            scaled ? std::int64_t((word >> 10) & 4095) * (size / 8) :
                                     signedField((word >> 12) & 511, 9);
        const auto base = read(rn, 64, true);
        auto transfer = [&](unsigned reg, std::int64_t delta) {
            auto address = base + constant(delta, 64);
            if (!load) {
                auto source = read(reg, size == 64 ? 64 : 32);
                if (size < 32) {
                    append[dereference(address, size) ^= truncate(source, size)];
                } else {
                    append[dereference(address, size) ^= source];
                }
            } else if (!pair && operation >= 2) {
                write(reg, sign_extend(dereference(address, size), operation == 2 ? 64 : 32));
            } else {
                write(reg, dereference(address, size));
            }
        };
        const auto delta = mode == 1 ? 0 : offset;
        transfer(rd, delta);
        if (pair) transfer(second, delta + size / 8);
        if (update) write(rn, base + constant(offset, 64), true);
        return true;
    }

public:
    Lifter(const Arm64Architecture *architecture, const Instruction *instruction, core::ir::Program *program, Word encoding):
        factory(architecture), append(factory, program->getBasicBlockForInstruction(instruction), instruction),
        program(program), instruction(instruction), pc(instruction->addr()), word(encoding),
        rd(word & 31), rn((word >> 5) & 31), rm((word >> 16) & 31), width(word >> 31 ? 64 : 32) {}

    void lift() {
        if (word == 0xd503201f) return; // NOP
        if ((word & 0xfffffc1f) == 0xd65f0000 || (word & 0xfffffc1f) == 0xd61f0000) {
            append[jump(read(rn, 64))]; // RET, BR
        } else if ((word & 0xfffffc1f) == 0xd63f0000) {
            append[call(read(rn, 64))]; // BLR
            write(30, constant(pc + 4, 64));
        } else if ((word & 0x7c000000) == 0x14000000) {
            const auto target = constant(pc + signedField(word & 0x03ffffff, 26) * 4, 64);
            if (word >> 31) {
                append[call(target)];
                write(30, constant(pc + 4, 64));
            } else {
                append[jump(target)];
            }
        } else if ((word & 0xff000010) == 0x54000000) {
            branch(condition(word & 15), signedField((word >> 5) & 0x7ffff, 19));
        } else if ((word & 0x7e000000) == 0x34000000) {
            const auto zero = read(rd, width) == constant(0, width);
            branch((word & (1u << 24)) ? factory.value(~zero) : factory.value(zero),
                   signedField((word >> 5) & 0x7ffff, 19));
        } else if ((word & 0x7e000000) == 0x36000000) {
            const unsigned bit = ((word >> 26) & 32) | ((word >> 19) & 31);
            const auto zero = (read(rd, width) & constant(Bits(1) << bit, width)) == constant(0, width);
            branch((word & (1u << 24)) ? factory.value(~zero) : factory.value(zero),
                   signedField((word >> 5) & 0x3fff, 14));
        } else if ((word & 0x1f000000) == 0x10000000) {
            const auto delta = signedField((((word >> 5) & 0x7ffff) << 2) | ((word >> 29) & 3), 21);
            const auto target = word >> 31 ? (pc & ~Bits(4095)) + delta * 4096 : pc + delta;
            write(rd, constant(target, 64));
        } else if ((word & 0x1f800000) == 0x12800000) {
            // MOVZ, MOVN and MOVK. MOVK replaces exactly one halfword.
            const unsigned op = (word >> 29) & 3;
            const unsigned shift = ((word >> 21) & 3) * 16;
            const Bits part = Bits((word >> 5) & 0xffff) << shift;
            if (op == 3) {
                write(rd, (read(rd, width) & constant(~(Bits(0xffff) << shift), width)) | constant(part, width));
            } else {
                write(rd, constant(op == 0 ? ~part : part, width));
            }
        } else if ((word & 0x1f800000) == 0x11000000) {
            const unsigned shift = (word & (1u << 22)) ? 12 : 0;
            arithmetic(factory.value(constant(((word >> 10) & 4095) << shift, width)), true);
        } else if ((word & 0x1f200000) == 0x0b000000) {
            arithmetic(shifted((word >> 22) & 3, (word >> 10) & 63), false);
        } else if ((word & 0x1fe00000) == 0x0b200000 && ((word >> 10) & 7) <= 4) {
            arithmetic(extended(), true);
        } else if ((word & 0x1f000000) == 0x0a000000) {
            logical(false);
        } else if ((word & 0x1f800000) == 0x12000000 && logical(true)) {
            return;
        } else if ((word & 0x7fe00000) == 0x1b000000) {
            const auto product = read(rn, width) * read(rm, width);
            const auto addend = read((word >> 10) & 31, width);
            if (word & (1u << 15)) {
                write(rd, addend - product);
            } else {
                write(rd, addend + product);
            }
        } else if ((word & 0x3fe00800) == 0x1a800000) {
            conditionalSelect();
        } else if ((word & 0x7fe0f000) == 0x1ac02000) {
            variableShift();
        } else if ((word & 0x7fa00000) == 0x13800000 && ((word >> 10) & 63) < width) {
            // EXTR takes the low word from Rm. Equal operands encode ROR.
            const unsigned shift = (word >> 10) & 63;
            auto low = read(rm, width);
            if (shift) {
                write(rd, (unsigned_(low) >> constant(shift, width)) |
                          (read(rn, width) << constant(width - shift, width)));
            } else {
                write(rd, std::move(low));
            }
        } else if ((word & 0x1f800000) == 0x13000000 && ((word >> 29) & 3) != 3 &&
                   ((word >> 16) & 63) < width && ((word >> 10) & 63) < width) {
            bitfield();
        } else if ((word & 0x3e000000) == 0x28000000 && memory(true, false)) {
            return;
        } else if ((word & 0x3f000000) == 0x39000000 && memory(false, true)) {
            return;
        } else if ((word & 0x3f200000) == 0x38000000 && memory(false, false)) {
            return;
        } else {
            append(std::make_unique<core::ir::InlineAssembly>());
        }
    }
};

} // namespace

void Analyzer::doCreateStatements(const core::arch::Instruction *instruction, core::ir::Program *program) {
    const auto *a64 = checked_cast<const Instruction *>(instruction);
    if (a64->decoded()) {
        Lifter(architecture_, a64, program, a64->encoding()).lift();
    } else {
        Factory factory(architecture_);
        ExpressionFactoryCallback<Factory> append(factory, program->getBasicBlockForInstruction(a64), a64);
        append(std::make_unique<core::ir::InlineAssembly>());
    }
}

}}} // namespace nc::arch::arm64

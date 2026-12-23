/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Arm64Architecture.h"

#include <cstdint>

#include <nc/common/CheckedCast.h>
#include <nc/common/make_unique.h>
#include <nc/core/ir/Program.h>
#include <nc/core/irgen/Expressions.h>
#include <nc/core/irgen/Numeric.h>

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

    void signAndZero(const Block &out, const TermExpression &result) const {
        out[regizter(Registers::nf()) ^= signed_(result) < constant(0)];
        out[regizter(Registers::zf()) ^= result == constant(0)];
    }

    // As in the x86 lifter, keep derived comparisons alongside the flags.
    // SUBS can express them directly without a potentially overflowing
    // subtraction in the generated C++. Other flag writers must refresh them.
    void comparisonsFromFlags(const Block &out) const {
        const auto z = regizter(Registers::zf());
        const auto less = regizter(Registers::less());
        out[less ^= regizter(Registers::nf()) ^ regizter(Registers::vf())];
        out[regizter(Registers::less_equal()) ^= less | z];
        out[regizter(Registers::below_equal()) ^= ~regizter(Registers::cf()) | z];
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

    void setFlags(const Block &out, const TermExpression &left, const TermExpression &right,
                  const TermExpression &result, bool sub) const {
        // CMN with a positive immediate is a comparison with its negative.
        // Zero has different carry and INT_MIN has different overflow.
        if (!sub && right.term()->asConstant()) {
            const auto imm = right.term()->asConstant()->value().value();
            if (imm && imm < (Bits(1) << (width - 1))) {
                setFlags(out, left, factory.value(constant(-imm, width)), result, true);
                return;
            }
        }
        if (sub) {
            out[regizter(Registers::nf()) ^= signed_(result) < constant(0)];
            out[regizter(Registers::zf()) ^= left == right];
            out[regizter(Registers::cf()) ^= ~(unsigned_(left) < right)];
            out[regizter(Registers::vf()) ^= (signed_(left) < right) ^ regizter(Registers::nf())];
            out[regizter(Registers::less()) ^= signed_(left) < right];
            out[regizter(Registers::less_equal()) ^= signed_(left) <= right];
            out[regizter(Registers::below_equal()) ^= unsigned_(left) <= right];
        } else {
            signAndZero(out, result);
            out[regizter(Registers::cf()) ^= unsigned_(result) < left];
            out[regizter(Registers::vf()) ^= signed_((left ^ result) & (right ^ result)) < constant(0)];
            comparisonsFromFlags(out);
        }
    }

    void arithmetic(TermExpression right, bool allowStack) const {
        const bool sub = word & (1u << 30);
        const bool flags = word & (1u << 29);
        auto left = read(rn, width, allowStack);
        auto result = sub ? factory.value(left - right) : factory.value(left + right);
        if (flags) setFlags(append, left, right, result, sub);
        write(rd, std::move(result), allowStack && !flags);
    }

    void arithmeticWithCarry() const {
        const bool sub = word & (1u << 30);
        const auto left = read(rn, width);
        const auto right = read(rm, width);
        const auto carry = regizter(Registers::cf());
        // A64 C means no borrow on subtraction. Keep the incoming bit
        // separate from the outgoing carry, even if Rd aliases Rn or Rm.
        auto value = sub ? factory.value(left - zero_extend(~carry, width) - right)
                         : factory.value(left + zero_extend(carry, width) + right);
        if (!(word & (1u << 29))) {
            write(rd, std::move(value));
            return;
        }
        const MemoryLocationExpression saved(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, width));
        append[saved ^= std::move(value)];
        const auto result = factory.value(saved);
        signAndZero(append, result);
        if (sub) {
            append[regizter(Registers::vf()) ^= signed_((left ^ right) & (left ^ result)) < constant(0)];
            append[carry ^= (unsigned_(right) < left) | (carry & (left == right))];
        } else {
            append[regizter(Registers::vf()) ^= signed_((left ^ result) & (right ^ result)) < constant(0)];
            append[carry ^= (unsigned_(result) < left) | (carry & (result == left))];
        }
        comparisonsFromFlags(append);
        write(rd, result);
    }

    void conditionalCompare(bool floating = false) {
        // CCMP, CCMN and FCCMP(E) read the old flags before setting a fresh
        // comparison or the four literal NZCV bits. No GPR is written.
        Block yes(factory, program->createBasicBlock(), instruction);
        Block no(factory, program->createBasicBlock(), instruction);
        auto *next = program->createBasicBlock(pc + 4);
        append[jump(condition((word >> 12) & 15), yes.basicBlock(), no.basicBlock())];
        if (floating) {
            const unsigned size = word & (1u << 22) ? 64 : 32;
            floatFlags(yes, fp(rn, size), fp(rm, size));
        } else {
            const bool sub = word & (1u << 30);
            const auto left = read(rn, width);
            const auto right = (word & (1u << 11)) ? factory.value(constant(rm, width)) : read(rm, width);
            const auto result = sub ? factory.value(left - right) : factory.value(left + right);
            setFlags(yes, left, right, result, sub);
        }
        yes[jump(next)];
        no[regizter(Registers::nf()) ^= constant((word >> 3) & 1, 1)];
        no[regizter(Registers::zf()) ^= constant((word >> 2) & 1, 1)];
        no[regizter(Registers::cf()) ^= constant((word >> 1) & 1, 1)];
        no[regizter(Registers::vf()) ^= constant(word & 1, 1)];
        comparisonsFromFlags(no);
        no[jump(next)];
    }

    void multiplyLong() const {
        // W operands widen independently, then the X accumulator is
        // added or subtracted modulo 2^64. Ra == 31 gives the MUL aliases.
        const bool uns = word & (1u << 23);
        auto widen = [&](unsigned index) {
            auto value = read(index, 32);
            return uns ? factory.value(zero_extend(value, 64)) : factory.value(sign_extend(value, 64));
        };
        auto product = widen(rn) * widen(rm);
        auto accumulator = read((word >> 10) & 31, 64);
        if (word & (1u << 15)) write(rd, accumulator - product);
        else write(rd, accumulator + product);
    }

    void divide() {
        if (rd == 31) return;
        const auto dividend = read(rn, width);
        const auto divisor = read(rm, width);
        const bool isSigned = word & (1u << 10);
        const auto zero = constant(0, width);
        // Guard both cases that are undefined in C++ but specified by A64.
        // Each path writes once, so Rd may overlap either operand.
        auto *next = program->createBasicBlock(pc + 4);
        Block byZero(factory, program->createBasicBlock(), instruction);
        Block normal(factory, program->createBasicBlock(), instruction);
        writeTo(byZero, rd, zero);
        byZero[jump(next)];
        if (isSigned) {
            const auto minimum = constant(Bits(1) << (width - 1), width);
            Block nonzero(factory, program->createBasicBlock(), instruction);
            Block overflow(factory, program->createBasicBlock(), instruction);
            append[jump(divisor == zero, byZero.basicBlock(), nonzero.basicBlock())];
            nonzero[jump((dividend == minimum) & (divisor == constant(lowMask(width), width)),
                         overflow.basicBlock(), normal.basicBlock())];
            writeTo(overflow, rd, minimum);
            overflow[jump(next)];
            writeTo(normal, rd, signed_(dividend) / divisor);
        } else {
            append[jump(divisor == zero, byZero.basicBlock(), normal.basicBlock())];
            writeTo(normal, rd, unsigned_(dividend) / divisor);
        }
        normal[jump(next)];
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
            signAndZero(append, result);
            append[regizter(Registers::cf()) ^= constant(0, 1)];
            append[regizter(Registers::vf()) ^= constant(0, 1)];
            comparisonsFromFlags(append);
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

    TermExpression fp(unsigned index, unsigned size) const {
        return factory.value(regizter(Registers::getRegister((size == 32 ? Registers::S0 : Registers::D0) + index)));
    }

    void writeFloat(const Block &out, unsigned index, TermExpression result) const {
        const auto size = result.size();
        out[fp(index, size) ^= std::move(result)];
        // Discard the previous high lane without inventing a double result.
        if (size == 32) {
            const auto loc = Registers::getRegister(Registers::D0 + index)->memoryLocation();
            out[kill(MemoryLocationExpression(core::ir::MemoryLocation(loc.domain(), 32, 32)))];
        }
    }

    // Scalar Advanced SIMD integer instructions use the same D registers
    // as doubles. Transfer the bits, without a numeric FP conversion.
    bool scalarInteger() const {
        using U = core::ir::UnaryOperator;
        auto bits = [&](unsigned reg) { return unary(U::FLOAT_TO_BITS, fp(reg, 64)); };
        auto put = [&](TermExpression value) {
            writeFloat(append, rd, unary(U::BITS_TO_FLOAT, std::move(value)));
        };
        if ((word & 0xfff8fc00) == 0x2f00e400) { // MOVI Dd, each bit selects a byte of ones.
            const unsigned mask = ((word >> 11) & 0xe0) | ((word >> 5) & 31);
            Bits value = 0;
            for (unsigned byte = 0; byte < 8; ++byte) {
                if (mask & (1u << byte)) value |= Bits(0xff) << (byte * 8);
            }
            writeFloat(append, rd, factory.value(constant(value, 64)));
        } else if ((word & 0xdfe0fc00) == 0x5ee08400) { // ADD/SUB Dd, Dn, Dm
            if (word & (1u << 29)) put(factory.value(bits(rn) - bits(rm)));
            else put(factory.value(bits(rn) + bits(rm)));
        } else if ((word & 0xffc0fc00) == 0x5f405400) { // SHL by 0..63
            put(factory.value(bits(rn) << constant((word >> 16) & 63, 64)));
        } else if ((word & 0xdfc0ec00) == 0x5f400400) { // SSHR, USHR, SSRA, USRA
            const unsigned amount = 64 - ((word >> 16) & 63);
            const bool logical = word & (1u << 29);
            // Right shifts permit 64. Use zero or the sign mask in that case.
            auto value = logical ?
                (amount == 64 ? factory.value(constant(0, 64)) :
                                factory.value(unsigned_(bits(rn)) >> constant(amount, 64))) :
                factory.value(signed_(bits(rn)) >> constant(amount == 64 ? 63 : amount, 64));
            if (word & (1u << 12)) value = factory.value(bits(rd) + value);
            put(std::move(value));
        } else {
            return false;
        }
        return true;
    }

    void floatFlags(const Block &out, const TermExpression &left, const TermExpression &right) const {
        using B = core::ir::BinaryOperator;
        // Unordered is NZCV = 0011. Integer signed LT includes unordered.
        const auto lt = binary(B::FLOAT_LESS, left, right, 1);
        out[regizter(Registers::nf()) ^= lt];
        out[regizter(Registers::zf()) ^= binary(B::FLOAT_EQUAL, left, right, 1)];
        out[regizter(Registers::cf()) ^= ~lt];
        out[regizter(Registers::vf()) ^= binary(B::FLOAT_UNORDERED, left, right, 1)];
        out[regizter(Registers::below_equal()) ^= binary(B::FLOAT_LESS_OR_EQUAL, left, right, 1)];
        out[regizter(Registers::less()) ^= ~binary(B::FLOAT_LESS_OR_EQUAL, right, left, 1)];
        out[regizter(Registers::less_equal()) ^= ~binary(B::FLOAT_LESS, right, left, 1)];
    }

    bool scalarFloat() {
        using U = core::ir::UnaryOperator;
        using B = core::ir::BinaryOperator;
        const unsigned size = (word & (1u << 22)) ? 64 : 32;
        // The masks fix ftype<1> to zero, excluding FP16 and reserved forms.
        auto put = [&](TermExpression value) { writeFloat(append, rd, std::move(value)); };
        const auto conversion = word & 0x7fbefc00; // Ignore sf, S/D, signedness and registers.
        const auto rounding = word & 0xffbffc00;
        if ((word & 0xfffffc00) == 0x1e270000 || (word & 0xfffffc00) == 0x9e670000) {
            put(unary(U::BITS_TO_FLOAT, read(rn, size)));
        } else if ((word & 0xfffffc00) == 0x1e260000 || (word & 0xfffffc00) == 0x9e660000) {
            write(rd, unary(U::FLOAT_TO_BITS, fp(rn, size)));
        } else if ((word & 0xdfbffc00) == 0x5e21d800) { // Integer in S or D (scalar form).
            put(unary(word & (1u << 29) ? U::FLOAT_FROM_UNSIGNED : U::FLOAT_FROM_SIGNED, fp(rn, size)));
        } else if (conversion == 0x1e380000 || conversion == 0x1e300000 ||
                   conversion == 0x1e280000 || conversion == 0x1e240000) {
            // FCVT{Z,M,P,A}{S,U} to W/X. Apply directed rounding before
            // checking saturation. Leave nearest-even and fixed-point distinct.
            if (rd != 31) {
                auto input = fp(rn, size);
                if (conversion == 0x1e300000) input = unary(U::FLOAT_FLOOR, std::move(input));
                if (conversion == 0x1e280000) input = unary(U::FLOAT_CEIL, std::move(input));
                if (conversion == 0x1e240000) input = unary(U::FLOAT_ROUND, std::move(input));
                truncateAndSaturate(factory, program, instruction, append, std::move(input), width,
                    word & (1u << 16), [&](const Block &out, TermExpression result) {
                        writeTo(out, rd, std::move(result));
                    });
            }
        } else if (rounding == 0x1e254000) { // FRINTM
            put(unary(U::FLOAT_FLOOR, fp(rn, size)));
        } else if (rounding == 0x1e24c000) { // FRINTP
            put(unary(U::FLOAT_CEIL, fp(rn, size)));
        } else if (rounding == 0x1e25c000) { // FRINTZ
            put(unary(U::FLOAT_TRUNC, fp(rn, size)));
        } else if (rounding == 0x1e264000) { // FRINTA
            put(unary(U::FLOAT_ROUND, fp(rn, size)));
        } else if (conversion == 0x1e220000) { // SCVTF, UCVTF
            put(unary(word & (1u << 16) ? U::FLOAT_FROM_UNSIGNED : U::FLOAT_FROM_SIGNED, read(rn, width), size));
        } else if ((word & 0xffa01fe0) == 0x1e201000) { // FMOV immediate, VFPExpandImm
            const unsigned imm = (word >> 13) & 255;
            const unsigned fraction = size == 32 ? 23 : 52;
            const unsigned exponent = size - 1 - fraction;
            const Bits high = imm & 64 ? lowMask(exponent - 3) : (Bits(1) << (exponent - 3));
            const Bits bits = (Bits(imm >> 7) << (size - 1)) | (high << (fraction + 2)) |
                              (Bits(imm & 63) << (fraction - 4));
            put(unary(U::FLOAT_VALUE, factory.value(constant(bits, size))));
        } else if ((word & 0xff800000) == 0x1f000000) {
            // FMADD, FMSUB, FNMADD and FNMSUB. Negate inputs before
            // fusing so the addend and product have exactly one rounding.
            auto left = fp(rn, size);
            auto addend = fp((word >> 10) & 31, size);
            if (word & (1u << 21)) addend = unary(U::FLOAT_NEGATE, std::move(addend));
            if (((word >> 15) ^ (word >> 21)) & 1) left = unary(U::FLOAT_NEGATE, std::move(left));
            put(binary(B::FLOAT_FMA, binary(B::FLOAT_MUL, std::move(left), fp(rm, size)), std::move(addend)));
        } else if ((word & 0xffa0fc07) == 0x1e202000) { // FCMP, FCMPE
            const auto left = fp(rn, size);
            const auto right = (word & 8) ? factory.value(constant(0, size)) : fp(rm, size);
            floatFlags(append, left, right);
        } else if ((word & 0xffa00c00) == 0x1e200400) { // FCCMP, FCCMPE
            conditionalCompare(true);
        } else if ((word & 0xffa00c00) == 0x1e200c00) { // FCSEL
            Block yes(factory, program->createBasicBlock(), instruction);
            Block no(factory, program->createBasicBlock(), instruction);
            auto *next = program->createBasicBlock(pc + 4);
            append[jump(condition((word >> 12) & 15), yes.basicBlock(), no.basicBlock())];
            writeFloat(yes, rd, unary(U::FLOAT_VALUE, fp(rn, size)));
            writeFloat(no, rd, unary(U::FLOAT_VALUE, fp(rm, size)));
            yes[jump(next)];
            no[jump(next)];
        } else if ((word & 0xffa0cc00) == 0x1e200800) {
            static const B::OperatorKind operations[] = {B::FLOAT_MUL, B::FLOAT_DIV, B::FLOAT_ADD, B::FLOAT_SUB};
            put(binary(operations[(word >> 12) & 3], fp(rn, size), fp(rm, size)));
        } else if ((word & 0xffa0fc00) == 0x1e208800) {
            put(unary(U::FLOAT_NEGATE, binary(B::FLOAT_MUL, fp(rn, size), fp(rm, size))));
        } else if ((word & 0xffbe7c00) == 0x1e204000) {
            static const U::OperatorKind operations[] = {U::FLOAT_VALUE, U::FLOAT_ABS, U::FLOAT_NEGATE, U::FLOAT_SQRT};
            put(unary(operations[(word >> 15) & 3], fp(rn, size)));
        } else if ((word & 0xfffffc00) == 0x1e22c000 || (word & 0xfffffc00) == 0x1e624000) {
            put(unary(U::FLOAT_CONVERT, fp(rn, size), size == 32 ? 64 : 32));
        } else {
            return false;
        }
        return true;
    }

    enum class Addressing { Pair, Scaled, Unscaled, Register };

    bool memory(Addressing form) const {
        const bool pair = form == Addressing::Pair;
        const bool scaled = form == Addressing::Scaled;
        const bool indexed = form == Addressing::Register;
        const unsigned operation = (word >> 22) & 3;
        const unsigned mode = pair ? (word >> 23) & 3 : scaled ? 2 : (word >> 10) & 3;
        const unsigned second = (word >> 10) & 31;
        const bool scalar = word & (1u << 26);
        const unsigned size = pair ? ((word & (scalar ? 0x40000000u : 0x80000000u)) ? 64 : 32) : 8u << (word >> 30);
        const bool load = pair ? (operation & 1) : operation != 0;
        const bool update = mode == 1 || mode == 3;
        const bool signedPair = !scalar && pair && (word & (1u << 30));
        // Limit this path to single/double transfers. Q, B and H are distinct.
        if (scalar && (pair ? (word >> 31) != 0 : size < 32 || operation >= 2)) return false;
        if (signedPair && (!load || size != 32 || mode == 0)) return false;
        if (form == Addressing::Unscaled && mode == 2) return false; // unprivileged transfer
        if (indexed && !(word & (1u << 14))) return false; // reserved extension
        if (!pair && operation >= 2 && size == 64) return false; // prefetch
        if (load && pair && second == rd) return false;
        if (!scalar && load && (rd == 31 || (pair && second == 31))) return false;
        if (!scalar && rn != 31 && update && (rn == rd || (pair && rn == second))) return false;

        const auto offset = indexed ? 0 : pair ? signedField((word >> 15) & 127, 7) * (size / 8) :
                            scaled ? std::int64_t((word >> 10) & 4095) * (size / 8) :
                                     signedField((word >> 12) & 511, 9);
        auto base = read(rn, 64, true);
        if (!scalar && pair && load && rn == rd) {
            // Without writeback an LDP destination can also be the base.
            // Both addresses use its original value.
            const core::ir::MemoryLocation saved(core::ir::MemoryDomain::LAST_REGISTER, 0, 64);
            append[MemoryLocationExpression(saved) ^= base];
            base = factory.value(MemoryLocationExpression(saved));
        }
        if (indexed) {
            // UXTW/SXTW extend Wm before scaling. LSL/SXTX use all of Xm.
            const bool narrow = !(word & (1u << 13));
            auto index = read(rm, narrow ? 32 : 64);
            if (narrow) {
                index = word & (1u << 15) ? factory.value(sign_extend(index, 64))
                                          : factory.value(zero_extend(index, 64));
            }
            if ((word & (1u << 12)) && size > 8) {
                index = factory.value(index << constant(word >> 30, 64));
            }
            base = factory.value(base + index);
        }
        auto transfer = [&](unsigned reg, std::int64_t delta) {
            auto address = base + constant(delta, 64);
            if (scalar) {
                using U = core::ir::UnaryOperator;
                auto mem = dereference(address, size);
                // An unoptimized bit_cast can spill a W/X argument and
                // restore S/D (or vice versa) through the same stack slot.
                // Keep its raw representation across the register banks.
                const bool spill = rn == 31 && !indexed;
                if (load) {
                    writeFloat(append, reg, unary(spill ? U::BITS_TO_FLOAT : U::FLOAT_VALUE, factory.value(mem)));
                } else {
                    append[mem ^= unary(spill ? U::FLOAT_TO_BITS : U::FLOAT_VALUE, fp(reg, size))];
                }
            } else if (!load) {
                auto source = read(reg, size == 64 ? 64 : 32);
                if (size < 32) {
                    append[dereference(address, size) ^= truncate(source, size)];
                } else {
                    append[dereference(address, size) ^= source];
                }
            } else if (signedPair) {
                write(reg, sign_extend(dereference(address, 32), 64));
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
        if (instruction->entryMarker()) {
            using Assembly = core::ir::InlineAssembly;
            append(std::make_unique<Assembly>(Assembly::Role::EntryMarker));
            return;
        }
        if ((word & 0xffffffe0) == 0xd53bd040 && rd != 31) { // MRS Xt, TPIDR_EL0
            write(rd, term(std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::ARM_THREAD_ID, 64)));
            return;
        }
        if (scalarInteger()) return;
        if (((word & 0x7e000000) == 0x1e000000 || (word & 0xdfbffc00) == 0x5e21d800) && scalarFloat()) return;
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
        } else if ((word & 0x1fe0fc00) == 0x1a000000) {
            arithmeticWithCarry();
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
        } else if ((word & 0xff600000) == 0x9b200000) {
            multiplyLong();
        } else if ((word & 0xff60fc00) == 0x9b407c00) {
            using B = core::ir::BinaryOperator;
            write(rd, binary(word & (1u << 23) ? B::UNSIGNED_MUL_HIGH : B::SIGNED_MUL_HIGH,
                             read(rn, 64), read(rm, 64)));
        } else if ((word & 0x3fe00410) == 0x3a400000) {
            conditionalCompare();
        } else if ((word & 0x3fe00800) == 0x1a800000) {
            conditionalSelect();
        } else if ((word & 0x7fe0f800) == 0x1ac00800) {
            divide();
        } else if ((word & 0x7ffffc00) == 0x5ac00000) {
            write(rd, unary(core::ir::UnaryOperator::BIT_REVERSE, read(rn, width)));
        } else if ((word & 0x7ffffc00) == 0x5ac00400) {
            // REV16 swaps the two bytes of each halfword independently.
            auto value = read(rn, width);
            auto mask = constant(0x00ff00ff00ff00ffULL & lowMask(width), width);
            write(rd, ((value & mask) << constant(8, width)) |
                      ((unsigned_(value) >> constant(8, width)) & mask));
        } else if ((word & 0xfffffc00) == 0x5ac00800 || (word & 0xfffffc00) == 0xdac00c00) {
            write(rd, unary(core::ir::UnaryOperator::BYTE_SWAP, read(rn, width)));
        } else if ((word & 0xfffffc00) == 0xdac00800) {
            // REV32 X reverses bytes within each word, retaining word order.
            auto swapped = unary(core::ir::UnaryOperator::BYTE_SWAP, read(rn, 64));
            write(rd, (unsigned_(swapped) >> constant(32, 64)) | (swapped << constant(32, 64)));
        } else if ((word & 0x7ffffc00) == 0x5ac01000) {
            write(rd, count_leading_zeros(read(rn, width)));
        } else if ((word & 0x7ffffc00) == 0x5ac01400) {
            // CLS counts matching bits below the sign. Normalize the sign
            // to zero so CLZ also handles zero and all-ones correctly.
            auto value = read(rn, width);
            auto sign = signed_(value) >> constant(width - 1, width);
            write(rd, count_leading_zeros(value ^ sign) - constant(1, width));
        } else if (instruction->isCtz()) {
            write(rd, count_leading_zeros(unary(core::ir::UnaryOperator::BIT_REVERSE, read(rn, width))));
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
        } else if ((word & 0xbf000000) == 0x1c000000) {
            // Scalar S/D literal load. Q and reserved encodings remain opaque.
            const auto address = constant(pc + signedField((word >> 5) & 0x7ffff, 19) * 4, 64);
            auto source = factory.value(dereference(address, word & (1u << 30) ? 64 : 32));
            writeFloat(append, rd, unary(core::ir::UnaryOperator::FLOAT_VALUE, std::move(source)));
        } else if ((word & 0x3f000000) == 0x18000000 && (word >> 30) != 3 && rd != 31) {
            // Integer PC-relative LDR and LDRSW. Leave PRFM and SIMD opaque.
            const auto address = constant(pc + signedField((word >> 5) & 0x7ffff, 19) * 4, 64);
            if (word >> 31) write(rd, sign_extend(dereference(address, 32), 64));
            else write(rd, dereference(address, word & (1u << 30) ? 64 : 32));
        } else if ((word & 0x3b200c00) == 0x38200800 && memory(Addressing::Register)) {
            return;
        } else if ((word & 0x3a000000) == 0x28000000 && memory(Addressing::Pair)) {
            return;
        } else if ((word & 0x3b000000) == 0x39000000 && memory(Addressing::Scaled)) {
            return;
        } else if ((word & 0x3b200000) == 0x38000000 && memory(Addressing::Unscaled)) {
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

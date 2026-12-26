/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Arm64Architecture.h"
#include "Arm64VectorDecoder.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <boost/optional.hpp>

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

    /** Calls a function that has no counterpart among the operators. */
    TermExpression helper(const std::string &name, const std::vector<TermExpression> &arguments, unsigned size = 64,
                          core::ir::Helper::Representation representation = core::ir::Helper::BITS) const {
        std::vector<std::unique_ptr<core::ir::Term>> operands;
        for (const auto &argument : arguments) operands.push_back(argument.term()->clone());
        return term(std::make_unique<core::ir::Helper>(name, std::move(operands), size, representation));
    }

    /** An argument that must be a constant. */
    TermExpression immediate(unsigned value) const { return factory.value(constant(value, 32)); }

    /** Rotates to the right. The function uses the count modulo the size of the value. */
    TermExpression rotate(const TermExpression &value, const TermExpression &count) const {
        return helper("std::rotr", {value, count}, value.size());
    }

    TermExpression shifted(unsigned type, unsigned amount) const {
        auto source = read(rm, width);
        const auto count = constant(amount, width);
        if (!amount) return source;
        switch (type) {
            case 0: return factory.value(source << count);
            case 1: return factory.value(unsigned_(source) >> count);
            case 2: return factory.value(signed_(source) >> count);
            default: return rotate(source, immediate(amount));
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
        const auto *imm = right.term()->asConstant();
        auto result = imm && !imm->value().value() ? left : // MOV to or from SP.
                      sub ? factory.value(left - right) : factory.value(left + right);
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
            case 3: write(rd, rotate(value, read(rm, 32))); break;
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
        if (op != 1 && width == 64 && count == 32 && (offset || !r)) {
            // SXTW and a scaled index use Wn. The rest of Xn can be garbage.
            const auto low = read(rn, 32);
            field = op == 0 ? factory.value(sign_extend(low, 64)) : factory.value(zero_extend(low, 64));
        } else if (op == 0 && (count == 8 || count == 16 || count == 32)) {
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
        if (operation == 0 && width == 64 && mask == 0xffffffff && rd != 31) {
            write(rd, zero_extend(read(rn, 32), 64));
            return true;
        }
        auto left = read(rn, width);
        auto right = immediate ? factory.value(constant(mask, width))
                               : shifted((word >> 22) & 3, (word >> 10) & 63);
        if (!immediate && (word & (1u << 21))) {
            right = factory.value(~right);
        }
        // MOV and MVN of registers, and MOV of a bitmask immediate. A plain
        // copy lets the analyses see that both registers have the same value.
        auto result = rn == 31 && (operation == 1 || operation == 2) ? right :
                      operation == 1 ? factory.value(left | right) :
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
        // The rest of the register becomes zero. It is not a part of the number.
        if (size == 32) {
            const auto loc = Registers::getRegister(Registers::D0 + index)->memoryLocation();
            out[MemoryLocationExpression(core::ir::MemoryLocation(loc.domain(), 32, 32)) ^=
                term(std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::CLEARED_BITS, 32))];
        }
        out[high(index) ^= constant(0, 64)];
    }

    /** The upper half of a V register. */
    MemoryLocationExpression high(unsigned index) const {
        return regizter(Registers::getRegister(Registers::V0H + index));
    }

    /** Bits of the lower or upper half of a V register. */
    TermExpression half(unsigned index, unsigned part) const {
        return part ? factory.value(high(index)) : unary(core::ir::UnaryOperator::FLOAT_TO_BITS, fp(index, 64));
    }

    /**
     * Writes a V register as two halves. Vector code mostly copies or clears
     * memory. Two 64-bit halves express this without a vector type in C++.
     */
    void writeVector(unsigned index, TermExpression low, TermExpression upper) const {
        const auto dest = fp(index, 64);
        // Either value can depend on the register itself.
        const MemoryLocationExpression saved(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, 64));
        append[saved ^= std::move(low)];
        append[high(index) ^= std::move(upper)];
        append[dest ^= unary(core::ir::UnaryOperator::BITS_TO_FLOAT, factory.value(saved))];
    }

    TermExpression zero() const { return factory.value(constant(0, 64)); }

    TermExpression unknown(unsigned size) const {
        return term(std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::UNKNOWN, size));
    }

    /** Reads an element of a V register, zero-extended to 64 bits. */
    TermExpression element(unsigned index, unsigned position, unsigned size) const {
        const unsigned offset = position * size;
        auto value = half(index, offset / 64);
        if (offset % 64) value = factory.value(unsigned_(value) >> constant(offset % 64, 64));
        return size == 64 ? value : factory.value(value & constant(lowMask(size), 64));
    }

    /** Copies a zero-extended element to all the elements of 64 bits. */
    TermExpression replicate(const TermExpression &value, unsigned size) const {
        if (size == 64) return value;
        if (size == 32) return factory.value((value << constant(32, 64)) | value);
        return factory.value(value * constant(size == 8 ? 0x0101010101010101ULL : 0x0001000100010001ULL, 64));
    }

    /** Replaces an element. The value is zero-extended to 64 bits. */
    void insertElement(unsigned index, unsigned position, unsigned size, TermExpression value) const {
        const unsigned offset = position * size;
        if (size < 64) {
            if (offset % 64) value = factory.value(value << constant(offset % 64, 64));
            value = factory.value((half(index, offset / 64) & constant(~(lowMask(size) << (offset % 64)), 64)) | value);
        }
        if (offset >= 64) append[high(index) ^= std::move(value)];
        else append[fp(index, 64) ^= unary(core::ir::UnaryOperator::BITS_TO_FLOAT, std::move(value))];
    }

    /** Reads an element of a V register as a number. */
    TermExpression number(unsigned index, unsigned position, unsigned size) const {
        using U = core::ir::UnaryOperator;
        if (!position) return fp(index, size);
        auto bits = element(index, position, size);
        return unary(U::BITS_TO_FLOAT, size == 64 ? bits : factory.value(truncate(std::move(bits), size)));
    }

    /** A whole V register as an argument. */
    TermExpression combine(const std::string &type, const TermExpression &low, const TermExpression &upper) const {
        return helper("vcombine_" + type, {low, upper}, 128);
    }

    /** Writes a V register that a helper function returns. */
    void writeWhole(unsigned index, const std::string &type, const TermExpression &value) const {
        writeVector(index, helper("vget_low_" + type, {value}), helper("vget_high_" + type, {value}));
    }

    /** The operation on numbers, if C++ has a counterpart. The addend comes first. */
    boost::optional<TermExpression> numeric(const std::string &name, const std::vector<TermExpression> &x) const {
        using U = core::ir::UnaryOperator;
        using B = core::ir::BinaryOperator;
        const auto size = x.front().size();
        if (name == "vadd") return binary(B::FLOAT_ADD, x[0], x[1]);
        if (name == "vsub") return binary(B::FLOAT_SUB, x[0], x[1]);
        if (name == "vmul") return binary(B::FLOAT_MUL, x[0], x[1]);
        if (name == "vdiv") return binary(B::FLOAT_DIV, x[0], x[1]);
        if (name == "vabd") return unary(U::FLOAT_ABS, binary(B::FLOAT_SUB, x[0], x[1]));
        if (name == "vfma") return binary(B::FLOAT_FMA, binary(B::FLOAT_MUL, x[1], x[2]), x[0]);
        if (name == "vfms") return binary(B::FLOAT_FMA, binary(B::FLOAT_MUL, unary(U::FLOAT_NEGATE, x[1]), x[2]), x[0]);
        if (name == "vneg") return unary(U::FLOAT_NEGATE, x[0]);
        if (name == "vabs") return unary(U::FLOAT_ABS, x[0]);
        if (name == "vsqrt") return unary(U::FLOAT_SQRT, x[0]);
        if (name == "vrnd") return unary(U::FLOAT_TRUNC, x[0]);
        if (name == "vrndm") return unary(U::FLOAT_FLOOR, x[0]);
        if (name == "vrndp") return unary(U::FLOAT_CEIL, x[0]);
        if (name == "vrnda") return unary(U::FLOAT_ROUND, x[0]);
        // The names of the C library. FMAX returns NaN if any operand is NaN.
        const bool single = size == 32;
        const char *function = name == "vrndn" ? (single ? "roundevenf" : "roundeven") : name == "vrndx" ? "std::rint" : name == "vrndi" ? "std::nearbyint" :
                               name == "vmaxnm" ? "std::fmax" : name == "vminnm" ? "std::fmin" :
                               name == "vmax" ? (single ? "fmaximumf" : "fmaximum") : name == "vmin" ? (single ? "fminimumf" : "fminimum") : nullptr;
        if (function) return helper(function, x, size, core::ir::Helper::FLOATS);
        return boost::none;
    }

    /** The operation on 64-bit elements, if C++ has a counterpart. */
    boost::optional<TermExpression> whole(const VectorOperation &operation, const std::vector<TermExpression> &x) const {
        using U = core::ir::UnaryOperator;
        const std::string name = operation.name, source = operation.source;
        if (operation.type == 'f') {
            if (source == "_s64" || source == "_u64") {
                if (operation.immediate >= 0) return boost::none;
                return unary(U::FLOAT_TO_BITS, unary(source == "_s64" ? U::FLOAT_FROM_SIGNED : U::FLOAT_FROM_UNSIGNED, x[0]));
            }
            std::vector<TermExpression> numbers;
            for (const auto &bits : x) numbers.push_back(unary(U::BITS_TO_FLOAT, bits));
            auto result = numeric(name, numbers);
            if (result) return unary(U::FLOAT_TO_BITS, std::move(*result));
            return boost::none;
        }
        const auto shift = constant(operation.immediate, 64);
        if (name == "vadd") return factory.value(x[0] + x[1]);
        if (name == "vsub") return factory.value(x[0] - x[1]);
        if (name == "vneg") return factory.value(-x[0]);
        if (name == "vshl_n") return factory.value(x[0] << shift);
        if (name == "vshr_n" || name == "vsra_n") {
            // Right shifts permit 64. Use zero or the sign mask in that case.
            const bool all = operation.immediate == 64;
            auto value = operation.type == 's' ? factory.value(signed_(x.back()) >> constant(all ? 63 : operation.immediate, 64)) :
                         all ? zero() : factory.value(unsigned_(x.back()) >> shift);
            return name == "vshr_n" ? value : factory.value(x[0] + value);
        }
        return boost::none;
    }

    /** Extends one 32-bit element to 64 bits. */
    TermExpression extended(const TermExpression &bits, unsigned position, bool isSigned) const {
        if (isSigned) return factory.value(position ? factory.value(signed_(bits) >> constant(32, 64)) :
                                                      factory.value(sign_extend(factory.value(truncate(bits, 32)), 64)));
        return factory.value(position ? factory.value(unsigned_(bits) >> constant(32, 64)) :
                                        factory.value(bits & constant(0xffffffff, 64)));
    }

    // Lane arithmetic works on the two halves of the registers. The helper
    // functions have the names and the meaning of the Arm C Language
    // Extensions, but take and return plain integers with the same bits.
    bool lanes() const {
        using Kind = VectorOperation::Kind;
        using U = core::ir::UnaryOperator;
        VectorOperation operation;
        if (!decodeVectorOperation(word, operation)) return false;
        const bool full = !operation.scalar && word & (1u << 30);
        const unsigned size = operation.size, count = 64 / size;
        const std::string name = operation.name, function = operation.function();
        const auto typeOf = [](char type, unsigned bits) { return type + std::to_string(bits); };
        const auto type = typeOf(operation.type, size);

        // Scalar forms of the same operations.
        auto scalar = [&](unsigned index) {
            return size == 32 ? factory.value(zero_extend(unary(U::FLOAT_TO_BITS, fp(index, 32)), 64)) : half(index, 0);
        };
        auto source = [&](unsigned index, unsigned part) { return operation.scalar ? scalar(index) : half(index, part); };
        if (operation.scalar && operation.type == 'f' && !operation.source[0] && operation.kind == Kind::LANES && size >= 32) {
            std::vector<TermExpression> numbers;
            if (operation.accumulate) numbers.push_back(fp(rd, size));
            numbers.push_back(fp(rn, size));
            if (operation.lane >= 0) numbers.push_back(number(operation.laneRegister, operation.lane, size));
            else if (!operation.unary) numbers.push_back(fp(rm, size));
            if (auto result = numeric(name, numbers)) {
                writeFloat(append, rd, std::move(*result));
                return true;
            }
        }
        auto finish = [&](TermExpression low, TermExpression upper, unsigned bits) {
            if (operation.scalar) {
                if (bits < 64) low = factory.value(low & constant(lowMask(bits), 64));
                writeVector(rd, std::move(low), zero());
            } else {
                writeVector(rd, std::move(low), std::move(upper));
            }
        };
        // The second operand, together with the position of its only used element.
        auto second = [&](std::vector<TermExpression> &arguments, unsigned part) {
            if (operation.lane >= 0) {
                arguments.push_back(half(operation.laneRegister, operation.lane / count));
                if (size < 64) arguments.push_back(immediate(operation.lane % count));
            } else if (!operation.unary) {
                arguments.push_back(source(rm, part));
            }
            if (operation.immediate >= 0) arguments.push_back(immediate(operation.immediate));
        };

        switch (operation.kind) {
            case Kind::LANES: {
                auto compute = [&](unsigned part) -> TermExpression {
                    std::vector<TermExpression> arguments;
                    if (operation.accumulate) arguments.push_back(source(rd, part));
                    arguments.push_back(source(rn, part));
                    if (size == 64) {
                        auto operands = arguments;
                        if (operation.lane >= 0) operands.push_back(half(operation.laneRegister, operation.lane));
                        else if (!operation.unary) operands.push_back(source(rm, part));
                        if (auto result = whole(operation, operands)) return *result;
                    }
                    second(arguments, part);
                    auto named = operation;
                    if (size == 64) named.lane = -1;
                    return helper(named.function(), arguments);
                };
                finish(compute(0), full ? compute(1) : zero(), size);
                break;
            }
            case Kind::PAIRS: {
                auto compute = [&](const TermExpression &left, const TermExpression &right) -> TermExpression {
                    if (size == 64) {
                        auto single = operation;
                        const auto base = "v" + name.substr(2);
                        single.name = base.c_str();
                        if (auto result = whole(single, {left, right})) return *result;
                    }
                    return helper(function, {left, right});
                };
                if (full) finish(compute(half(rn, 0), half(rn, 1)), compute(half(rm, 0), half(rm, 1)), 64);
                else finish(compute(half(rn, 0), half(rm, 0)), zero(), 64);
                break;
            }
            case Kind::ACROSS: {
                const bool wide = name == "vaddlv";
                const unsigned bits = wide ? 2 * size : size;
                auto result = half(rn, 0);
                if (wide) {
                    result = helper(function, {result}, bits);
                    if (full) result = factory.value(result + helper(function, {half(rn, 1)}, bits));
                } else {
                    if (full) result = helper(name.substr(0, name.size() - 1) + "_" + type, {result, half(rn, 1)});
                    result = helper(function, {result}, bits);
                }
                finish(bits < 64 ? factory.value(zero_extend(result, 64)) : result, zero(), 64);
                break;
            }
            case Kind::LONG: {
                const unsigned part = full;
                const char kind = operation.type == 'p' ? 'u' : operation.type;
                const auto n = half(rn, part);
                if (size == 32 && operation.type != 'p' && !operation.scalar) {
                    const bool isSigned = operation.type == 's';
                    const auto m = operation.lane >= 0 ? half(operation.laneRegister, operation.lane / 2) : half(rm, part);
                    auto compute = [&](unsigned position) -> boost::optional<TermExpression> {
                        if (operation.type == 'f') return unary(U::FLOAT_TO_BITS, unary(U::FLOAT_CONVERT, number(rn, 2 * part + position, 32), 64));
                        const auto left = extended(n, position, isSigned);
                        if (name == "vmovl") return left;
                        if (name == "vshll_n") return factory.value(left << constant(operation.immediate, 64));
                        const auto right = extended(m, operation.lane >= 0 ? operation.lane % 2 : position, isSigned);
                        if (name == "vaddl") return factory.value(left + right);
                        if (name == "vsubl") return factory.value(left - right);
                        if (name == "vmull") return factory.value(left * right);
                        if (name == "vmlal") return factory.value(half(rd, position) + factory.value(left * right));
                        if (name == "vmlsl") return factory.value(half(rd, position) - factory.value(left * right));
                        return boost::none;
                    };
                    if (auto low = compute(0)) {
                        writeVector(rd, std::move(*low), std::move(*compute(1)));
                        break;
                    }
                }
                std::vector<TermExpression> arguments;
                if (operation.accumulate) {
                    arguments.push_back(combine(typeOf(kind, 2 * size), half(rd, 0), operation.scalar ? zero() : half(rd, 1)));
                }
                arguments.push_back(n);
                second(arguments, part);
                const auto result = helper(function, arguments, 128);
                const auto wide = typeOf(kind, size == 64 ? 64 : 2 * size);
                finish(helper("vget_low_" + wide, {result}), operation.scalar ? zero() : helper("vget_high_" + wide, {result}), 2 * size);
                break;
            }
            case Kind::WIDE: {
                if (size == 32) {
                    const auto m = half(rm, full);
                    auto compute = [&](unsigned position) {
                        const auto right = extended(m, position, operation.type == 's');
                        return name == "vaddw" ? factory.value(half(rn, position) + right) : factory.value(half(rn, position) - right);
                    };
                    writeVector(rd, compute(0), compute(1));
                } else {
                    const auto wide = typeOf(operation.type, 2 * size);
                    writeWhole(rd, wide, helper(function, {combine(wide, half(rn, 0), half(rn, 1)), half(rm, full)}, 128));
                }
                break;
            }
            case Kind::NARROW: {
                const auto upper = operation.scalar ? zero() : half(rn, 1);
                auto result = zero();
                if (size == 64 && (name == "vmovn" || name == "vshrn_n")) {
                    auto low = half(rn, 0), top = upper;
                    if (operation.immediate >= 0) {
                        low = factory.value(unsigned_(low) >> constant(operation.immediate, 64));
                        top = factory.value(unsigned_(top) >> constant(operation.immediate, 64));
                    }
                    result = factory.value((low & constant(0xffffffff, 64)) | (top << constant(32, 64)));
                } else {
                    std::vector<TermExpression> arguments = {combine(type, half(rn, 0), upper)};
                    if (!operation.unary) arguments.push_back(combine(type, half(rm, 0), half(rm, 1)));
                    if (operation.immediate >= 0) arguments.push_back(immediate(operation.immediate));
                    result = helper(function, arguments);
                }
                if (full) append[high(rd) ^= std::move(result)];
                else finish(std::move(result), zero(), size / 2);
                break;
            }
        }
        return true;
    }

    /** Operations that move elements, and cryptographic operations on whole registers. */
    bool rearrangement() const {
        const bool full = word & (1u << 30);
        const unsigned size = 8u << ((word >> 22) & 3);
        const auto type = "u" + std::to_string(size);
        if ((word & 0xbf208c00) == 0x0e000800) { // UZP, TRN and ZIP
            const unsigned opcode = (word >> 12) & 3;
            const bool second = word & (1u << 14);
            if (!opcode || (size == 64 && !full)) return false;
            if (size == 64) {
                writeVector(rd, half(rn, second), half(rm, second));
                return true;
            }
            const std::string name = opcode == 1 ? "vuzp" : opcode == 2 ? "vtrn" : "vzip";
            const auto same = name + (second ? "2_" : "1_") + type;
            if (!full) {
                writeVector(rd, helper(same, {half(rn, 0), half(rm, 0)}), zero());
            } else if (opcode == 1) {
                writeVector(rd, helper(same, {half(rn, 0), half(rn, 1)}), helper(same, {half(rm, 0), half(rm, 1)}));
            } else if (opcode == 2) {
                writeVector(rd, helper(same, {half(rn, 0), half(rm, 0)}), helper(same, {half(rn, 1), half(rm, 1)}));
            } else {
                writeVector(rd, helper(name + "1_" + type, {half(rn, second), half(rm, second)}),
                                helper(name + "2_" + type, {half(rn, second), half(rm, second)}));
            }
        } else if ((word & 0xbfe08400) == 0x2e000000) { // EXT
            const unsigned position = (word >> 11) & 15, shift = (position % 8) * 8;
            auto part = [&](unsigned index) {
                const unsigned halves = full ? 2 : 1;
                return half(index < halves ? rn : rm, index % halves);
            };
            auto extract = [&](unsigned index) {
                if (!shift) return part(index);
                return factory.value((unsigned_(part(index)) >> constant(shift, 64)) | (part(index + 1) << constant(64 - shift, 64)));
            };
            if (full) writeVector(rd, extract(position / 8), extract(position / 8 + 1));
            else if (position < 8) writeVector(rd, extract(0), zero());
            else return false;
        } else if ((word & 0xbfe08c00) == 0x0e000000) { // TBL, TBX
            const unsigned count = ((word >> 13) & 3) + 1;
            const bool keep = word & (1u << 12);
            const auto name = (keep ? "vqtbx" : "vqtbl") + std::to_string(count) + "_u8";
            auto look = [&](unsigned half_) {
                std::vector<TermExpression> arguments;
                if (keep) arguments.push_back(half(rd, half_));
                for (unsigned i = 0; i < count; ++i) {
                    const unsigned index = (rn + i) & 31;
                    arguments.push_back(combine("u8", half(index, 0), half(index, 1)));
                }
                arguments.push_back(half(rm, half_));
                return helper(name, arguments);
            };
            writeVector(rd, look(0), full ? look(1) : zero());
        } else if ((word & 0xffff0c00) == 0x4e280800) { // AES
            const unsigned opcode = (word >> 12) & 15;
            const auto n = combine("u8", half(rn, 0), half(rn, 1)), d = combine("u8", half(rd, 0), half(rd, 1));
            switch (opcode) {
                case 4: writeWhole(rd, "u8", helper("vaeseq_u8", {d, n}, 128)); break;
                case 5: writeWhole(rd, "u8", helper("vaesdq_u8", {d, n}, 128)); break;
                case 6: writeWhole(rd, "u8", helper("vaesmcq_u8", {n}, 128)); break;
                case 7: writeWhole(rd, "u8", helper("vaesimcq_u8", {n}, 128)); break;
                default: return false;
            }
        } else if ((word & 0xffe08c00) == 0x5e000000 || (word & 0xffff0c00) == 0x5e280800) { // SHA-1 and SHA-256
            static const char *const three[] = {"vsha1cq_u32", "vsha1pq_u32", "vsha1mq_u32", "vsha1su0q_u32",
                                                "vsha256hq_u32", "vsha256h2q_u32", "vsha256su1q_u32", nullptr};
            const bool two = word & 0x800;
            const unsigned opcode = two ? (word >> 12) & 15 : (word >> 12) & 7;
            const auto n = combine("u32", half(rn, 0), half(rn, 1)), d = combine("u32", half(rd, 0), half(rd, 1));
            const auto single = unary(core::ir::UnaryOperator::FLOAT_TO_BITS, fp(rn, 32));
            if (!two) {
                if (!three[opcode]) return false;
                const auto m = combine("u32", half(rm, 0), half(rm, 1));
                writeWhole(rd, "u32", helper(three[opcode], {d, opcode < 3 ? single : n, m}, 128));
            } else if (opcode == 0) {
                writeVector(rd, factory.value(zero_extend(helper("vsha1h_u32", {single}, 32), 64)), zero());
            } else if (opcode < 3) {
                writeWhole(rd, "u32", helper(opcode == 1 ? "vsha1su1q_u32" : "vsha256su0q_u32", {d, n}, 128));
            } else {
                return false;
            }
        } else if ((word & 0xff3f0c00) == 0x7e300800 || (word & 0xfffffc00) == 0x5ef1b800) { // Scalar, both elements
            const unsigned opcode = (word >> 12) & 15;
            if (!(word & (1u << 29))) {
                writeVector(rd, factory.value(half(rn, 0) + half(rn, 1)), zero());
                return true;
            }
            const unsigned bits = word & (1u << 22) ? 64 : 32;
            const bool minimum = word & (1u << 23);
            const char *name = opcode == 13 ? "vadd" : opcode == 12 ? (minimum ? "vminnm" : "vmaxnm") :
                               opcode == 15 ? (minimum ? "vmin" : "vmax") : nullptr;
            if (!name) return false;
            writeFloat(append, rd, std::move(*numeric(name, {number(rn, 0, bits), number(rn, 1, bits)})));
        } else {
            return false;
        }
        return true;
    }

    /** CRC32 and CRC32C. */
    bool checksum() const {
        if ((word & 0x7fe0e000) != 0x1ac04000) return false;
        const unsigned scale = (word >> 10) & 3;
        if ((scale == 3) != (width == 64)) return false;
        const char letter[] = {'b', 'h', 'w', 'd'};
        const auto name = std::string(word & 0x1000 ? "__crc32c" : "__crc32") + letter[scale];
        auto data = read(rm, width);
        if (scale < 2) data = factory.value(truncate(std::move(data), 8u << scale));
        write(rd, helper(name, {read(rn, 32), data}, 32));
        return true;
    }

    // Vector operations without lanes, and moves between lanes and general
    // registers.
    bool vector() const {
        const bool full = word & (1u << 30);
        const bool op = word & (1u << 29);
        const unsigned imm5 = (word >> 16) & 31;
        const unsigned log = imm5 & 1 ? 0 : imm5 & 2 ? 1 : imm5 & 4 ? 2 : 3;
        const unsigned size = 8u << log, position = imm5 >> (log + 1);
        auto both = [&](const std::function<TermExpression(unsigned)> &compute) {
            writeVector(rd, compute(0), full ? compute(1) : zero());
        };

        if ((word & 0x9ff80c00) == 0x0f000400) { // MOVI, MVNI, ORR, BIC and FMOV, immediate
            const Bits imm8 = ((word >> 11) & 0xe0) | ((word >> 5) & 31);
            const unsigned mode = (word >> 12) & 15;
            Bits value = 0;
            if (mode < 8) value = (imm8 << ((mode >> 1) * 8)) * 0x0000000100000001ULL;
            else if (mode < 12) value = (imm8 << (((mode >> 1) & 1) * 8)) * 0x0001000100010001ULL;
            else if (mode == 12) value = ((imm8 << 8) | 0xff) * 0x0000000100000001ULL;
            else if (mode == 13) value = ((imm8 << 16) | 0xffff) * 0x0000000100000001ULL;
            else if (mode == 14 && !op) value = imm8 * 0x0101010101010101ULL;
            else if (mode == 14) {
                for (unsigned byte = 0; byte < 8; ++byte) if (imm8 & (1u << byte)) value |= Bits(0xff) << (byte * 8);
            } else if (!op) {
                value = (((imm8 & 0x80) << 24) | (imm8 & 0x40 ? 0x3e000000 : 0x40000000) | ((imm8 & 0x3f) << 19)) *
                        0x0000000100000001ULL;
            } else if (full) {
                value = ((imm8 & 0x80) << 56) | (imm8 & 0x40 ? 0x3fc0000000000000ULL : 0x4000000000000000ULL) |
                        ((imm8 & 0x3f) << 48);
            } else {
                return false;
            }
            const auto imm = constant(op && mode < 14 ? ~value : value, 64);
            if (mode < 12 && (mode & 1)) {
                both([&](unsigned part) {
                    return op ? factory.value(half(rd, part) & imm) : factory.value(half(rd, part) | imm);
                });
            } else {
                both([&](unsigned) { return factory.value(imm); });
            }
        } else if ((word & 0x9f20fc00) == 0x0e201c00) { // Bitwise, three registers
            const unsigned kind = ((word >> 22) & 3) | (op ? 4 : 0);
            both([&](unsigned part) -> TermExpression {
                if (rn == rm && kind == 2) return half(rn, part);  // MOV
                if (rn == rm && kind == 4) return zero();
                const auto n = half(rn, part), m = half(rm, part), d = half(rd, part);
                switch (kind) {
                    case 0: return factory.value(n & m);
                    case 1: return factory.value(n & ~m);
                    case 2: return factory.value(n | m);
                    case 3: return factory.value(n | ~m);
                    case 4: return factory.value(n ^ m);
                    case 5: return factory.value((n & d) | (m & ~d)); // BSL
                    case 6: return factory.value((n & m) | (d & ~m)); // BIT
                    default: return factory.value((d & m) | (n & ~m)); // BIF
                }
            });
        } else if ((word & 0xbffffc00) == 0x2e205800) { // NOT
            both([&](unsigned part) { return factory.value(~half(rn, part)); });
        } else if ((word & 0xdfe0fc00) == 0x4ee08400) { // ADD, SUB .2D
            both([&](unsigned part) {
                return op ? factory.value(half(rn, part) - half(rm, part)) : factory.value(half(rn, part) + half(rm, part));
            });
        } else if ((word & 0xbfe0fc00) == 0x0e000c00 && imm5 & 15 && (size < 64 || full)) { // DUP, general
            auto value = size == 64 ? read(rn, 64) : factory.value(zero_extend(read(rn, 32), 64));
            if (size < 32) value = factory.value(value & constant(lowMask(size), 64));
            value = replicate(value, size);
            both([&](unsigned) { return value; });
        } else if ((word & 0xbfe0fc00) == 0x0e000400 && imm5 & 15 && (size < 64 || full)) { // DUP, element
            const auto value = replicate(element(rn, position, size), size);
            both([&](unsigned) { return value; });
        } else if ((word & 0xffe0fc00) == 0x5e000400 && imm5 & 15) { // DUP, scalar
            writeVector(rd, element(rn, position, size), zero());
        } else if (((word & 0xffe0fc00) == 0x4e001c00 || (word & 0xffe08400) == 0x6e000400) && imm5 & 15) { // INS
            auto value = op ? element(rn, ((word >> 11) & 15) >> log, size) :
                         size == 64 ? read(rn, 64) : factory.value(zero_extend(read(rn, 32), 64));
            if (!op && size < 32) value = factory.value(value & constant(lowMask(size), 64));
            insertElement(rd, position, size, std::move(value));
        } else if ((word & 0xbfe0fc00) == 0x0e003c00 && imm5 & 15 && full == (size == 64)) { // UMOV
            write(rd, element(rn, position, size));
        } else if ((word & 0xbfe0fc00) == 0x0e002c00 && imm5 & 7 && (size < 32 || full)) { // SMOV
            write(rd, sign_extend(truncate(element(rn, position, size), size), full ? 64 : 32));
        } else {
            return false;
        }
        return true;
    }

    /** LD1 to LD4 and ST1 to ST4. */
    bool structures() const {
        const bool multiple = (word & 0xbf000000) == 0x0c000000;
        if (!multiple && (word & 0xbf000000) != 0x0d000000) return false;
        const bool full = word & (1u << 30);
        const bool load = word & (1u << 22);
        const bool update = word & (1u << 23);
        const unsigned opcode = (word >> 12) & 15;
        unsigned count = 1, bytes = full ? 16 : 8;
        bool plain = false;
        if (multiple) {
            switch (opcode) {
                case 0: count = 4; break;                    // LD4
                case 2: count = 4; plain = true; break;      // LD1, four registers
                case 4: count = 3; break;                    // LD3
                case 6: count = 3; plain = true; break;
                case 7: plain = true; break;
                case 8: count = 2; break;                    // LD2
                case 10: count = 2; plain = true; break;
                default: return false;
            }
        } else {
            const unsigned scale = opcode >> 2;
            count = ((opcode & 2) | ((word >> 21) & 1)) + 1;
            bytes = scale == 0 ? 1 : scale == 1 ? 2 : scale == 2 ? ((word >> 10) & 1 ? 8 : 4) : 1u << ((word >> 10) & 3);
        }
        if (!update && (rm || (multiple && (word & 0x200000)))) return false;

        const auto base = read(rn, 64, true);
        if (plain) {
            using U = core::ir::UnaryOperator;
            for (unsigned i = 0; i < count; ++i) {
                const unsigned reg = (rd + i) & 31;
                const auto low = dereference(base + constant(i * bytes, 64), 64);
                const auto upper = dereference(base + constant(i * bytes + 8, 64), 64);
                if (load) {
                    append[fp(reg, 64) ^= unary(U::BITS_TO_FLOAT, factory.value(low))];
                    if (full) append[high(reg) ^= upper];
                    else append[high(reg) ^= zero()];
                } else {
                    append[low ^= half(reg, 0)];
                    if (full) append[upper ^= high(reg)];
                }
            }
        } else {
            interleaved(base, count, multiple, bytes);
        }
        if (update) {
            if (rm == 31) write(rn, base + constant(count * bytes, 64), true);
            else write(rn, base + read(rm, 64), true);
        }
        return true;
    }

    /** Transfers of single elements, copies of an element, and structures with several members. */
    void interleaved(const TermExpression &base, unsigned count, bool multiple, unsigned bytes) const {
        using U = core::ir::UnaryOperator;
        const bool full = word & (1u << 30), load = word & (1u << 22);
        auto memory = [&](unsigned offset, unsigned size) { return dereference(base + constant(offset, 64), size); };
        auto reg = [&](unsigned i) { return (rd + i) & 31; };
        if (!multiple) {
            const unsigned size = bytes * 8;
            const unsigned scale = (word >> 14) & 3;
            // Q, S and the size field select the element.
            const unsigned index = ((full ? 8 : 0) | ((word >> 10) & 7)) / bytes;
            for (unsigned i = 0; i < count; ++i) {
                const auto place = memory(i * bytes, size);
                auto extend = [&] { return size == 64 ? factory.value(place) : factory.value(zero_extend(place, 64)); };
                if (scale == 3) { // LD1R to LD4R
                    const MemoryLocationExpression saved(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 64, 64));
                    append[saved ^= replicate(extend(), size)];
                    writeVector(reg(i), factory.value(saved), full ? factory.value(saved) : zero());
                } else if (load) {
                    insertElement(reg(i), index, size, extend());
                } else {
                    const auto value = element(reg(i), index, size);
                    append[place ^= size == 64 ? value : factory.value(truncate(value, size))];
                }
            }
            return;
        }

        const unsigned size = 8u << ((word >> 10) & 3);
        const auto type = "_u" + std::to_string(size);
        // Each half of the registers belongs to a separate block of memory.
        for (unsigned part = 0; part < (full ? 2 : 1); ++part) {
            std::vector<TermExpression> words;
            for (unsigned i = 0; i < count; ++i) {
                words.push_back(load ? factory.value(memory((part * count + i) * 8, 64)) : half(reg(i), part));
            }
            for (unsigned i = 0; i < count; ++i) {
                auto value = words[i];
                if (size < 64 && count == 2) {
                    value = helper((load ? "vuzp" : "vzip") + std::to_string(i + 1) + type, words);
                } else if (size < 64) {
                    auto arguments = words;
                    arguments.push_back(immediate(i));
                    value = helper((load ? "__deinterleave" : "__interleave") + std::to_string(count) + type, arguments);
                }
                if (!load) append[memory((part * count + i) * 8, 64) ^= std::move(value)];
                else if (part) append[high(reg(i)) ^= std::move(value)];
                else append[fp(reg(i), 64) ^= unary(U::BITS_TO_FLOAT, std::move(value))];
            }
        }
        for (unsigned i = 0; load && !full && i < count; ++i) append[high(reg(i)) ^= zero()];
    }

    /** The register gets a new, unknown value. */
    void forget(unsigned index) const {
        append[fp(index, 64) ^= unknown(64)];
        append[high(index) ^= unknown(64)];
    }

    // Keep an instruction as assembly text. Its destination must not keep
    // the previous value, or the code after it silently uses a stale result.
    void opaque() const {
        using Assembly = core::ir::InlineAssembly;
        const bool simd = ((word >> 25) & 7) == 7;
        const bool data = ((word >> 25) & 7) == 5;
        const bool systemRead = (word & 0xfff00000) == 0xd5300000 || (word & 0xfff80000) == 0xd5280000; // MRS, SYSL
        append(std::make_unique<Assembly>(simd || data || systemRead ? Assembly::Role::Computation : Assembly::Role::Opaque));
        if (systemRead || data) {
            write(rd, unknown(64));
        } else if (simd) {
            const bool scalar = (word & 0x5f000000) == 0x1e000000;
            if (scalar && !(word & 0x200000)) {
                // Conversions between fixed-point and floating-point values.
                if (((word >> 16) & 7) < 2) write(rd, unknown(64));
                else forget(rd);
            } else if (scalar && !(word & 0xfc00)) {
                // FCVT* and FMOV. Only SCVTF, UCVTF and FMOV (3 and 7) write a V register.
                const unsigned kind = (word >> 16) & 7;
                if (kind == 2 || kind == 3 || kind == 7) forget(rd);
                else write(rd, unknown(64));
            } else if (scalar && ((word & 0x3c00) == 0x2000 || (word & 0xc00) == 0x400)) {
                // Comparisons write the flags.
                append[regizter(Registers::nf()) ^= unknown(1)];
                append[regizter(Registers::zf()) ^= unknown(1)];
                append[regizter(Registers::cf()) ^= unknown(1)];
                append[regizter(Registers::vf()) ^= unknown(1)];
                comparisonsFromFlags(append);
            } else {
                forget(rd);
            }
        }
    }

    /**
     * Exclusive, ordered and atomic accesses. The memory order itself is not
     * a part of a plain C++ access, as in the output of other decompilers.
     */
    bool synchronization() {
        const unsigned size = 8u << (word >> 30);
        const unsigned status = rm;
        const auto address = read(rn, 64, true);
        auto value = [&](unsigned reg) {
            auto result = read(reg, size == 64 ? 64 : 32);
            return size < 32 ? factory.value(truncate(result, size)) : result;
        };
        if ((word & 0x3fff7c00) == 0x08df7c00 || (word & 0x3ffffc00) == 0x38bfc000 || // LDAR, LDLAR, LDAPR
            (word & 0x3fff7c00) == 0x085f7c00) {                                     // LDXR, LDAXR
            write(rd, dereference(address, size));
        } else if ((word & 0x3fff7c00) == 0x089f7c00) { // STLR, STLLR
            append[dereference(address, size) ^= value(rd)];
        } else if ((word & 0xbfff0000) == 0x887f0000 && rd != ((word >> 10) & 31)) { // LDXP, LDAXP
            const unsigned pair = word & (1u << 30) ? 64 : 32;
            const MemoryLocationExpression saved(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, 64));
            append[saved ^= address];
            const auto base = factory.value(saved);
            write(rd, dereference(base, pair));
            write((word >> 10) & 31, dereference(base + constant(pair / 8, 64), pair));
        } else if ((word & 0x3fe07c00) == 0x08007c00 || (word & 0xbfe00000) == 0x88200000) { // STXR, STXP
            const bool paired = word & 0x00200000;
            auto *next = program->createBasicBlock(pc + 4);
            Block commit(factory, program->createBasicBlock(), instruction);
            const MemoryLocationExpression failed(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, 32));
            append[failed ^= term(std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::ARM_EXCLUSIVE_FAILED, 32))];
            write(status, factory.value(failed));
            append[jump(factory.value(failed) == constant(0, 32), commit.basicBlock(), next)];
            if (paired) {
                const unsigned pair = word & (1u << 30) ? 64 : 32;
                commit[dereference(address, pair) ^= read(rd, pair)];
                commit[dereference(address + constant(pair / 8, 64), pair) ^= read((word >> 10) & 31, pair)];
            } else {
                commit[dereference(address, size) ^= value(rd)];
            }
            commit[jump(next)];
        } else if ((word & 0x3f200c00) == 0x38200000 && instruction->isAtomic()) { // LDADD, LDCLR, LDEOR, LDSET, SWP
            const MemoryLocationExpression old(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, size));
            const auto operand = value(rm), previous = factory.value(old);
            append[old ^= dereference(address, size)];
            const auto memory = dereference(address, size);
            switch (word & 0x8000 ? 4 : (word >> 12) & 3) {
                case 0: append[memory ^= previous + operand]; break;
                case 1: append[memory ^= previous & ~operand]; break;
                case 2: append[memory ^= previous ^ operand]; break;
                case 3: append[memory ^= previous | operand]; break;
                default: append[memory ^= operand]; break;
            }
            write(rd, previous);
        } else if ((word & 0x3fa07c00) == 0x08a07c00) { // CAS
            const MemoryLocationExpression old(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, size));
            auto *next = program->createBasicBlock(pc + 4);
            Block equal(factory, program->createBasicBlock(), instruction);
            Block done(factory, program->createBasicBlock(), instruction);
            append[old ^= dereference(address, size)];
            append[jump(factory.value(old) == value(rm), equal.basicBlock(), done.basicBlock())];
            equal[dereference(address, size) ^= value(rd)];
            equal[jump(done.basicBlock())];
            writeTo(done, rm, factory.value(old));
            done[jump(next)];
        } else {
            return false;
        }
        return true;
    }

    /** Barriers, hints and prefetches. They change no register. */
    bool isHint() const {
        if ((word & 0xfffff01f) == 0xd503301f) return true; // DMB, DSB, ISB, SB, CLREX
        if ((word & 0xfffff01f) == 0xd503201f) {
            // PAC instructions in this space write X17 or X30. Removing the
            // signature from a return address keeps its value.
            const unsigned hint = (word >> 5) & 127;
            return hint < 7 || hint == 29 || hint == 31 || hint >= 32 || hint == 16 || hint == 17 || hint == 20;
        }
        return (word & 0xffc00000) == 0xf9800000 || (word & 0xffe00c00) == 0xf8800000 || // PRFM
               (word & 0xffe00c00) == 0xf8a00800 || (word & 0xff000000) == 0xd8000000;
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
        } else if ((word & 0x7fbe0000) == 0x1e020000 || (word & 0x7fbe0000) == 0x1e180000) {
            // SCVTF, UCVTF, FCVTZS and FCVTZU with a fixed point. A
            // multiplication by a power of two does not round the number.
            const unsigned fraction = 64 - ((word >> 10) & 63);
            if (fraction > width) return false;
            const Bits scale = size == 32 ? Bits(127 + fraction) << 23 : Bits(1023 + fraction) << 52;
            auto factor = unary(U::FLOAT_VALUE, factory.value(constant(scale, size)));
            if (word & (1u << 19)) {
                if (rd != 31) {
                    truncateAndSaturate(factory, program, instruction, append, binary(B::FLOAT_MUL, fp(rn, size), std::move(factor)),
                        width, word & (1u << 16), [&](const Block &out, TermExpression result) {
                            writeTo(out, rd, std::move(result));
                        });
                }
            } else {
                auto input = unary(word & (1u << 16) ? U::FLOAT_FROM_UNSIGNED : U::FLOAT_FROM_SIGNED, read(rn, width), size);
                put(binary(B::FLOAT_DIV, std::move(input), std::move(factor)));
            }
        } else if (conversion == 0x1e380000 || conversion == 0x1e300000 || conversion == 0x1e200000 ||
                   conversion == 0x1e280000 || conversion == 0x1e240000) {
            // FCVT{Z,M,N,P,A}{S,U} to W/X. Apply directed rounding before
            // checking saturation.
            if (rd != 31) {
                auto input = fp(rn, size);
                if (conversion == 0x1e300000) input = unary(U::FLOAT_FLOOR, std::move(input));
                if (conversion == 0x1e280000) input = unary(U::FLOAT_CEIL, std::move(input));
                if (conversion == 0x1e240000) input = unary(U::FLOAT_ROUND, std::move(input));
                if (conversion == 0x1e200000) input = *numeric("vrndn", {input});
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
        } else if (rounding == 0x1e244000 || rounding == 0x1e274000 || rounding == 0x1e27c000) { // FRINTN, FRINTX, FRINTI
            put(*numeric(rounding == 0x1e244000 ? "vrndn" : rounding == 0x1e274000 ? "vrndx" : "vrndi", {fp(rn, size)}));
        } else if ((word & 0xffa0cc00) == 0x1e204800) {
            static const char *const operations[] = {"vmax", "vmin", "vmaxnm", "vminnm"};
            put(*numeric(operations[(word >> 12) & 3], {fp(rn, size), fp(rm, size)}));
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
        const bool quad = scalar && (pair ? word >> 30 == 2 : word >> 30 == 0 && operation >= 2);
        const unsigned size = quad ? 128 : pair ? ((word & (scalar ? 0x40000000u : 0x80000000u)) ? 64 : 32) : 8u << (word >> 30);
        const bool load = pair || quad ? (operation & 1) : operation != 0;
        const bool update = mode == 1 || mode == 3;
        const bool signedPair = !scalar && pair && (word & (1u << 30));
        const bool narrow = scalar && !quad && !pair && size < 32; // B and H
        if (scalar && !quad && (pair ? (word >> 31) != 0 : operation >= 2)) return false;
        if (signedPair && (!load || size != 32 || mode == 0)) return false;
        if (form == Addressing::Unscaled && mode == 2) return false; // unprivileged transfer
        if (indexed && !(word & (1u << 14))) return false; // reserved extension
        if (!pair && !quad && operation >= 2 && size == 64) return false; // prefetch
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
                index = factory.value(index << constant(quad ? 4 : word >> 30, 64));
            }
            base = factory.value(base + index);
        }
        auto transfer = [&](unsigned reg, std::int64_t delta) {
            const auto address = delta ? factory.value(base + constant(delta, 64)) : base;
            if (quad) {
                using U = core::ir::UnaryOperator;
                const auto low = dereference(address, 64);
                const auto upper = dereference(base + constant(delta + 8, 64), 64);
                if (load) {
                    append[fp(reg, 64) ^= unary(U::BITS_TO_FLOAT, factory.value(low))];
                    append[high(reg) ^= upper];
                } else {
                    append[low ^= half(reg, 0)];
                    append[upper ^= high(reg)];
                }
            } else if (narrow) {
                using U = core::ir::UnaryOperator;
                const auto mem = dereference(address, size);
                if (load) writeVector(reg, factory.value(zero_extend(mem, 64)), zero());
                else append[mem ^= factory.value(truncate(unary(U::FLOAT_TO_BITS, fp(reg, 64)), size))];
            } else if (scalar) {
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
        // Landing pads, and signatures of return addresses. They protect the
        // program and have no counterpart in C++.
        if (instruction->entryMarker() || instruction->isAuthentication()) return;
        if (isHint()) {
            append(std::make_unique<core::ir::InlineAssembly>(core::ir::InlineAssembly::Role::Barrier));
            return;
        }
        if ((word & 0xffe0001f) == 0xd4200000 || (word & 0xffe0001f) == 0xd4400000) {
            // BRK and HLT. Compilers end impossible paths with a trap.
            // Falling through would continue into an unrelated function.
            append(std::make_unique<core::ir::InlineAssembly>());
            append[halt()];
            return;
        }
        if (instruction->isAuthenticatedBranch()) {
            // RETAA uses X30. The other forms differ from BR and BLR in the
            // signature check only.
            const auto target = read(word & 0x400000 ? 30 : rn, 64);
            if ((word & 0x600000) == 0x200000) {
                append[call(target)];
                write(30, constant(pc + 4, 64));
            } else {
                append[jump(target)];
            }
            return;
        }
        if ((word & 0xffffffe0) == 0xd53bd040 && rd != 31) { // MRS Xt, TPIDR_EL0
            write(rd, term(std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::ARM_THREAD_ID, 64)));
            return;
        }
        if ((word & 0xffffffe0) == 0xd53b4200) { // MRS Xt, NZCV
            auto flag = [&](const core::arch::Register *reg, int bit) {
                return zero_extend(regizter(reg), 64) << constant(bit, 64);
            };
            write(rd, flag(Registers::nf(), 31) | flag(Registers::zf(), 30) | flag(Registers::cf(), 29) | flag(Registers::vf(), 28));
            return;
        }
        if ((word & 0xffffffe0) == 0xd51b4200) { // MSR NZCV, Xt
            auto flag = [&](int bit) { return ~((read(rd, 64) & constant(ConstantValue(1) << bit, 64)) == constant(0, 64)); };
            append[regizter(Registers::nf()) ^= flag(31)];
            append[regizter(Registers::zf()) ^= flag(30)];
            append[regizter(Registers::cf()) ^= flag(29)];
            append[regizter(Registers::vf()) ^= flag(28)];
            comparisonsFromFlags(append);
            return;
        }
        if (scalarInteger() || vector() || structures() || synchronization()) return;
        if (((word & 0x7e000000) == 0x1e000000 || (word & 0xdfbffc00) == 0x5e21d800) && scalarFloat()) return;
        if (lanes() || rearrangement() || checksum()) return;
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
            write(rd, term(std::make_unique<core::ir::Constant>(SizedValue(64, target), true)));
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
            if (shift && rn == rm) {
                write(rd, rotate(low, immediate(shift)));
            } else if (shift) {
                write(rd, (unsigned_(low) >> constant(shift, width)) |
                          (read(rn, width) << constant(width - shift, width)));
            } else {
                write(rd, std::move(low));
            }
        } else if ((word & 0x1f800000) == 0x13000000 && ((word >> 29) & 3) != 3 &&
                   ((word >> 16) & 63) < width && ((word >> 10) & 63) < width) {
            bitfield();
        } else if ((word & 0xbf000000) == 0x1c000000) {
            // Scalar S/D literal load.
            const auto address = constant(pc + signedField((word >> 5) & 0x7ffff, 19) * 4, 64);
            auto source = factory.value(dereference(address, word & (1u << 30) ? 64 : 32));
            writeFloat(append, rd, unary(core::ir::UnaryOperator::FLOAT_VALUE, std::move(source)));
        } else if ((word & 0xff000000) == 0x9c000000) { // Q literal
            const auto address = pc + signedField((word >> 5) & 0x7ffff, 19) * 4;
            writeVector(rd, factory.value(dereference(constant(address, 64), 64)), factory.value(dereference(constant(address + 8, 64), 64)));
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
            opaque();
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

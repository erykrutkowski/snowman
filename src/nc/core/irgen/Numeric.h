/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include "Expressions.h"
#include <nc/common/BitTwiddling.h>
#include <nc/core/arch/Instruction.h>
#include <nc/core/ir/Program.h>

namespace nc { namespace core { namespace irgen { namespace expressions {

/** Operators selected by instruction fields after both operand sizes are known. */
inline TermExpression unary(ir::UnaryOperator::OperatorKind kind, TermExpression value, SmallBitSize size = 0) {
    if (!size) size = value.size();
    return term(std::make_unique<ir::UnaryOperator>(kind, std::move(value.term()), size));
}

inline TermExpression binary(ir::BinaryOperator::OperatorKind kind, TermExpression left, TermExpression right,
                             SmallBitSize size = 0) {
    if (!size) size = left.size();
    return term(std::make_unique<ir::BinaryOperator>(kind, std::move(left.term()), std::move(right.term()), size));
}

/** ARM FPToFixed with zero fractional bits and rounding toward zero.
 * The host cast is defined only inside the guarded interval. Use powers
 * of two for the limits, since e.g. float(INT32_MAX) rounds to 2^31.
 */
template<class Factory, class Write>
void truncateAndSaturate(Factory &factory, ir::Program *program, const arch::Instruction *instruction,
                         const ExpressionFactoryCallback<Factory> &out, TermExpression input,
                         SmallBitSize width, bool uns, Write write) {
    using Block = ExpressionFactoryCallback<Factory>;
    using B = ir::BinaryOperator;
    using U = ir::UnaryOperator;
    const auto size = input.size();
    const int power = uns ? width : width - 1;
    const ConstantValue limit = ConstantValue((size == 32 ? 127 : 1023) + power) << (size == 32 ? 23 : 52);
    auto fp = [&](ConstantValue bits) { return term(std::make_unique<ir::Constant>(SizedValue(size, bits))); };
    auto integer = [&](ConstantValue bits) { return term(std::make_unique<ir::Constant>(SizedValue(width, bits))); };
    auto *next = program->createBasicBlock(instruction->endAddr());
    Block zero(factory, program->createBasicBlock(), instruction);
    Block checkHigh(factory, program->createBasicBlock(), instruction);
    Block high(factory, program->createBasicBlock(), instruction);
    Block normal(factory, program->createBasicBlock(), instruction);
    if (uns) {
        // The ordered comparison also routes NaNs to zero.
        out[jump(binary(B::FLOAT_LESS, fp(0), input, 1), checkHigh.basicBlock(), zero.basicBlock())];
    } else {
        Block checkLow(factory, program->createBasicBlock(), instruction);
        Block low(factory, program->createBasicBlock(), instruction);
        out[jump(unary(U::FLOAT_IS_NAN, input, 1), zero.basicBlock(), checkLow.basicBlock())];
        auto minimum = fp(limit | (ConstantValue(1) << (size - 1)));
        checkLow[jump(binary(B::FLOAT_LESS_OR_EQUAL, input, minimum, 1), low.basicBlock(), checkHigh.basicBlock())];
        write(low, integer(ConstantValue(1) << (width - 1)));
        low[jump(next)];
    }
    checkHigh[jump(binary(B::FLOAT_LESS_OR_EQUAL, fp(limit), input, 1), high.basicBlock(), normal.basicBlock())];
    write(zero, integer(0));
    write(high, integer(bitMask<ConstantValue>(power)));
    write(normal, unary(uns ? U::FLOAT_TO_UNSIGNED : U::FLOAT_TO_SIGNED, input, width));
    zero[jump(next)];
    high[jump(next)];
    normal[jump(next)];
}

}}}} // namespace nc::core::irgen::expressions

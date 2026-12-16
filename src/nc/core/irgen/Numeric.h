/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include "Expressions.h"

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

}}}} // namespace nc::core::irgen::expressions

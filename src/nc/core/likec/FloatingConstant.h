/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/common/SizedValue.h>

#include "Expression.h"
#include "Types.h"

namespace nc { namespace core { namespace likec {

/** IEEE binary32 or binary64 constant, including the original sign and NaN payload. */
class FloatingConstant: public Expression {
    SizedValue bits_;
    const FloatType *type_;

public:
    FloatingConstant(SizedValue bits, const FloatType *type):
        Expression(FLOATING_CONSTANT), bits_(bits), type_(type) {
        assert((bits.size() == 32 || bits.size() == 64) && bits.size() == type->size());
    }

    const SizedValue &bits() const { return bits_; }
    const FloatType *type() const { return type_; }
};

}}} // namespace nc::core::likec

NC_SUBCLASS(nc::core::likec::Expression, nc::core::likec::FloatingConstant, nc::core::likec::Expression::FLOATING_CONSTANT)

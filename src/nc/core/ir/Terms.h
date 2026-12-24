/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

/* * SmartDec decompiler - SmartDec is a native code to C/C++ decompiler
 * Copyright (C) 2015 Alexander Chernov, Katerina Troshina, Yegor Derevenets,
 * Alexander Fokin, Sergey Levin, Leonid Tsvetkov
 *
 * This file is part of SmartDec decompiler.
 *
 * SmartDec decompiler is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * SmartDec decompiler is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with SmartDec decompiler.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <nc/config.h>

#include <memory>
#include <string>
#include <vector>

#include <nc/common/SizedValue.h>

#include "Term.h"

namespace nc {
namespace core {
namespace ir {

/**
 * Constant integer.
 */
class Constant: public Term {
    ConstantValue value_; ///< Value of the constant.
    bool address_; ///< Whether the instruction computes an address.

public:
    /**
     * Class constructor.
     *
     * \param[in] value   Value of the constant.
     * \param[in] address Whether the constant is an address for sure, e.g.
     *                    because it is relative to the program counter.
     */
    Constant(const SizedValue &value, bool address = false):
        Term(INT_CONST, value.size()), value_(value.value()), address_(address) {}

    /**
     * \return True if the constant is an address for sure.
     */
    bool isAddress() const { return address_; }

    /**
     * \return Value of the constant.
     */
    SizedValue value() const { return SizedValue(size(), value_, SizedValue::exact); }

    /**
     * Sets the value of the constant.
     *
     * \param[in] value New value. It is truncated to the lower size() bits.
     */
    void setValue(ConstantValue value) { value_ = bitTruncate(value, size()); }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/**
 * Term representing a special value.
 */
class Intrinsic: public Term {
    int intrinsicKind_;     ///< Kind of this intrinsic.

public:
    /**
     * Intrinsic kinds.
     */
    enum {
        UNKNOWN,            ///< Unknown intrinsic.
        UNDEFINED,          ///< Undefined value, generally not a stack offset.
        ZERO_STACK_OFFSET,  ///< Undefined value, zero stack offset.
        RETURN_ADDRESS,     ///< Return address (e.g. saved by a call instruction).
        ARM_THREAD_ID,      ///< Read TPIDRURO (32 bits) or TPIDR_EL0 (64 bits).
        ARM_EXCLUSIVE_FAILED, ///< One if a store-exclusive lost its reservation, else zero.
        EXCEPTION_OBJECT,   ///< Pointer to the exception that a handler gets.
        CLEARED_BITS,       ///< Zero in the rest of a register after a write to its lower part.
        EXCEPTION_SELECTOR, ///< Number of the matching type that a handler gets, zero for a cleanup.
    };

    /**
     * Constructor.
     *
     * \param[in] intrinsicKind Type of this intrinsic.
     * \param[in] size          Size of this term's value in bits.
     */
    Intrinsic(int intrinsicKind, SmallBitSize size):
        Term(INTRINSIC, size), intrinsicKind_(intrinsicKind)
    {}

    /**
     * \return Kind of this intrinsic.
     */
    int intrinsicKind() const { return intrinsicKind_; }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/**
 * Reference to some abstract memory location (e.g. register).
 */
class MemoryLocationAccess: public Term {
    MemoryLocation memoryLocation_; ///< Accessed memory location.

public:
    /**
     * Class constructor.
     *
     * \param[in] memoryLocation Referenced memory location.
     */
    MemoryLocationAccess(const MemoryLocation &memoryLocation);

    /**
     * \return Referenced memory location.
     */
    const MemoryLocation &memoryLocation() const { return memoryLocation_; }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/**
 * Dereference of a memory address.
 */
class Dereference: public Term {
    Domain domain_; ///< Domain the address belongs to.
    std::unique_ptr<Term> address_; ///< Address to be dereferenced.

public:
    /**
     * Class constructor.
     *
     * \param[in] address              Memory address to be dereferenced.
     * \param[in] domain               Memory domain that the address belongs to.
     * \param[in] size                 Size of the value at address in bits.
     */
    Dereference(std::unique_ptr<Term> address, Domain domain, SmallBitSize size);

    /**
     * \return Domain the address belongs to.
     */
    Domain domain() const { return domain_; }

    /**
     * \return Address to be dereferenced.
     */
    Term *address() { return address_.get(); }

    /**
     * \return Address to be dereferenced.
     */
    const Term *address() const { return address_.get(); }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/**
 * Unary operator.
 */
class UnaryOperator: public Term {
public:
    /**
     * Unary operator kinds.
     */
    enum OperatorKind {
        NOT, ///< Bitwise NOT.
        NEGATION, ///< Integer negation.
        SIGN_EXTEND, ///< Sign extend.
        ZERO_EXTEND, ///< Zero extend.
        TRUNCATE, ///< Truncate.
        COUNT_LEADING_ZEROS, ///< Number of high zero bits, including the full width for zero.
        BYTE_SWAP, ///< Reverse the bytes in an integer.
        BIT_REVERSE, ///< Reverse the bits in an integer.
        FLOAT_VALUE, ///< A transfer of a scalar floating-point value.
        BITS_TO_FLOAT, ///< Reinterpret integer bits without numeric conversion.
        FLOAT_TO_BITS, ///< Preserve the floating-point representation in an integer.
        FLOAT_NEGATE,
        FLOAT_ABS,
        FLOAT_SQRT,
        FLOAT_FLOOR,
        FLOAT_CEIL,
        FLOAT_TRUNC,
        FLOAT_ROUND, ///< Nearest integer with ties away from zero.
        FLOAT_CONVERT, ///< Change floating-point precision.
        FLOAT_FROM_SIGNED,
        FLOAT_FROM_UNSIGNED,
        FLOAT_TO_SIGNED, ///< Truncate a representable floating-point value toward zero.
        FLOAT_TO_UNSIGNED,
        FLOAT_IS_NAN,
    };

private:
    int operatorKind_; ///< Operator kind.
    std::unique_ptr<Term> operand_; ///< Operand.

public:
    /**
     * Class constructor.
     *
     * \param[in] operatorKind  Kind of the unary operator.
     * \param[in] operand       The operand of the unary operator.
     * \param[in] size          Size of this term's value in bits.
     *
     * \note If operator's kind is NOT or NEGATION, operator's size must be equal to operand's size.
     * \note If operator's kind is *_EXTEND, operator's size must be strictly greater than operand's size.
     * \note If operator's kind is TRUNCATE, operator's size must be strictly smaller than operand's size.
     */
    UnaryOperator(int operatorKind, std::unique_ptr<Term> operand, SmallBitSize size);

    /**
     * \return Kind of the operator.
     */
    int operatorKind() const { return operatorKind_; }

    /**
     * \return Valid pointer to the operand of this operator.
     */
    Term *operand() { return operand_.get(); }

    /**
     * \return Valid pointer to the operand of this operator.
     */
    const Term *operand() const { return operand_.get(); }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/**
 * Binary operator.
 */
class BinaryOperator: public Term {
public:
    /**
     * Binary operator kinds.
     */
    enum OperatorKind {
        AND, ///< Bitwise AND.
        OR,  ///< Bitwise OR.
        XOR, ///< Bitwise XOR.
        SHL, ///< Bit shift left.
        SHR, ///< Bit shift right.
        SAR, ///< Arithmetic bit shift right.
        ADD, ///< Integer addition.
        SUB, ///< Integer subtraction.
        MUL, ///< Integer multiplication.
        SIGNED_MUL_HIGH, ///< Upper half of a signed full-width product.
        UNSIGNED_MUL_HIGH, ///< Upper half of an unsigned full-width product.
        SIGNED_DIV, ///< Signed integer division.
        SIGNED_REM, ///< Signed integer remainder.
        UNSIGNED_DIV, ///< Unsigned integer division.
        UNSIGNED_REM, ///< Unsigned integer remainder.
        EQUAL, ///< Equality.
        SIGNED_LESS, ///< Integer signed less.
        SIGNED_LESS_OR_EQUAL, ///< Integer signed less or equal.
        UNSIGNED_LESS, ///< Integer unsigned less.
        UNSIGNED_LESS_OR_EQUAL, ///< Integer unsigned less or equal.
        FLOAT_ADD,
        FLOAT_SUB,
        FLOAT_MUL,
        FLOAT_DIV,
        FLOAT_FMA, ///< Fused sum. Left child is a FLOAT_MUL without intermediate rounding.
        FLOAT_EQUAL,
        FLOAT_LESS,
        FLOAT_LESS_OR_EQUAL,
        FLOAT_UNORDERED,
        MUL_LOW, ///< Low half of a full product, with modular arithmetic.
    };

private:
    int operatorKind_; ///< Operator kind.
    std::unique_ptr<Term> left_; ///< Left operand.
    std::unique_ptr<Term> right_; ///< Right operand.

public:
    /**
     * Class constructor.
     *
     * \param[in] operatorKind  Kind of the binary operator.
     * \param[in] left          Left operand.
     * \param[in] right         Right operand.
     * \param[in] size          Size of this term's value in bits.
     *
     * \note If operator's kind is AND, OR, XOR, ADD, SUB, MUL, *_DIV, *_REM,
     *       then operator's size and operands' sizes must be equal.
     * \note If operator's kind is SHL, SHR, SAR,
     *       then operator's size must be equal to left operand's size.
     * \note If operator's kind is EQUAL, *_LESS, *_LESS_OR_EQUAL,
     *       then operand's sizes must be equal, and operator's size must be 1.
     */
    BinaryOperator(int operatorKind, std::unique_ptr<Term> left, std::unique_ptr<Term> right, SmallBitSize size);

    /**
     * \return True if the operands are floating-point numbers.
     */
    bool isFloat() const { return operatorKind_ >= FLOAT_ADD && operatorKind_ <= FLOAT_UNORDERED; }

    /**
     * \return Kind of the operator.
     */
    int operatorKind() const { return operatorKind_; }

    /**
     * \return Valid pointer to the left operand of this operator.
     */
    Term *left() { return left_.get(); }

    /**
     * \return Valid pointer to the left operand of this operator.
     */
    const Term *left() const { return left_.get(); }

    /**
     * \return Valid pointer to the right operand of this operator.
     */
    Term *right() { return right_.get(); }

    /**
     * \return Valid pointer to the right operand of this operator.
     */
    const Term *right() const { return right_.get(); }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/**
 * Value computed from the operands by a named function without side effects.
 * Vector instructions and other operations that have no C++ operator use it.
 */
class Helper: public Term {
public:
    /** Representation of the operands and the result. */
    enum Representation {
        BITS, ///< Integers or raw bits.
        FLOATS, ///< Floating-point numbers.
    };

private:
    std::string name_; ///< Name of the function.
    Representation representation_; ///< Representation of the operands and the result.
    std::vector<std::unique_ptr<Term>> operands_; ///< Arguments of the function. Constants are immediate values.

public:
    /**
     * Constructor.
     *
     * \param[in] name             Name of the function.
     * \param[in] operands         Valid pointers to the arguments.
     * \param[in] size             Size of the result in bits.
     * \param[in] representation   Representation of the operands and the result.
     */
    Helper(std::string name, std::vector<std::unique_ptr<Term>> operands, SmallBitSize size, Representation representation = BITS);

    /**
     * \return Name of the function.
     */
    const std::string &name() const { return name_; }

    /**
     * \return Representation of the operands and the result.
     */
    Representation representation() const { return representation_; }

    /**
     * \return Arguments of the function.
     */
    const std::vector<std::unique_ptr<Term>> &operands() const { return operands_; }

    void print(QTextStream &out) const override;

protected:
    std::unique_ptr<Term> doClone() const override;
    void doCallOnChildren(const std::function<void(Term *)> &fun) override;
};

/*
 * Term implementation follows.
 */

const Constant *Term::asConstant() const { return as<Constant>(); }
const Intrinsic *Term::asIntrinsic() const { return as<Intrinsic>(); }
const MemoryLocationAccess *Term::asMemoryLocationAccess() const { return as<MemoryLocationAccess>(); }
const Dereference *Term::asDereference() const { return as<Dereference>(); }
const UnaryOperator *Term::asUnaryOperator() const { return as<UnaryOperator>(); }
const BinaryOperator *Term::asBinaryOperator() const { return as<BinaryOperator>(); }
const Helper *Term::asHelper() const { return as<Helper>(); }

}}} // namespace nc::core::ir

/* vim:set et sts=4 sw=4: */

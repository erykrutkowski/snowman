/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

//
// SmartDec decompiler - SmartDec is a native code to C/C++ decompiler
// Copyright (C) 2015 Alexander Chernov, Katerina Troshina, Yegor Derevenets,
// Alexander Fokin, Sergey Levin, Leonid Tsvetkov
//
// This file is part of SmartDec decompiler.
//
// SmartDec decompiler is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// SmartDec decompiler is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with SmartDec decompiler.  If not, see <http://www.gnu.org/licenses/>.
//

#include "Terms.h"

#include <QTextStream>

#include <nc/common/Unreachable.h>
#include <nc/common/Foreach.h>
#include <nc/common/make_unique.h>

namespace nc {
namespace core {
namespace ir {

std::unique_ptr<Term> Constant::doClone() const {
    return std::make_unique<Constant>(value(), isAddress());
}

void Constant::doCallOnChildren(const std::function<void(Term *)> &) {}

void Constant::print(QTextStream &out) const {
    out << QString(QLatin1String("0x%1")).arg(value().value(), 0, 16);
}

std::unique_ptr<Term> Intrinsic::doClone() const {
    return std::make_unique<Intrinsic>(intrinsicKind(), size());
}

void Intrinsic::doCallOnChildren(const std::function<void(Term *)> &) {}

void Intrinsic::print(QTextStream &out) const {
    out << "intrinsic(" << intrinsicKind() << ")";
}

MemoryLocationAccess::MemoryLocationAccess(const MemoryLocation &memoryLocation):
    Term(MEMORY_LOCATION_ACCESS, memoryLocation.size<SmallBitSize>()), memoryLocation_(memoryLocation)
{}

std::unique_ptr<Term> MemoryLocationAccess::doClone() const {
    return std::make_unique<MemoryLocationAccess>(memoryLocation());
}

void MemoryLocationAccess::doCallOnChildren(const std::function<void(Term *)> &) {}

void MemoryLocationAccess::print(QTextStream &out) const {
    out << memoryLocation_;
}

Dereference::Dereference(std::unique_ptr<Term> address, Domain domain, SmallBitSize size):
    Term(DEREFERENCE, size), domain_(domain), address_(std::move(address))
{}

std::unique_ptr<Term> Dereference::doClone() const {
    return std::make_unique<Dereference>(address()->clone(), domain(), size());
}

void Dereference::doCallOnChildren(const std::function<void(Term *)> &fun) {
    fun(address());
}

void Dereference::print(QTextStream &out) const {
    out << "[" << *address() << "]";
}

UnaryOperator::UnaryOperator(int operatorKind, std::unique_ptr<Term> operand, SmallBitSize size):
    Term(UNARY_OPERATOR, size), 
    operatorKind_(operatorKind), 
    operand_(std::move(operand))
{
    assert(operand_ != nullptr);

    switch (operatorKind) {
        case NOT: case NEGATION: case COUNT_LEADING_ZEROS:
        case BIT_REVERSE: case BYTE_SWAP:
        case BITS_TO_FLOAT: case FLOAT_TO_BITS:
        case FLOAT_VALUE: case FLOAT_NEGATE: case FLOAT_ABS: case FLOAT_SQRT:
        case FLOAT_FLOOR: case FLOAT_CEIL: case FLOAT_TRUNC: case FLOAT_ROUND:
            assert(size == operand_->size());
            break;
        case FLOAT_IS_NAN:
            assert(size == 1 && (operand_->size() == 32 || operand_->size() == 64));
            break;
        case FLOAT_CONVERT: case FLOAT_FROM_UNSIGNED: case FLOAT_FROM_SIGNED:
        case FLOAT_TO_UNSIGNED: case FLOAT_TO_SIGNED:
            assert((size == 32 || size == 64) && (operand_->size() == 32 || operand_->size() == 64));
            break;
        case SIGN_EXTEND: case ZERO_EXTEND:
            assert(size > operand_->size());
            break;
        case TRUNCATE:
            assert(size < operand_->size());
            break;
    }
}

std::unique_ptr<Term> UnaryOperator::doClone() const {
    return std::make_unique<UnaryOperator>(operatorKind(), operand()->clone(), size());
}

void UnaryOperator::doCallOnChildren(const std::function<void(Term *)> &fun) {
    fun(operand());
}

void UnaryOperator::print(QTextStream &out) const {
    switch (operatorKind()) {
        case NOT:
            out << '~';
            break;
        case NEGATION:
            out << '-';
            break;
        case SIGN_EXTEND:
            out << "sign_extend ";
            break;
        case ZERO_EXTEND:
            out << "zero_extend ";
            break;
        case TRUNCATE:
            out << "truncate ";
            break;
        case COUNT_LEADING_ZEROS:
            out << "count_leading_zeros ";
            break;
        case BYTE_SWAP: out << "byte_swap "; break;
        case BIT_REVERSE: out << "bit_reverse "; break;
        case FLOAT_VALUE: out << "float "; break;
        case BITS_TO_FLOAT: out << "bits_to_float "; break;
        case FLOAT_TO_BITS: out << "float_to_bits "; break;
        case FLOAT_NEGATE: out << "fneg "; break;
        case FLOAT_ABS: out << "fabs "; break;
        case FLOAT_SQRT: out << "fsqrt "; break;
        case FLOAT_FLOOR: out << "floor "; break;
        case FLOAT_CEIL: out << "ceil "; break;
        case FLOAT_TRUNC: out << "trunc "; break;
        case FLOAT_ROUND: out << "round "; break;
        case FLOAT_CONVERT: out << "fcvt "; break;
        case FLOAT_FROM_SIGNED: out << "scvtf "; break;
        case FLOAT_FROM_UNSIGNED: out << "ucvtf "; break;
        case FLOAT_TO_SIGNED: out << "fcvtzs "; break;
        case FLOAT_TO_UNSIGNED: out << "fcvtzu "; break;
        case FLOAT_IS_NAN: out << "isnan "; break;
        default:
            unreachable();
            break;
    }
    out << *operand();
}

BinaryOperator::BinaryOperator(int operatorKind, std::unique_ptr<Term> left, std::unique_ptr<Term> right, SmallBitSize size):
    Term(BINARY_OPERATOR, size), operatorKind_(operatorKind), left_(std::move(left)), right_(std::move(right))
{
    assert(left_ != nullptr);
    assert(right_ != nullptr);

    switch (operatorKind) {
        case AND: case OR: case XOR:
        case ADD: case SUB: case MUL: case MUL_LOW:
        case SIGNED_MUL_HIGH: case UNSIGNED_MUL_HIGH:
        case FLOAT_ADD: case FLOAT_SUB: case FLOAT_MUL: case FLOAT_DIV: case FLOAT_FMA:
        case SIGNED_DIV: case SIGNED_REM:
        case UNSIGNED_DIV: case UNSIGNED_REM:
            assert(left_->size() == right_->size());
            assert(size == left_->size());
            break;

        case SHL: case SHR: case SAR:
            assert(size == left_->size());
            break;

        case EQUAL:
        case FLOAT_EQUAL: case FLOAT_LESS: case FLOAT_LESS_OR_EQUAL: case FLOAT_UNORDERED:
        case SIGNED_LESS: case SIGNED_LESS_OR_EQUAL:
        case UNSIGNED_LESS: case UNSIGNED_LESS_OR_EQUAL:
            assert(left_->size() == right_->size());
            assert(size == 1);
            break;
    }
}

std::unique_ptr<Term> BinaryOperator::doClone() const {
    return std::make_unique<BinaryOperator>(operatorKind(), left()->clone(), right()->clone(), size());
}

void BinaryOperator::doCallOnChildren(const std::function<void(Term *)> &fun) {
    fun(left());
    fun(right());
}

void BinaryOperator::print(QTextStream &out) const {
    out << '(' << *left() << ' ';
    switch (operatorKind()) {
        case AND:
            out << '&';
            break;
        case OR:
            out << '|';
            break;
        case XOR:
            out << '^';
            break;
        case SHL:
            out << "<<";
            break;
        case SHR:
            out << ">>>";
            break;
        case SAR:
            out << ">>";
            break;
        case ADD:
            out << '+';
            break;
        case SUB:
            out << '-';
            break;
        case MUL:
            out << '*';
            break;
        case MUL_LOW: out << "mul_low"; break;
        case SIGNED_MUL_HIGH: out << "smulh"; break;
        case UNSIGNED_MUL_HIGH: out << "umulh"; break;
        case SIGNED_DIV:
            out << "(signed)/";
            break;
        case SIGNED_REM:
            out << "(signed)%";
            break;
        case UNSIGNED_DIV:
            out << "(unsigned)/";
            break;
        case UNSIGNED_REM:
            out << "(unsigned)%";
            break;
        case EQUAL:
            out << "==";
            break;
        case SIGNED_LESS:
            out << "(signed)<";
            break;
        case SIGNED_LESS_OR_EQUAL:
            out << "(signed)<=";
            break;
        case UNSIGNED_LESS:
            out << "(unsigned)<";
            break;
        case UNSIGNED_LESS_OR_EQUAL:
            out << "(unsigned)<=";
            break;
        case FLOAT_ADD: out << "f+"; break;
        case FLOAT_SUB: out << "f-"; break;
        case FLOAT_MUL: out << "f*"; break;
        case FLOAT_DIV: out << "f/"; break;
        case FLOAT_FMA: out << "fused+"; break;
        case FLOAT_EQUAL: out << "f=="; break;
        case FLOAT_LESS: out << "f<"; break;
        case FLOAT_LESS_OR_EQUAL: out << "f<="; break;
        case FLOAT_UNORDERED: out << "unordered"; break;
        default:
            unreachable();
            break;
    }
    out << ' ' << *right() << ')';
}

Helper::Helper(std::string name, std::vector<std::unique_ptr<Term>> operands, SmallBitSize size, Representation representation):
    Term(HELPER, size), name_(std::move(name)), representation_(representation), operands_(std::move(operands))
{
    assert(!name_.empty());
}

std::unique_ptr<Term> Helper::doClone() const {
    std::vector<std::unique_ptr<Term>> operands;
    foreach (const auto &operand, operands_) {
        operands.push_back(operand->clone());
    }
    return std::make_unique<Helper>(name_, std::move(operands), size(), representation_);
}

void Helper::doCallOnChildren(const std::function<void(Term *)> &fun) {
    foreach (const auto &operand, operands_) {
        fun(operand.get());
    }
}

void Helper::print(QTextStream &out) const {
    out << name_.c_str() << '(';
    const char *separator = "";
    foreach (const auto &operand, operands_) {
        out << separator << *operand;
        separator = ", ";
    }
    out << ')';
}

} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

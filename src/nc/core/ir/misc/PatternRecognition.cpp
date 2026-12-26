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

#include "PatternRecognition.h"

#include <climits>
#include <utility>

#include <nc/common/Foreach.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/dflow/Dataflow.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/dflow/Value.h>

#include "ArrayAccess.h"
#include "BoundsCheck.h"

namespace nc {
namespace core {
namespace ir {
namespace misc {

namespace {

ArrayAccess recognizeArrayAccess(const Term *base, const Term *multiplication, const dflow::Dataflow &dataflow) {
    const dflow::Value *baseValue = dataflow.getValue(base);

    if (baseValue->abstractValue().isConcrete()) {
        if (const BinaryOperator *binary = multiplication->asBinaryOperator()) {
            if (binary->operatorKind() == BinaryOperator::SHL) {
                const dflow::Value *shiftValue = dataflow.getValue(binary->right());

                if (shiftValue->abstractValue().isConcrete()) {
                    return ArrayAccess(baseValue->abstractValue().asConcrete().value(), 1 << shiftValue->abstractValue().asConcrete().value(), binary->left());
                }
            } else if (binary->operatorKind() == BinaryOperator::MUL) {
                const dflow::Value *leftValue = dataflow.getValue(binary->left());
                if (leftValue->abstractValue().isConcrete()) {
                    return ArrayAccess(baseValue->abstractValue().asConcrete().value(), leftValue->abstractValue().asConcrete().value(), binary->right());
                }

                const dflow::Value *rightValue = dataflow.getValue(binary->right());
                if (rightValue->abstractValue().isConcrete()) {
                    return ArrayAccess(baseValue->abstractValue().asConcrete().value(), rightValue->abstractValue().asConcrete().value(), binary->left());
                }
            }
        }
    }

    return ArrayAccess();
}

} // anonymous namespace

ArrayAccess recognizeArrayAccess(const Term *term, const dflow::Dataflow &dataflow) {
    assert(term != nullptr);

    term = dflow::getFirstCopy(term, dataflow);

    if (const Dereference *dereference = term->asDereference()) {
        const Term *address = dflow::getFirstCopy(dereference->address(), dataflow);

        if (const BinaryOperator *addition = address->asBinaryOperator()) {
            if (addition->operatorKind() == BinaryOperator::ADD) {
                const Term *left = dflow::getFirstCopy(addition->left(), dataflow);
                const Term *right = dflow::getFirstCopy(addition->right(), dataflow);

                if (auto result = recognizeArrayAccess(left, right, dataflow)) {
                    return result;
                }
                if (auto result = recognizeArrayAccess(right, left, dataflow)) {
                    return result;
                }
            }
        }
    }

    return ArrayAccess();
}

namespace {

/**
 * Follows copies like getFirstCopy(). In addition, reads through a register
 * whose low part was written together with a zero high part. AArch64 defines
 * every X register this way when an instruction writes the W register.
 * Likewise, a read of W sees the operand of the extension to X.
 */
const Term *getOrigin(const Term *term, const dflow::Dataflow &dataflow) {
    for (std::size_t niterations = 0; niterations < 10; ++niterations) {
        term = dflow::getFirstCopy(term, dataflow);
        if (!term->isRead() || !term->asMemoryLocationAccess()) break;

        const auto &location = dataflow.getMemoryLocation(term);
        const auto &chunks = dataflow.getDefinitions(term).chunks();
        if (chunks.size() == 1 && chunks[0].location() == location && chunks[0].definitions().size() == 1) {
            const auto *definition = chunks[0].definitions().front();
            const auto *assignment = definition->statement() ? definition->statement()->asAssignment() : nullptr;
            if (!assignment || assignment->left() != definition ||
                dataflow.getMemoryLocation(definition).addr() != location.addr()) break;
            const auto *extension = assignment->right()->asUnaryOperator();
            if (!extension || (extension->operatorKind() != UnaryOperator::ZERO_EXTEND &&
                               extension->operatorKind() != UnaryOperator::SIGN_EXTEND) ||
                extension->operand()->size() != term->size()) break;
            term = extension->operand();
            continue;
        }
        if (chunks.size() != 2 || chunks[0].location().addr() != location.addr() ||
            chunks[0].definitions().size() != 1 || chunks[1].definitions().size() != 1 ||
            chunks[0].location().size() + chunks[1].location().size() != location.size()) break;
        const auto &high = dataflow.getValue(chunks[1].definitions().front())->abstractValue();
        if (!high.isConcrete() || high.asConcrete().value() != 0) break;
        const auto *low = chunks[0].definitions().front();
        if (dataflow.getMemoryLocation(low) != chunks[0].location()) break;
        term = low;
    }
    return term;
}

const Term *peelZeroExtension(const Term *term, const dflow::Dataflow &dataflow) {
    term = getOrigin(term, dataflow);
    for (std::size_t niterations = 0; niterations < 10; ++niterations) {
        auto unary = term->asUnaryOperator();
        if (!unary || unary->operatorKind() != UnaryOperator::ZERO_EXTEND) break;
        term = getOrigin(unary->operand(), dataflow);
    }
    return term;
}

/** Splits an address into a constant and a scaled index. A byte needs no scale. */
ArrayAccess recognizeTableEntry(const Term *address, const dflow::Dataflow &dataflow) {
    auto addition = getOrigin(address, dataflow)->asBinaryOperator();
    if (!addition || addition->operatorKind() != BinaryOperator::ADD) return ArrayAccess();
    for (int order = 0; order < 2; ++order) {
        const auto *base = order ? addition->right() : addition->left();
        const auto *offset = order ? addition->left() : addition->right();
        const auto &baseValue = dataflow.getValue(base)->abstractValue();
        if (!baseValue.isConcrete()) continue;
        if (auto result = recognizeArrayAccess(base, getOrigin(offset, dataflow), dataflow)) return result;
        return ArrayAccess(baseValue.asConcrete().value(), 1, offset);
    }
    return ArrayAccess();
}

} // anonymous namespace

JumpTableAccess recognizeJumpTableAccess(const Term *target, const dflow::Dataflow &dataflow) {
    assert(target != nullptr);

    JumpTableAccess result;
    if ((result.entry = recognizeArrayAccess(target, dataflow))) {
        result.entrySize = target->size();
        return result;
    }

    auto addition = getOrigin(target, dataflow)->asBinaryOperator();
    if (!addition || addition->operatorKind() != BinaryOperator::ADD) return result;
    for (int order = 0; order < 2; ++order) {
        const auto &baseValue = dataflow.getValue(order ? addition->right() : addition->left())->abstractValue();
        if (!baseValue.isConcrete()) continue;

        const Term *offset = getOrigin(order ? addition->left() : addition->right(), dataflow);
        SmallBitSize shift = 0;
        if (auto binary = offset->asBinaryOperator()) {
            const auto &amount = dataflow.getValue(binary->right())->abstractValue();
            if (binary->operatorKind() != BinaryOperator::SHL || !amount.isConcrete() ||
                amount.asConcrete().value() > 3) continue;
            shift = static_cast<SmallBitSize>(amount.asConcrete().value());
            offset = getOrigin(binary->left(), dataflow);
        }
        // The innermost extension determines the value of a narrow entry. A
        // sign extension to a word followed by a zero extension is not used
        // for offsets and would lose the sign.
        // GCC loads an entry with a zero extension and then sign-extends the
        // low part of the register.
        bool isSigned = false, extended = false;
        SmallBitSize lowSize = 0;
        while (auto unary = offset->asUnaryOperator()) {
            if (unary->operatorKind() == UnaryOperator::TRUNCATE) {
                if (!extended || lowSize) break;
                lowSize = unary->size();
                offset = getOrigin(unary->operand(), dataflow);
                continue;
            }
            const bool sign = unary->operatorKind() == UnaryOperator::SIGN_EXTEND;
            if (!sign && unary->operatorKind() != UnaryOperator::ZERO_EXTEND) break;
            if (!lowSize) {
                if (extended && sign != isSigned) return result;
                isSigned = sign;
                extended = true;
            }
            offset = getOrigin(unary->operand(), dataflow);
        }
        auto dereference = offset->asDereference();
        if (dereference && lowSize && lowSize != dereference->size()) continue;
        if (!dereference || (dereference->size() != 8 && dereference->size() != 16 && dereference->size() != 32) ||
            (!extended && dereference->size() != target->size())) continue;
        auto entry = recognizeTableEntry(dereference->address(), dataflow);
        // Every entry must directly follow the previous one.
        if (!entry || entry.stride() * CHAR_BIT != static_cast<ConstantValue>(dereference->size())) continue;
        result.entry = entry;
        result.base = baseValue.asConcrete().value();
        result.entrySize = dereference->size();
        result.shift = shift;
        result.isSigned = isSigned;
        result.relative = true;
        return result;
    }
    return result;
}

namespace {

/**
 * AArch64 code can check the low half of a register and then use the whole
 * register as an index. This is only correct if the high half is zero.
 */
bool isSameRegister(const Term *first, const Term *second, const dflow::Dataflow &dataflow) {
    if (!first->isRead() || !second->isRead() || !first->asMemoryLocationAccess() ||
        !second->asMemoryLocationAccess()) return false;
    if (second->size() < first->size()) std::swap(first, second);
    const auto &low = dataflow.getMemoryLocation(first);
    const auto &whole = dataflow.getMemoryLocation(second);
    return low && whole && low.size() >= 32 && low.domain() == whole.domain() && low.addr() == whole.addr() &&
           dataflow.getDefinitions(second).projected(low) == dataflow.getDefinitions(first);
}

/** Also follows AND X8, X0, #0xffffffff, which extends the low half as well. */
const Term *peelLowMask(const Term *term, const dflow::Dataflow &dataflow) {
    term = peelZeroExtension(term, dataflow);
    for (std::size_t niterations = 0; niterations < 10; ++niterations) {
        const auto *binary = term->asBinaryOperator();
        if (!binary || binary->operatorKind() != BinaryOperator::AND) break;
        const auto &mask = dataflow.getValue(binary->right())->abstractValue();
        if (!mask.isConcrete() || bitTruncate(mask.asConcrete().value(), 32) != bitMask<ConstantValue>(32)) break;
        term = peelZeroExtension(binary->left(), dataflow);
    }
    return term;
}

/**
 * Compares the low halves of two values computed by separate instructions,
 * e.g. AND W8, W0, #255 before a comparison and AND X8, X0, #255 for an index.
 */
bool isSameLowPart(const Term *first, const Term *second, const dflow::Dataflow &dataflow, int depth) {
    const auto &a = dataflow.getValue(first)->abstractValue();
    const auto &b = dataflow.getValue(second)->abstractValue();
    if (a.isConcrete() && b.isConcrete()) {
        return bitTruncate(a.asConcrete().value(), 32) == bitTruncate(b.asConcrete().value(), 32);
    }
    if (isSameRegister(first, second, dataflow)) return true;
    first = peelLowMask(first, dataflow);
    second = peelLowMask(second, dataflow);
    if (first == second || isSameRegister(first, second, dataflow)) return true;

    const auto *left = first->asBinaryOperator();
    const auto *right = second->asBinaryOperator();
    if (depth == 0 || !left || !right || left->operatorKind() != right->operatorKind() ||
        left->size() < 32 || right->size() < 32) return false;
    switch (left->operatorKind()) {
        case BinaryOperator::AND:
        case BinaryOperator::OR:
        case BinaryOperator::XOR:
        case BinaryOperator::ADD:
        case BinaryOperator::SUB:
            // The low part of the result depends on the low parts of the operands only.
            return isSameLowPart(left->left(), right->left(), dataflow, depth - 1) &&
                   isSameLowPart(left->right(), right->right(), dataflow, depth - 1);
        default:
            return false;
    }
}

} // anonymous namespace

bool isSameIndex(const Term *first, const Term *second, const dflow::Dataflow &dataflow) {
    if (first->size() >= 32 && second->size() >= 32 && isSameLowPart(first, second, dataflow, 3)) return true;
    first = peelZeroExtension(first, dataflow);
    second = peelZeroExtension(second, dataflow);
    if (first == second) return true;
    // Neither value is defined in the analyzed code. They are still equal
    // if both reads see the same register with the same definitions.
    if (!first->isRead() || !second->isRead() || !first->asMemoryLocationAccess() ||
        !second->asMemoryLocationAccess()) return false;
    const auto &a = dataflow.getMemoryLocation(first);
    const auto &b = dataflow.getMemoryLocation(second);
    return a && a == b && dataflow.getDefinitions(first) == dataflow.getDefinitions(second);
}

BoundsCheck recognizeBoundsCheck(const Jump *jump, const BasicBlock *ifPassed, const dflow::Dataflow &dataflow) {
    if (jump->isUnconditional()) {
        return BoundsCheck();
    }

    bool inverse;
    if (jump->thenTarget().basicBlock() == ifPassed) {
        inverse = false;
    } else if (jump->elseTarget().basicBlock() == ifPassed) {
        inverse = true;
    } else {
        return BoundsCheck();
    }

    auto condition = getFirstCopy(jump->condition(), dataflow);

    for (std::size_t niterations = 0; niterations < 10; ++niterations) {
        if (auto unary = condition->as<UnaryOperator>()) {
            if (unary->operatorKind() == UnaryOperator::NOT && unary->size() == 1) {
                condition = getFirstCopy(unary->operand(), dataflow);
                inverse = !inverse;
            } else {
                break;
            }
        } else {
            break;
        }
    }

    if (auto binary = condition->as<BinaryOperator>()) {
        if (!inverse) {
            switch (binary->operatorKind()) {
                case BinaryOperator::UNSIGNED_LESS_OR_EQUAL: {
                    const dflow::Value *rightValue = dataflow.getValue(binary->right());
                    if (rightValue->abstractValue().isConcrete()) {
                        return BoundsCheck(binary->left(), rightValue->abstractValue().asConcrete().value(), jump->elseTarget().basicBlock());
                    }
                    break;
                }
                case BinaryOperator::UNSIGNED_LESS: {
                    const dflow::Value *rightValue = dataflow.getValue(binary->right());
                    if (rightValue->abstractValue().isConcrete()) {
                        return BoundsCheck(binary->left(), rightValue->abstractValue().asConcrete().value() - 1, jump->elseTarget().basicBlock());
                    }
                    break;
                }
            }
        } else {
            switch (binary->operatorKind()) {
                case BinaryOperator::UNSIGNED_LESS: {
                    const dflow::Value *leftValue = dataflow.getValue(binary->left());
                    if (leftValue->abstractValue().isConcrete()) {
                        return BoundsCheck(binary->right(), leftValue->abstractValue().asConcrete().value(), jump->thenTarget().basicBlock());
                    }
                    break;
                }
                case BinaryOperator::UNSIGNED_LESS_OR_EQUAL: {
                    const dflow::Value *leftValue = dataflow.getValue(binary->left());
                    if (leftValue->abstractValue().isConcrete()) {
                        return BoundsCheck(binary->right(), leftValue->abstractValue().asConcrete().value() - 1, jump->thenTarget().basicBlock());
                    }
                    break;
                }
            }
        }
    }

    return BoundsCheck();
}

const BasicBlock *getOnlyTableTarget(const Jump *jump, const dflow::Dataflow &dataflow) {
    assert(jump != nullptr);

    const auto &target = jump->thenTarget();
    if (!jump->isUnconditional() || !target.table() || !target.address()) return nullptr;
    const auto &address = dataflow.getValue(target.address())->abstractValue();
    if (!address.isConcrete()) return nullptr;
    foreach (const auto &entry, *target.table()) {
        if (entry.basicBlock() && static_cast<ConstantValue>(entry.address()) == address.asConcrete().value()) return entry.basicBlock();
    }
    return nullptr;
}

}}}} // namespace nc::core::ir::misc

/* vim:set et sts=4 sw=4: */

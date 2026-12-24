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

#include "TypeAnalyzer.h"

#include <boost/unordered_set.hpp>

#include <nc/common/CancellationToken.h>
#include <nc/common/Foreach.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Functions.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/calling/CallHook.h>
#include <nc/core/ir/calling/EntryHook.h>
#include <nc/core/ir/calling/Hooks.h>
#include <nc/core/ir/calling/LibraryFunctions.h>
#include <nc/core/ir/calling/ReturnHook.h>
#include <nc/core/ir/calling/Signatures.h>
#include <nc/core/ir/dflow/Dataflows.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/dflow/Value.h>
#include <nc/core/ir/liveness/Livenesses.h>
#include <nc/core/ir/vars/Variables.h>

#include "Type.h"
#include "Types.h"

namespace nc {
namespace core {
namespace ir {
namespace types {

void TypeAnalyzer::analyze() {
    uniteTypesOfAssignedTerms();
    uniteVariableTypes();
    uniteArgumentTypes();
    markStackPointersAsPointers();

    propagateTypes();
    settleTransfers();
}

void TypeAnalyzer::propagateTypes() {
    /*
     * Recompute types until reaching fixpoint.
     */
    bool changed;
    do {
        changed = false;

        foreach (const Function *function, functions_.list()) {
            while (analyze(function)) {
                changed = true;
                canceled_.poll();
            }
            canceled_.poll();
        }
    } while (changed);
}

void TypeAnalyzer::settleTransfers() {
    auto isKnown = [](const Type *type) { return type->isInteger() || type->isFloat() || type->isPointer(); };

    std::vector<std::pair<const Term *, const Term *>> transfers;
    std::vector<const Term *> values;
    std::vector<const Term *> registers;
    bool changed = false;

    foreach (const auto &functionAndLiveness, livenesses_) {
        foreach (const Term *term, functionAndLiveness.second->liveTerms()) {
            if (auto unary = term->asUnaryOperator()) {
                if (unary->operatorKind() == UnaryOperator::FLOAT_TO_BITS || unary->operatorKind() == UnaryOperator::BITS_TO_FLOAT) {
                    transfers.push_back(std::make_pair(unary, unary->operand()));
                    /* The result of an operator is an integer. */
                    auto operand = unary->operand();
                    if (unary->operatorKind() == UnaryOperator::BITS_TO_FLOAT &&
                        (operand->asUnaryOperator() || operand->asBinaryOperator()) && !isKnown(types_.getType(operand))) {
                        types_.getType(operand)->makeInteger();
                        changed = true;
                    }
                } else if (unary->operatorKind() == UnaryOperator::FLOAT_VALUE) {
                    values.push_back(unary);
                }
            } else if (auto access = term->asMemoryLocationAccess()) {
                if (architecture_.getRegisterClass(access->memoryLocation()) != arch::Architecture::FLOAT_REGISTER) {
                    registers.push_back(term);
                }
            }
        }
    }

    /*
     * Vector registers and copies of memory hold any kind of data. Such a
     * value gets the kind of the values that it is made of or used for.
     * A general register holds an integer unless something shows the opposite.
     */
    auto unite = [&](bool all) {
        boost::unordered_set<const Type *> general;
        foreach (const Term *term, registers) {
            general.insert(types_.getType(term));
        }

        bool united = false;
        foreach (const auto &transfer, transfers) {
            auto first = types_.getType(transfer.first);
            auto second = types_.getType(transfer.second);
            if (first == second || (isKnown(first) && isKnown(second))) continue;
            if (!isKnown(first) && !isKnown(second)) {
                if (!all) continue;
                first->makeInteger();
                first->makeUnsigned();
            } else {
                auto unknown = isKnown(first) ? second : first;
                auto known = isKnown(first) ? first : second;
                if (known->isFloat() && general.find(unknown) != general.end()) {
                    unknown->makeInteger();
                    united = true;
                    continue;
                }
            }
            first->unionSet(second);
            united = true;
        }
        return united;
    };

    if (changed) propagateTypes();
    while (unite(false)) propagateTypes();

    /* A register that holds a result is a hint, too. */
    foreach (auto function, functions_.list()) {
        auto signature = signatures_.getSignature(function);
        auto result = signature ? signature->returnValue().get() : nullptr;
        if (result && result->asMemoryLocationAccess() && !isKnown(types_.getType(result)) &&
            architecture_.getRegisterClass(result->asMemoryLocationAccess()->memoryLocation()) == arch::Architecture::FLOAT_REGISTER) {
            types_.getType(result)->makeFloat();
        }
    }
    propagateTypes();
    while (unite(false)) propagateTypes();
    while (unite(true)) propagateTypes();

    changed = false;
    foreach (const Term *term, values) {
        if (!isKnown(types_.getType(term))) {
            types_.getType(term)->makeFloat();
            changed = true;
        }
    }
    if (changed) propagateTypes();
}

void TypeAnalyzer::uniteTypesOfAssignedTerms() {
    /*
     * Unite types of arguments of left and right hand sides of assignments.
     */
    foreach (const auto &functionAndLiveness, livenesses_) {
        foreach (const Term *term, functionAndLiveness.second->liveTerms()) {
            if (auto source = term->source()) {
                types_.getType(term)->unionSet(types_.getType(source));
            }
        }
    }
}

namespace {

void uniteTypes(Type *&a, Type *b) {
    if (a == nullptr) {
        a = b;
    } else {
        a->unionSet(b);
    }
};

} // anonymous namespace

void TypeAnalyzer::uniteVariableTypes() {
    foreach (const vars::Variable *variable, variables_.list()) {
        boost::unordered_map<MemoryLocation, Type *> location2type;

        foreach (const auto &termAndLocation, variable->termsAndLocations()) {
            uniteTypes(location2type[termAndLocation.location], types_.getType(termAndLocation.term));
        }
    }
}

namespace {

void setKind(Type *type, QChar kind) {
    typedef calling::LibraryFunctions Functions;
    switch (kind.toLatin1()) {
        case Functions::INT: case Functions::LONG: case Functions::LONG_LONG:
            type->makeInteger();
            type->makeSigned();
            break;
        case Functions::UNSIGNED: case Functions::SIZE: case Functions::UNSIGNED_LONG_LONG:
            type->makeInteger();
            type->makeUnsigned();
            break;
        case Functions::POINTER:
            type->makePointer();
            break;
        case Functions::FLOAT: case Functions::DOUBLE:
            type->makeFloat();
            break;
    }
}

} // anonymous namespace

void TypeAnalyzer::uniteArgumentTypes() {
    foreach (auto function, functions_.list()) {
        const auto &dataflow = *dataflows_.at(function);

        if (auto entryHook = hooks_.getEntryHook(function)) {
            if (auto signature = signatures_.getSignature(function)) {
                for (auto index : signature->floatArguments()) {
                    types_.getType(signature->arguments().at(index).get())->makeFloat();
                }
                foreach (const auto &term, signature->arguments()) {
                    types_.getType(term.get())->unionSet(types_.getType(entryHook->getArgumentTerm(term.get())));
                }
            }
        }

        foreach (auto basicBlock, function->basicBlocks()) {
            foreach (auto statement, basicBlock->statements()) {
                if (auto call = statement->asCall()) {
                    if (auto callHook = hooks_.getCallHook(call)) {
                        if (auto signature = signatures_.getSignature(call)) {
                            // The calls of a library function have nothing in common:
                            // memcpy() and free() accept all kinds of pointers.
                            const auto &kinds = signature->kinds();
                            int index = 0;
                            foreach (const auto &term, signature->arguments()) {
                                auto argument = callHook->getArgumentTerm(term.get());
                                if (++index < kinds.size() && kinds[index] != calling::LibraryFunctions::UNKNOWN) {
                                    setKind(types_.getType(term.get()), kinds[index]);
                                    setKind(types_.getType(argument), kinds[index]);
                                } else {
                                    types_.getType(term.get())->unionSet(types_.getType(argument));
                                }
                            }
                            auto returnValue = signature->returnValue().get();
                            if (returnValue && !kinds.isEmpty() && kinds[0] != calling::LibraryFunctions::UNKNOWN) {
                                setKind(types_.getType(returnValue), kinds[0]);
                                setKind(types_.getType(callHook->getReturnValueTerm(returnValue)), kinds[0]);
                            } else if (returnValue) {
                                types_.getType(returnValue)->unionSet(types_.getType(callHook->getReturnValueTerm(returnValue)));
                            }
                        }
                    }
                } else if (auto jump = statement->asJump()) {
                    if (dflow::isReturn(jump, dataflow)) {
                        if (auto returnHook = hooks_.getReturnHook(jump)) {
                            if (auto signature = signatures_.getSignature(function)) {
                                const auto &kinds = signature->kinds();
                                const auto *returnValue = signature->returnValue().get();
                                if (returnValue && !kinds.isEmpty() && kinds[0] != calling::LibraryFunctions::UNKNOWN) {
                                    setKind(types_.getType(returnValue), kinds[0]);
                                    setKind(types_.getType(returnHook->getReturnValueTerm(returnValue)), kinds[0]);
                                } else if (returnValue) {
                                    types_.getType(returnValue)->unionSet(types_.getType(returnHook->getReturnValueTerm(returnValue)));
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

void TypeAnalyzer::markStackPointersAsPointers() {
    foreach (const auto &functionAndLiveness, livenesses_) {
        const auto &dataflow = *dataflows_.at(functionAndLiveness.first);
        foreach (const auto term, functionAndLiveness.second->liveTerms()) {
            if (dataflow.getValue(term)->isStackOffset()) {
                types_.getType(term)->makePointer();
            }
        }
    }
}

bool TypeAnalyzer::analyze(const Function *function) {
    const auto &liveness = *livenesses_.at(function);

    /*
     * Going in both directions makes the process
     * converge much faster on some examples.
     */
    foreach (const Term *term, liveness.liveTerms()) {
        analyze(term);
    }
    reverse_foreach (const Term *term, liveness.liveTerms()) {
        analyze(term);
    }

    bool changed = false;
    foreach (const Term *term, liveness.liveTerms()) {
        if (types_.getType(term)->changed()) {
            changed = true;
        }
    }
    return changed;
}

void TypeAnalyzer::analyze(const Term *term) {
    switch (term->kind()) {
        case Term::INT_CONST: /* FALLTHROUGH */
        case Term::INTRINSIC: /* FALLTHROUGH */
        case Term::MEMORY_LOCATION_ACCESS:
            break;
        case Term::DEREFERENCE: {
            auto dereference = term->asDereference();
            types_.getType(dereference->address())->makePointer(types_.getType(dereference));
            break;
        }
        case Term::UNARY_OPERATOR:
            analyze(term->asUnaryOperator());
            break;
        case Term::BINARY_OPERATOR:
            analyze(term->asBinaryOperator());
            break;
        case Term::HELPER: {
            auto helper = term->asHelper();
            auto set = [&](Type *type) {
                if (helper->representation() == Helper::FLOATS) {
                    type->makeFloat();
                } else {
                    type->makeInteger();
                    type->makeUnsigned();
                }
            };
            set(types_.getType(helper));
            foreach (const auto &operand, helper->operands()) {
                set(types_.getType(operand.get()));
            }
            break;
        }
        default:
            unreachable();
            break;
    }
}

void TypeAnalyzer::analyze(const UnaryOperator *unary) {
    Type *type = types_.getType(unary);
    Type *operandType = types_.getType(unary->operand());

    switch (unary->operatorKind()) {
        case UnaryOperator::FLOAT_VALUE:
            // A transfer through S/D may carry an integer into SCVTF.
            // Propagate the consumer's type through the load or spill.
            type->unionSet(operandType);
            break;
        case UnaryOperator::FLOAT_NEGATE:
        case UnaryOperator::FLOAT_ABS:
        case UnaryOperator::FLOAT_SQRT:
        case UnaryOperator::FLOAT_FLOOR:
        case UnaryOperator::FLOAT_CEIL:
        case UnaryOperator::FLOAT_TRUNC:
        case UnaryOperator::FLOAT_ROUND:
        case UnaryOperator::FLOAT_CONVERT:
            operandType->makeFloat();
            type->makeFloat();
            break;
        case UnaryOperator::BITS_TO_FLOAT:
            // Either side can be an integer or a number; see settleTransfers().
            break;
        case UnaryOperator::FLOAT_TO_BITS:
            // Vector registers wrap around.
            type->makeUnsigned();
            break;
        case UnaryOperator::FLOAT_FROM_SIGNED:
        case UnaryOperator::FLOAT_FROM_UNSIGNED:
            operandType->makeInteger();
            if (unary->operatorKind() == UnaryOperator::FLOAT_FROM_SIGNED) operandType->makeSigned();
            else operandType->makeUnsigned();
            type->makeFloat();
            break;
        case UnaryOperator::FLOAT_TO_SIGNED:
            operandType->makeFloat();
            type->makeInteger();
            type->makeSigned();
            break;
        case UnaryOperator::FLOAT_IS_NAN:
        case UnaryOperator::FLOAT_TO_UNSIGNED:
            operandType->makeFloat();
            type->makeInteger();
            type->makeUnsigned();
            break;
        case UnaryOperator::BIT_REVERSE:
        case UnaryOperator::BYTE_SWAP:
        case UnaryOperator::COUNT_LEADING_ZEROS:
            operandType->makeInteger();
            operandType->makeUnsigned();
            type->makeInteger();
            type->makeUnsigned();
            break;
        case UnaryOperator::NOT:
            operandType->makeInteger();
            type->makeInteger();
            break;
        case UnaryOperator::NEGATION:
            operandType->makeInteger();
            type->makeInteger();
            operandType->makeSigned();
            type->makeSigned();
            break;
        case UnaryOperator::SIGN_EXTEND:
            operandType->makeSigned();
            type->makeSigned();
            break;
        case UnaryOperator::ZERO_EXTEND:
            operandType->makeUnsigned();
            type->makeUnsigned();
            break;
        case UnaryOperator::TRUNCATE:
            break;
        default:
            unreachable();
            break;
    }
}

void TypeAnalyzer::analyze(const BinaryOperator *binary) {
    /* Be careful: these pointers become invalid after the first call to unionSet(). */
    Type *type = types_.getType(binary);
    Type *leftType = types_.getType(binary->left());
    Type *rightType = types_.getType(binary->right());

    const auto &dataflow = *dataflows_.at(binary->statement()->basicBlock()->function());
    const dflow::Value *value = dataflow.getValue(binary->left());
    const dflow::Value *leftValue = dataflow.getValue(binary->left());
    const dflow::Value *rightValue = dataflow.getValue(binary->right());

    // The first step of a carry/borrow chain can wrap even when the flag
    // is constant. Keep the arithmetic unsigned when that flag folds to 1.
    if (binary->operatorKind() == BinaryOperator::ADD || binary->operatorKind() == BinaryOperator::SUB) {
        const auto *extension = binary->right()->asUnaryOperator();
        if (extension && extension->operatorKind() == UnaryOperator::ZERO_EXTEND &&
            extension->operand()->size() == 1 && !leftType->isPointer()) {
            leftType->makeUnsigned();
            type->makeUnsigned();
        }
    }

    switch (binary->operatorKind()) {
        case BinaryOperator::FLOAT_ADD:
        case BinaryOperator::FLOAT_SUB:
        case BinaryOperator::FLOAT_MUL:
        case BinaryOperator::FLOAT_DIV:
        case BinaryOperator::FLOAT_FMA:
            leftType->makeFloat();
            rightType->makeFloat();
            type->makeFloat();
            break;
        case BinaryOperator::FLOAT_EQUAL:
        case BinaryOperator::FLOAT_LESS:
        case BinaryOperator::FLOAT_LESS_OR_EQUAL:
        case BinaryOperator::FLOAT_UNORDERED:
            leftType->makeFloat();
            rightType->makeFloat();
            type->makeInteger();
            break;
        case BinaryOperator::AND: /* FALLTHROUGH */
        case BinaryOperator::OR: /* FALLTHROUGH */
        case BinaryOperator::XOR:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();

            leftType->makeUnsigned();
            rightType->makeUnsigned();
            type->makeUnsigned();
            break;

        case BinaryOperator::SHL:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();

            rightType->makeUnsigned();
            if (leftType->isSigned()) {
                type->makeSigned();
            }
            if (leftType->isUnsigned()) {
                type->makeUnsigned();
            }
            if (type->isSigned()) {
                leftType->makeSigned();
            }
            if (type->isUnsigned()) {
                leftType->makeUnsigned();
            }

            if (rightValue->abstractValue().isConcrete()) {
                type->updateFactor(leftType->factor() *
                    shiftLeft<ConstantValue>(1, rightValue->abstractValue().asConcrete().value()));
            }
            break;

        case BinaryOperator::SHR:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();

            leftType->makeUnsigned();
            type->makeUnsigned();
            break;

        case BinaryOperator::SAR:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();

            leftType->makeSigned();
            type->makeSigned();
            break;

        case BinaryOperator::ADD:
            if (leftType->isInteger() && rightType->isInteger()) {
                type->makeInteger();
            }
            if ((leftType->isInteger() && rightType->isPointer()) ||
                (leftType->isPointer() && rightType->isInteger())) {
                type->makePointer();
            }
            if (type->isInteger()) {
                leftType->makeInteger();
                rightType->makeInteger();
            }
            if (type->isPointer()) {
                if (leftType->isInteger()) {
                    rightType->makePointer();
                }
                if (rightType->isInteger()) {
                    leftType->makePointer();
                }
                if (leftType->isPointer()) {
                    rightType->makeInteger();
                }
                if (rightType->isPointer()) {
                    leftType->makeInteger();
                }
                if (!leftType->isPointer() && !rightType->isPointer()) {
                    if (leftValue->isProduct()) {
                        rightType->makePointer();
                    } else if (rightValue->isProduct()) {
                        leftType->makePointer();
                    } else if (leftValue->abstractValue().isConcrete()) {
                        // Small numbers, also negative ones, are offsets.
                        if (leftValue->abstractValue().asConcrete().absoluteValue() < 4096 && !dflow::isAddress(binary->left(), dataflow)) {
                            leftType->makeInteger();
                        } else {
                            leftType->makePointer();
                        }
                    } else if (rightValue->abstractValue().isConcrete()) {
                        if (rightValue->abstractValue().asConcrete().absoluteValue() < 4096 && !dflow::isAddress(binary->right(), dataflow)) {
                            rightType->makeInteger();
                        } else {
                            rightType->makePointer();
                        }
                    }
                }
            }

            if (leftType->isUnsigned() || rightType->isUnsigned()) {
                type->makeUnsigned();
            }
            if (leftType->isSigned() && rightType->isSigned()) {
                type->makeSigned();
            }
            if (type->isSigned()) {
                leftType->makeSigned();
                rightType->makeSigned();
            }
            if (type->isUnsigned()) {
                if (leftType->isSigned()) {
                    rightType->makeUnsigned();
                }
                if (rightType->isSigned()) {
                    rightType->makeUnsigned();
                }
            }

            if (leftType->isPointer() && rightValue->isProduct()) {
                type->makePointer(leftType->pointee());
            }
            if (rightType->isPointer() && leftValue->isProduct()) {
                type->makePointer(rightType->pointee());
            }
            if (type->isPointer() && rightValue->isProduct()) {
                leftType->makePointer(type->pointee());
            }
            if (type->isPointer() && leftValue->isProduct()) {
                rightType->makePointer(type->pointee());
            }

            if (rightValue->abstractValue().isConcrete()) {
                if (type == leftType) {
                    type->updateFactor(rightValue->abstractValue().asConcrete().absoluteValue());
                } else {
#ifdef NC_STRUCT_RECOVERY
                    if (!value->isStackOffset()) {
                        leftType->addOffset(rightValue->abstractValue().asConcrete().signedValue(), type);
                    }
#endif
                }
            }
            if (leftValue->abstractValue().isConcrete()) {
                if (type == rightType) {
                    type->updateFactor(leftValue->abstractValue().asConcrete().absoluteValue());
                } else {
#ifdef NC_STRUCT_RECOVERY
                    if (!value->isStackOffset()) {
                        rightType->addOffset(leftValue->abstractValue().asConcrete().signedValue(), type);
                    }
#endif
                }
            }
            break;

        case BinaryOperator::SUB:
            if (leftType->isInteger() && rightType->isInteger()) {
                type->makeInteger();
            }
            if (leftType->isPointer() && rightType->isInteger()) {
                type->makePointer();
            }
            if (type->isPointer()) {
                leftType->makePointer();
                rightType->makeInteger();
            }

            if (leftType->isUnsigned() || rightType->isUnsigned()) {
                type->makeUnsigned();
            }
            if (leftType->isSigned() && rightType->isSigned()) {
                type->makeSigned();
            }
            if (type->isSigned()) {
                leftType->makeSigned();
                rightType->makeSigned();
            }
            if (type->isUnsigned()) {
                if (leftType->isSigned()) {
                    rightType->makeUnsigned();
                }
                if (rightType->isSigned()) {
                    rightType->makeUnsigned();
                }
            }

            if (leftType->isPointer() && rightValue->isProduct()) {
                type->makePointer(leftType->pointee());
            }
            if (type->isPointer() && rightValue->isProduct()) {
                leftType->makePointer(type->pointee());
            }

            if (rightValue->abstractValue().isConcrete()) {
                if (type == leftType) {
                    type->updateFactor(rightValue->abstractValue().asConcrete().absoluteValue());
                } else {
#ifdef NC_STRUCT_RECOVERY
                    if (!value->isStackOffset()) {
                        leftType->addOffset(-rightValue->abstractValue().asConcrete().signedValue(), type);
                    }
#endif
                }
            }
            break;

        case BinaryOperator::MUL_LOW:
            // The low word has the same bits for both signednesses.
            // Let the high product determine the input types.
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();
            type->makeUnsigned();
            break;
        case BinaryOperator::MUL:
            type->makeInteger();
            leftType->makeInteger();
            rightType->makeInteger();

            if (leftType->isUnsigned() || rightType->isUnsigned()) {
                type->makeUnsigned();
            }
            if (leftType->isSigned() && rightType->isSigned()) {
                type->makeSigned();
            }
            if (type->isSigned()) {
                leftType->makeSigned();
                rightType->makeSigned();
            }
            if (type->isUnsigned()) {
                if (leftType->isSigned()) {
                    rightType->makeUnsigned();
                }
                if (rightType->isSigned()) {
                    rightType->makeUnsigned();
                }
            }

            if (rightValue->abstractValue().isConcrete()) {
                type->updateFactor(leftType->factor() * rightValue->abstractValue().asConcrete().value());
            }
            if (leftValue->abstractValue().isConcrete()) {
                type->updateFactor(rightType->factor() * leftValue->abstractValue().asConcrete().value());
            }
            break;

        case BinaryOperator::UNSIGNED_MUL_HIGH:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();
            leftType->makeUnsigned();
            rightType->makeUnsigned();
            type->makeUnsigned();
            break;
        case BinaryOperator::SIGNED_MUL_HIGH:
        case BinaryOperator::SIGNED_DIV:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();

            leftType->makeSigned();
            rightType->makeSigned();
            type->makeSigned();
            break;

        case BinaryOperator::SIGNED_REM:
            leftType->makeInteger();
            rightType->makeInteger();
            type->makeInteger();

            leftType->makeSigned();
            rightType->makeSigned();
            type->makeSigned();
            break;

        case BinaryOperator::UNSIGNED_DIV:
            type->makeInteger();
            leftType->makeInteger();
            rightType->makeInteger();

            if (leftType->isSigned()) {
                rightType->makeUnsigned();
            }
            if (rightType->isUnsigned()) {
                leftType->makeSigned();
            }
            type->makeUnsigned();
            break;

        case BinaryOperator::UNSIGNED_REM:
            type->makeInteger();
            leftType->makeInteger();
            rightType->makeInteger();

            if (leftType->isSigned()) {
                rightType->makeUnsigned();
            }
            if (rightType->isUnsigned()) {
                leftType->makeSigned();
            }
            type->makeUnsigned();
            break;

        case BinaryOperator::EQUAL:
            leftType->unionSet(rightType);
            break;

        case BinaryOperator::SIGNED_LESS: /* FALLTHROUGH */
        case BinaryOperator::SIGNED_LESS_OR_EQUAL: /* FALLTHROUGH */
            leftType->makeSigned();
            rightType->makeSigned();
            leftType->unionSet(rightType);
            break;

        case BinaryOperator::UNSIGNED_LESS: /* FALLTHROUGH */
        case BinaryOperator::UNSIGNED_LESS_OR_EQUAL: /* FALLTHROUGH */
            if (rightType->isSigned()) {
                leftType->makeUnsigned();
            } else if (leftType->isSigned()) {
                rightType->makeUnsigned();
            } else {
                leftType->makeUnsigned();
                rightType->makeUnsigned();
            }
            leftType->unionSet(rightType);
            break;

        default:
            unreachable();
            break;
    }
}

}}}} // namespace nc::core::ir::types

/* vim:set et sts=4 sw=4: */

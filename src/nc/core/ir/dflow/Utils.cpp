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

#include "Utils.h"

#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/Unreachable.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>

#include "Dataflow.h"
#include "Value.h"

namespace nc {
namespace core {
namespace ir {

class Term;

namespace dflow {

const Term *getFirstCopy(const Term *term, const Dataflow &dataflow) {
    assert(term != nullptr);

    /* Terms that were already seen. */
    boost::unordered_set<const Term *> visited;

    do {
        visited.insert(term);

        if (term->isWrite()) {
            if (auto source = term->source()) {
                term = source;
            } else {
                break;
            }
        } else if (term->isRead()) {
            auto &definitions = dataflow.getDefinitions(term);

            if (definitions.chunks().size() == 1 &&
                definitions.chunks().front().location() == dataflow.getMemoryLocation(term) &&
                definitions.chunks().front().definitions().size() == 1 &&
                definitions.chunks().front().definitions().front()->isWrite())
            {
                term = definitions.chunks().front().definitions().front();
            } else {
                break;
            }
        } else {
            unreachable();
        }
    } while (!nc::contains(visited, term));

    return term;
}

bool isReturn(const Jump *jump, const Dataflow &dataflow) {
    assert(jump != nullptr);

    return isReturnAddress(jump->thenTarget(), dataflow) || isReturnAddress(jump->elseTarget(), dataflow);
}

bool isReturnAddress(const JumpTarget &target, const Dataflow &dataflow) {
    return target.address() && isReturnAddress(target.address(), dataflow);
}

bool isReturnAddress(const Term *term, const Dataflow &dataflow) {
    assert(term != nullptr);

    return dataflow.getValue(term)->isReturnAddress();
}

bool isRegisterSave(const Term *write, const MemoryLocation &stackPointer, const Dataflow &dataflow) {
    assert(write != nullptr);

    const auto *source = write->source();
    if (!source || !write->statement()->instruction()) return false;
    if (const auto *unary = source->asUnaryOperator()) source = unary->operand(); // FLOAT_VALUE of a vector register.

    const auto &location = dataflow.getMemoryLocation(write);
    if (!location || location.domain() != MemoryDomain::STACK || !source->asMemoryLocationAccess() ||
        !dataflow.getDefinitions(source).empty()) return false;

    // The same instruction changes the stack pointer.
    foreach (const auto *statement, write->statement()->basicBlock()->statements()) {
        if (statement->instruction() != write->statement()->instruction()) continue;
        const auto *assignment = statement->asAssignment();
        const auto *access = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
        if (access && access->memoryLocation() == stackPointer) return true;
    }
    return false;
}

namespace {

/**
 * Checks where a known value comes from.
 */
class AddressFinder {
    const Dataflow &dataflow_;
    bool certain_; ///< Whether the origin must be an address for sure.
    boost::unordered_map<const Term *, bool> results_;

public:
    AddressFinder(const Dataflow &dataflow, bool certain): dataflow_(dataflow), certain_(certain) {}

    bool hasAddress(const Term *term, int depth = 0) {
        if (depth > 64) return !certain_;
        term = getFirstCopy(term, dataflow_);
        // A value that depends on itself says nothing.
        const auto inserted = results_.insert(std::make_pair(term, certain_));
        if (!inserted.second) return inserted.first->second;
        const bool result = compute(term, depth);
        results_[term] = result;
        return result;
    }

private:
    bool compute(const Term *term, int depth) {
        if (const auto *constant = term->asConstant()) return constant->isAddress();
        if (const auto *binary = term->asBinaryOperator()) {
            switch (binary->operatorKind()) {
                case BinaryOperator::ADD:
                    return hasAddress(binary->left(), depth + 1) || hasAddress(binary->right(), depth + 1);
                case BinaryOperator::SUB:
                    return hasAddress(binary->left(), depth + 1);
                case BinaryOperator::OR:
                    // MOVZ and MOVK can build an absolute address.
                    return !certain_ && binary->size() == 64;
                default:
                    return false;
            }
        }
        if (const auto *unary = term->asUnaryOperator()) {
            return unary->operatorKind() == UnaryOperator::TRUNCATE && hasAddress(unary->operand(), depth + 1);
        }
        const auto &location = dataflow_.getMemoryLocation(term);
        // Unoptimized code keeps variables on the stack.
        if (term->isRead() && location && (term->asMemoryLocationAccess() || location.domain() == MemoryDomain::STACK)) {
            const auto &chunks = dataflow_.getDefinitions(term).chunks();
            if (chunks.size() == 1 && chunks.front().location() == location) {
                foreach (const auto *definition, chunks.front().definitions()) {
                    const bool result = definition->source() ? hasAddress(definition->source(), depth + 1) : !certain_;
                    if (result != certain_) return result;
                }
                return certain_;
            }
        }
        return !certain_;
    }
};

} // anonymous namespace

bool isAddress(const Term *term, const Dataflow &dataflow) {
    return AddressFinder(dataflow, true).hasAddress(term);
}

bool mayBeAddress(const Term *term, const Dataflow &dataflow) {
    return AddressFinder(dataflow, false).hasAddress(term);
}

bool isCleared(const Term *definition) {
    if (!definition->isWrite() || !definition->source()) return false;
    const auto *intrinsic = definition->source()->asIntrinsic();
    return intrinsic && intrinsic->intrinsicKind() == Intrinsic::CLEARED_BITS;
}

} // namespace dflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

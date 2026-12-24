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

#include "FunctionsGenerator.h"

#include <boost/range/adaptor/map.hpp>
#include <boost/unordered_set.hpp>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>

#include "BasicBlock.h"
#include "CFG.h"
#include "Jump.h"
#include "Function.h"
#include "Functions.h"
#include "Program.h"
#include "Statements.h"
#include "Terms.h"

#include <nc/core/arch/Instruction.h>

namespace nc {
namespace core {
namespace ir {

namespace {

void dfs(
    const CFG &cfg,
    const BasicBlock *basicBlock,
    boost::unordered_set<const BasicBlock *> &visited,
    std::vector<const BasicBlock *> &trace)
{
    visited.insert(basicBlock);
    trace.push_back(basicBlock);

    foreach (const BasicBlock *successor, cfg.getSuccessors(basicBlock)) {
        if (visited.find(successor) == visited.end()) {
            dfs(cfg, successor, visited, trace);
        }
    }
}

/**
 * \return The register to which a statement writes a constant, or nullptr.
 */
const MemoryLocationAccess *getConstantWrite(const Statement *statement) {
    const auto *assignment = statement ? statement->asAssignment() : nullptr;
    return assignment && assignment->right()->asConstant() ? assignment->left()->asMemoryLocationAccess() : nullptr;
}

/**
 * Lets jumps to blocks that only jump on go directly to the final target, and
 * removes these blocks. Unoptimized code has many of them. They would hide
 * conditions with several parts, breaks, and continues.
 */
void skipJumpsToJumps(Function *function) {
    auto getNext = [&](const BasicBlock *basicBlock) -> BasicBlock * {
        if (basicBlock == function->entry()) return nullptr;
        auto *jump = basicBlock->getJump();
        auto *next = jump && jump->isUnconditional() ? jump->thenTarget().basicBlock() : nullptr;
        if (!next || basicBlock->statements().front() == jump) return next;
        // 32-bit ARM instructions first set the program counter.
        const auto *first = getConstantWrite(basicBlock->statements().front());
        const auto *second = getConstantWrite(next->statements().front());
        return first && second && first->memoryLocation() == second->memoryLocation() &&
               basicBlock->statements().size() == 2 ? next : nullptr;
    };
    auto getFinal = [&](BasicBlock *basicBlock) -> BasicBlock * {
        boost::unordered_set<const BasicBlock *> visited;
        auto *result = basicBlock;
        while (auto *next = getNext(result)) {
            // An endless loop.
            if (!visited.insert(result).second) return basicBlock;
            result = next;
        }
        return result;
    };

    boost::unordered_set<const BasicBlock *> skipped, used;
    auto redirect = [&](JumpTarget &target, const JumpTarget &other) {
        if (!target.basicBlock()) return;
        auto *final = getFinal(target.basicBlock());
        // Conditional jumps have two different targets.
        if (final == target.basicBlock() || final == other.basicBlock()) return;
        skipped.insert(target.basicBlock());
        target.setBasicBlock(final);
    };
    foreach (auto *basicBlock, function->basicBlocks()) {
        if (auto *jump = basicBlock->getJump()) {
            redirect(jump->thenTarget(), jump->elseTarget());
            redirect(jump->elseTarget(), jump->thenTarget());
        }
    }
    if (skipped.empty()) return;

    // Skipped blocks can still be exception handlers or entries of jump tables.
    CFG cfg(function->basicBlocks(), CFG::JUMPS_AND_HANDLERS);
    std::vector<const BasicBlock *> trace;
    foreach (const auto *basicBlock, function->basicBlocks()) {
        if (!contains(skipped, basicBlock) && !getNext(basicBlock) && !contains(used, basicBlock)) {
            dfs(cfg, basicBlock, used, trace);
        }
    }
    std::vector<const BasicBlock *> unused;
    foreach (const auto *basicBlock, function->basicBlocks()) {
        if (getNext(basicBlock) && !contains(used, basicBlock)) unused.push_back(basicBlock);
    }
    foreach (const auto *basicBlock, unused) {
        function->basicBlocks().erase(basicBlock);
    }
}

} // anonymous namespace

void FunctionsGenerator::makeFunctions(const Program &program, Functions &functions) const {
    boost::unordered_set<const BasicBlock *> processed;

    CFG cfg(program.basicBlocks(), CFG::JUMPS_AND_HANDLERS);

    foreach (const BasicBlock *basicBlock, program.basicBlocks()) {
        if (basicBlock->address() && program.isThunk(*basicBlock->address())) processed.insert(basicBlock);
    }

    auto addFunction = [&](const std::vector<const BasicBlock *> &basicBlocks, const BasicBlock *entry) {
        auto function = makeFunction(basicBlocks, entry);
        /*
         * Nothing leads to this address. Leading bytes that are not an
         * instruction are constants between functions.
         */
        if (function->entry() && !program.isFunctionEntry(*entry->address()) &&
            cfg.getPredecessors(entry).empty()) {
            auto &statements = function->entry()->statements();
            while (!statements.empty() && statements.front()->instruction() &&
                   statements.front()->instruction()->isUnknown()) {
                statements.pop_front();
            }
        }
        if (function->isEmpty()) {
            return;
        }

        /*
         * If the function's entry starts with some no-ops, move the function's
         * entry's address to the first meaningful instruction, unless the
         * current address is a known function entry.
         */
        if (function->entry() && function->entry()->address() &&
            function->entry()->statements().front() &&
            function->entry()->statements().front()->instruction() &&
            *function->entry()->address() != function->entry()->statements().front()->instruction()->addr())
        {
            assert(*function->entry()->address() < function->entry()->statements().front()->instruction()->addr());
            if (!program.isFunctionEntry(*function->entry()->address())) {
                function->entry()->setAddress(function->entry()->statements().front()->instruction()->addr());
            }
        }

        functions.addFunction(std::move(function));
    };

    /* Generate functions with known entry points first. */
    foreach (const BasicBlock *basicBlock, program.basicBlocks()) {
        if (basicBlock->address() && program.isFunctionEntry(*basicBlock->address()) &&
            !program.isThunk(*basicBlock->address())) {
            boost::unordered_set<const BasicBlock *> visited;
            std::vector<const BasicBlock *> trace;

            dfs(cfg, basicBlock, visited, trace);
            addFunction(trace, basicBlock);
            processed.insert(trace.begin(), trace.end());
        }
    }

    /* Skip the code that never runs, but not what other code shares with it. */
    foreach (const BasicBlock *basicBlock, program.basicBlocks()) {
        if (basicBlock->address() && program.isDeadCode(*basicBlock->address()) &&
            cfg.getPredecessors(basicBlock).empty() && !contains(processed, basicBlock)) {
            boost::unordered_set<const BasicBlock *> visited, shared;
            std::vector<const BasicBlock *> trace, sharedTrace;

            dfs(cfg, basicBlock, visited, trace);
            foreach (const auto *reachable, trace) {
                foreach (const auto *predecessor, cfg.getPredecessors(reachable)) {
                    if (!contains(visited, predecessor) && !contains(shared, reachable)) dfs(cfg, reachable, shared, sharedTrace);
                }
            }
            foreach (const auto *reachable, trace) {
                if (!contains(shared, reachable)) processed.insert(reachable);
            }
        }
    }

    /* Single out all other possible functions. */
    foreach (const BasicBlock *basicBlock, program.basicBlocks()) {
        if (basicBlock->address() && cfg.getPredecessors(basicBlock).empty() && !contains(processed, basicBlock)) {
            std::vector<const BasicBlock *> trace;

            dfs(cfg, basicBlock, processed, trace);
            addFunction(trace, basicBlock);
        }
    }

    /* Single out remaining weird strongly connected components. */
    foreach (const BasicBlock *basicBlock, program.basicBlocks()) {
        if (basicBlock->address() && !contains(processed, basicBlock)) {
            std::vector<const BasicBlock *> trace;

            dfs(cfg, basicBlock, processed, trace);
            addFunction(trace, basicBlock);
        }
    }
}

std::unique_ptr<Function> FunctionsGenerator::makeFunction(const std::vector<const BasicBlock *> &basicBlocks, const BasicBlock *entry) const {
    assert(!basicBlocks.empty());

    /* Create a new function. */
    std::unique_ptr<Function> function(new Function);

    /* Clone basic blocks into it. */
    auto clones = cloneIntoFunction(basicBlocks, function.get());

    /* Set the entry basic block. */
    if (entry) {
        BasicBlock *clonedEntry = nc::find(clones, entry);
        assert(clonedEntry != nullptr && "Entry must have been cloned.");

        function->setEntry(clonedEntry);
        skipJumpsToJumps(function.get());
    }

    return function;
}

FunctionsGenerator::BasicBlockMap
FunctionsGenerator::cloneIntoFunction(const std::vector<const BasicBlock *> &basicBlocks, Function *function) {
    BasicBlockMap clones;

    /*
     * Clone basic blocks.
     */
    foreach (const BasicBlock *basicBlock, basicBlocks) {
        auto clone = basicBlock->clone();
        clones[basicBlock] = clone.get();
        function->addBasicBlock(std::move(clone));
    }

    /*
     * This function replaces all pointers to basic blocks in a jump target
     * by the pointers to their clones.
     */
    auto updateJumpTarget = [&](JumpTarget &target) {
        if (target.basicBlock()) {
            target.setBasicBlock(nc::find(clones, target.basicBlock()));
        }
        if (target.table()) {
            foreach (JumpTableEntry &entry, *target.table()) {
                entry.setBasicBlock(nc::find(clones, entry.basicBlock()));
            }
        }
    };

    /*
     * Update jump targets.
     */
    foreach (BasicBlock *basicBlock, clones | boost::adaptors::map_values) {
        foreach (auto statement, basicBlock->statements()) {
            if (auto call = statement->as<Call>()) {
                if (call->handler()) call->setHandler(nc::find(clones, call->handler()));
            }
        }
        if (ir::Jump *jump = basicBlock->getJump()) {
            updateJumpTarget(jump->thenTarget());
            updateJumpTarget(jump->elseTarget());

            /* Remove jumps to direct successors that were not cloned. */
            if (jump->isUnconditional() && !jump->thenTarget()) {
                basicBlock->statements().pop_back();
            }
        }
    }

    return clones;
}

} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

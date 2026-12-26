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

#include "GraphBuilder.h"

#include <algorithm>
#include <cassert>
#include <vector>

#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/CFG.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/dflow/Dataflow.h>
#include <nc/core/ir/dflow/Value.h>
#include <nc/core/ir/misc/PatternRecognition.h>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/make_unique.h>

#include "BasicNode.h"
#include "Graph.h"
#include "Region.h"

namespace nc {
namespace core {
namespace ir {
namespace cflow {

namespace {

/**
 * \return True if the basic block ends with a jump through a table. The check
 *         of the index is a part of the switch even if its result is known.
 */
bool isSwitch(const ir::BasicBlock *basicBlock, const dflow::Dataflow &dataflow) {
    const auto *jump = basicBlock->getJump();
    return jump && jump->isUnconditional() && jump->thenTarget().table() && !misc::getOnlyTableTarget(jump, dataflow);
}

/**
 * \return The only basic block to which the jump at the end of the given basic
 *         block can go although it has more targets, or nullptr.
 */
const ir::BasicBlock *getOnlySuccessor(const ir::BasicBlock *basicBlock, const dflow::Dataflow &dataflow) {
    const auto *jump = basicBlock->getJump();
    if (!jump) return nullptr;
    if (!jump->isConditional()) return misc::getOnlyTableTarget(jump, dataflow);

    const auto *thenBlock = jump->thenTarget().basicBlock();
    const auto *elseBlock = jump->elseTarget().basicBlock();
    if (!thenBlock || !elseBlock || thenBlock == elseBlock) return nullptr;

    const auto &condition = dataflow.getValue(jump->condition())->abstractValue();
    if (!condition.isConcrete()) return nullptr;
    const auto *possible = condition.asConcrete().value() ? thenBlock : elseBlock;
    return isSwitch(possible, dataflow) ? nullptr : possible;
}

} // anonymous namespace

void GraphBuilder::operator()(Graph &graph, const ir::Function *function, const dflow::Dataflow &dataflow) const {
    CFG cfg(function->basicBlocks());

    auto getReachable = [&](bool possible) {
        boost::unordered_set<const ir::BasicBlock *> result;
        std::vector<const ir::BasicBlock *> queue(1, function->entry());
        result.insert(function->entry());
        while (!queue.empty()) {
            const auto *basicBlock = queue.back();
            queue.pop_back();
            const auto *only = possible ? getOnlySuccessor(basicBlock, dataflow) : nullptr;
            foreach (const auto *successor, cfg.getSuccessors(basicBlock)) {
                if ((!only || successor == only) && result.insert(successor).second) queue.push_back(successor);
            }
        }
        return result;
    };

    /*
     * The code that only impossible jumps lead to does nothing. An example is
     * the check for zero in a division by a constant.
     */
    const auto normal = getReachable(false);
    const auto possible = getReachable(true);
    auto isDead = [&](const ir::BasicBlock *basicBlock) {
        return nc::contains(normal, basicBlock) && !nc::contains(possible, basicBlock);
    };

    /* Create the root bulk region. */
    graph.setRoot(graph.addNode(std::make_unique<Region>(Region::UNKNOWN)));

    /*
     * Create nodes.
     */
    boost::unordered_map<const ir::BasicBlock *, Node *> basicBlock2node;

    foreach (const ir::BasicBlock *basicBlock, function->basicBlocks()) {
        if (isDead(basicBlock)) continue;
        auto node = graph.addNode(std::make_unique<BasicNode>(basicBlock));
        graph.root()->nodes().push_back(node);
        node->setParent(graph.root());
        basicBlock2node[basicBlock] = node;
    }
    graph.root()->setEntry(basicBlock2node[function->entry()]);

    // An exception handler can continue in the middle of a loop or a branch.
    // Do not let such jumps spoil the structure of the normal code.
    const bool hasHandlers = std::any_of(function->basicBlocks().begin(), function->basicBlocks().end(),
        [](const ir::BasicBlock *basicBlock) {
            foreach (const ir::Statement *statement, basicBlock->statements()) {
                const auto *call = statement->asCall();
                if (call && call->handler()) return true;
            }
            return false;
        });

    /*
     * Create edges.
     */
    foreach (const ir::BasicBlock *tailBasicBlock, function->basicBlocks()) {
        if (isDead(tailBasicBlock)) continue;
        Node *tail = nc::find(basicBlock2node, tailBasicBlock);
        assert(tail);

        const auto *only = getOnlySuccessor(tailBasicBlock, dataflow);
        foreach (const ir::BasicBlock *headBasicBlock, cfg.getSuccessors(tailBasicBlock)) {
            if ((only && headBasicBlock != only) || isDead(headBasicBlock)) continue;
            Node *head = nc::find(basicBlock2node, headBasicBlock);
            assert(head);

            if (hasHandlers && !nc::contains(normal, tailBasicBlock) && nc::contains(normal, headBasicBlock)) {
                head->setHasOtherPredecessors();
                continue;
            }
            graph.createEdge(tail, head);
        }
    }
}

} // namespace cflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

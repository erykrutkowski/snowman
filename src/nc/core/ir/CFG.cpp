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

#include "CFG.h"

#include <algorithm>

#include <QTextStream>

#include <boost/unordered_set.hpp>

#include <nc/common/Foreach.h>

#include "BasicBlock.h"
#include "Jump.h"
#include "Statements.h"

namespace nc {
namespace core {
namespace ir {

CFG::CFG(const BasicBlocks &basicBlocks, Edges edges):
    basicBlocks_(basicBlocks)
{
    foreach (const BasicBlock *basicBlock, basicBlocks) {
        if (const Jump *jump = basicBlock->getJump()) {
            addConnections(basicBlock, jump->thenTarget());
            addConnections(basicBlock, jump->elseTarget());
        }
        if (edges == JUMPS_AND_HANDLERS) {
            foreach (const auto *statement, basicBlock->statements()) {
                const auto *call = statement->asCall();
                if (call && call->handler()) {
                    addConnection(basicBlock, call->handler());
                }
            }
        }
    }

#ifndef NDEBUG
    boost::unordered_set<const BasicBlock *> set(basicBlocks.begin(), basicBlocks.end());
    foreach (auto &pair, predecessors_) {
        assert(nc::contains(set, pair.first));
        foreach (const BasicBlock *predecessor, pair.second) {
            assert(nc::contains(set, predecessor));
        }
    }
    foreach (auto &pair, successors_) {
        assert(nc::contains(set, pair.first));
        foreach (const BasicBlock *successor, pair.second) {
            assert(nc::contains(set, successor));
        }
    }
#endif
}

void CFG::addConnections(const BasicBlock *predecessor, const JumpTarget &jumpTarget) {
    assert(predecessor);

    if (jumpTarget.basicBlock()) {
        addConnection(predecessor, jumpTarget.basicBlock());
    }
    if (jumpTarget.table()) {
        foreach (const JumpTableEntry &entry, *jumpTarget.table()) {
            if (entry.basicBlock()) {
                addConnection(predecessor, entry.basicBlock());
            }
        }
    }
}

void CFG::addConnection(const BasicBlock *predecessor, const BasicBlock *successor) {
    assert(predecessor != nullptr);
    assert(successor != nullptr);

    // Many entries of a jump table can have the same target.
    auto &successors = successors_[predecessor];
    if (nc::contains(successors, successor)) return;

    successors.push_back(successor);
    predecessors_[successor].push_back(predecessor);
}

std::vector<const BasicBlock *> CFG::getReversePostorder() const {
    std::vector<const BasicBlock *> result;
    result.reserve(basicBlocks_.size());

    boost::unordered_set<const BasicBlock *> visited;
    std::vector<std::pair<const BasicBlock *, std::size_t>> stack; // With the number of the next successor.

    foreach (const BasicBlock *root, basicBlocks_) {
        if (!visited.insert(root).second) continue;
        stack.push_back(std::make_pair(root, 0));
        while (!stack.empty()) {
            const auto *basicBlock = stack.back().first;
            const auto &successors = getSuccessors(basicBlock);
            if (stack.back().second == successors.size()) {
                result.push_back(basicBlock);
                stack.pop_back();
            } else {
                const auto *successor = successors[stack.back().second++];
                if (visited.insert(successor).second) stack.push_back(std::make_pair(successor, 0));
            }
        }
    }

    std::reverse(result.begin(), result.end());
    return result;
}

void CFG::print(QTextStream &out) const {
    foreach (const BasicBlock *basicBlock, basicBlocks()) {
        out << *basicBlock;
    }

    foreach (auto &pair, successors_) {
        foreach (const BasicBlock *successor, pair.second) {
            out << "basicBlock" << pair.first << " -> basicBlock" << successor << ';' << '\n';
        }
    }
}

} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

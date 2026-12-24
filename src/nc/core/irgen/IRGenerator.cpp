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

#include "IRGenerator.h"

#include <algorithm>
#include <cassert>
#include <climits>
#include <queue>

#include <boost/range/algorithm_ext/is_sorted.hpp>
#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/Disassembler.h>
#include <nc/core/arch/Instructions.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Reader.h>
#include <nc/core/image/Section.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Program.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/dflow/Dataflow.h>
#include <nc/core/ir/dflow/DataflowAnalyzer.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/dflow/Value.h>
#include <nc/core/ir/misc/ArrayAccess.h>
#include <nc/core/ir/misc/BoundsCheck.h>
#include <nc/core/ir/misc/PatternRecognition.h>

#include "InstructionAnalyzer.h"

namespace nc {
namespace core {
namespace irgen {

IRGenerator::IRGenerator(const image::Image *image, const arch::Instructions *instructions, ir::Program *program,
    const CancellationToken &canceled, const LogToken &log):
    image_(image), instructions_(instructions), program_(program), canceled_(canceled), log_(log)
{
    assert(image);
    assert(instructions);
    assert(program);
}

IRGenerator::~IRGenerator() {}

void IRGenerator::generate() {
    image_->platform().architecture()->createInstructionAnalyzer()->createStatements(instructions_, program_, canceled_, log_);

#ifndef NDEBUG
    /*
     * Check statements are sorted by their instructions' addresses.
     * ir::Program::createBasicBlock(ByteAddr) relies on this while splitting basic blocks.
     */
    foreach (auto basicBlock, program_->basicBlocks()) {
        assert((boost::is_sorted(basicBlock->statements(), [](const ir::Statement *a, const ir::Statement *b) -> bool {
            return a->instruction()->addr() < b->instruction()->addr();
        })));
    }
#endif

    // Keep symbol names even if the entry instruction has no dataflow effect.
    // Respect partial disassembly by requiring an actual instruction here.
    auto declareEntry = [&](ByteAddr addr) {
        if (instructions_->get(addr)) {
            program_->createBasicBlock(addr);
            program_->addDeclaredEntry(addr);
        }
    };
    if (image_->entrypoint()) {
        declareEntry(*image_->entrypoint());
    }
    for (const auto *symbol : image_->symbols()) {
        if (symbol->type() == image::SymbolType::FUNCTION && symbol->value() &&
            symbol->section() && symbol->section()->isCode()) {
            declareEntry(*symbol->value());
        }
    }

    /* Compute jump targets. */
    foreach (auto basicBlock, program_->basicBlocks()) {
        computeJumpTargets(basicBlock);
        canceled_.poll();
    }
    computeRelativeJumpTables();

#ifndef NDEBUG
    /*
     * Check that a terminator statement is always the last statement in the basic block.
     */
    foreach (auto basicBlock, program_->basicBlocks()) {
        foreach (auto statement, basicBlock->statements()) {
            if (statement->isTerminator()) {
                assert(statement == basicBlock->statements().back());
            }
        }
    }
#endif

    /* Add jumps to direct successors where necessary. */
    foreach (auto basicBlock, program_->basicBlocks()) {
        addJumpToDirectSuccessor(basicBlock);
        canceled_.poll();
    }
}

void IRGenerator::computeJumpTargets(ir::BasicBlock *basicBlock) {
    assert(basicBlock != nullptr);

    /* Prepare context for quick and dirty dataflow analysis. */
    ir::dflow::Dataflow dataflow;
    ir::dflow::DataflowAnalyzer analyzer(dataflow, image_->platform().architecture(), canceled_, log_);
    ir::dflow::ReachingDefinitions definitions;

    foreach (auto statement, basicBlock->statements()) {
        analyzer.execute(statement, definitions);

        switch (statement->kind()) {
            case ir::Statement::INLINE_ASSEMBLY: {
                /*
                 * Inline assembly can do unpredictable things.
                 * Therefore, clear the reaching definitions.
                 */
                if (!statement->as<ir::InlineAssembly>()->preservesRegisters()) {
                    definitions.clear();
                }
                break;
            }
            case ir::Statement::CALL: {
                auto call = statement->asCall();
                auto addressValue = dataflow.getValue(call->target());

                /* Record information about the function entry. */
                if (addressValue->abstractValue().isConcrete()) {
                    ByteAddr address = addressValue->abstractValue().asConcrete().value();

                    program_->addCalledAddress(address);
                    program_->createBasicBlock(address);
                } else {
                    foreach (ByteAddr address, getJumpTableEntries(call->target(), dataflow)) {
                        program_->addCalledAddress(address);
                        program_->createBasicBlock(address);
                    }
                }

                /*
                 * A call can do unpredictable things.
                 * Therefore, clear the reaching definitions.
                 */
                definitions.clear();
                break;
            }
            case ir::Statement::JUMP: {
                auto jump = statement->as<ir::Jump>();

                /* If the target basic block is unknown, try to guess it. */
                computeJumpTarget(jump->thenTarget(), dataflow);
                computeJumpTarget(jump->elseTarget(), dataflow);

                const auto &target = jump->thenTarget();
                if (jump->isUnconditional() && target.address() && !target.basicBlock() && !target.table()) {
                    auto address = ir::dflow::getFirstCopy(target.address(), dataflow)->asBinaryOperator();
                    if (address && address->operatorKind() == ir::BinaryOperator::ADD) {
                        relativeJumps_.push_back(jump);
                    }
                }
                break;
            }
        }

        if (statement->isTerminator() && statement->basicBlock()->address() && statement->instruction()) {
            program_->createBasicBlock(statement->instruction()->endAddr());
        }
    }
}

void IRGenerator::computeJumpTarget(ir::JumpTarget &target, const ir::dflow::Dataflow &dataflow) {
    if (target.address() && !target.basicBlock() && !target.table()) {
        const ir::dflow::Value *addressValue = dataflow.getValue(target.address());

        if (addressValue->abstractValue().isConcrete()) {
            target.setBasicBlock(program_->createBasicBlock(addressValue->abstractValue().asConcrete().value()));
        } else {
            auto entries = getJumpTableEntries(target.address(), dataflow);

            if (!entries.empty()) {
                auto table = std::make_unique<ir::JumpTable>();

                foreach (ByteAddr targetAddress, entries) {
                    table->push_back(ir::JumpTableEntry(targetAddress, program_->createBasicBlock(targetAddress)));
                }
                target.setTable(std::move(table));
            }
        }
    }
}

std::vector<ByteAddr> IRGenerator::getJumpTableEntries(const ir::Term *target, const ir::dflow::Dataflow &dataflow) {
    std::vector<ByteAddr> result;

    auto arrayAccess = ir::misc::recognizeArrayAccess(target, dataflow);
    if (!arrayAccess) {
        return result;
    }

    /* Safety net. */
    const std::size_t maxTableEntries = 65536;
    const ByteSize entrySize = target->size() / CHAR_BIT;

    image::Reader reader(image_);

    auto byteOrder = image_->platform().architecture()->getByteOrder(ir::MemoryDomain::MEMORY);

    ByteAddr address = arrayAccess.base();
    while (auto entry = reader.readInt<ByteAddr>(address, entrySize, byteOrder)) {
        if (!isInstructionAddress(*entry)) {
            break;
        }
        result.push_back(*entry);
        address += arrayAccess.stride();

        if (result.size() > maxTableEntries) {
            log_.warning(tr("Jump table at address %1 seems to have more than %2 entries.").arg(address).arg(maxTableEntries));
            break;
        }
    }

    return result;
}

void IRGenerator::computeRelativeJumpTables() {
    if (relativeJumps_.empty()) return;

    // Tables created here do not add a predecessor to the block with the
    // bounds check, except for a switch in a loop. The path stops there.
    boost::unordered_map<const ir::BasicBlock *, std::vector<ir::BasicBlock *>> predecessors;
    foreach (auto basicBlock, program_->basicBlocks()) {
        if (!basicBlock->getTerminator()) {
            if (basicBlock->successorAddress()) {
                predecessors[program_->getBasicBlockStartingAt(*basicBlock->successorAddress())].push_back(basicBlock);
            }
        } else if (auto jump = basicBlock->getJump()) {
            auto addTarget = [&](const ir::JumpTarget &target) {
                if (target.basicBlock()) predecessors[target.basicBlock()].push_back(basicBlock);
                if (target.table()) {
                    foreach (const auto &entry, *target.table()) predecessors[entry.basicBlock()].push_back(basicBlock);
                }
            };
            addTarget(jump->thenTarget());
            addTarget(jump->elseTarget());
        }
    }

    // Read all the tables before splitting any basic block.
    std::vector<std::pair<ir::Jump *, std::vector<ByteAddr>>> tables;
    foreach (auto jump, relativeJumps_) {
        std::vector<ir::BasicBlock *> path(1, jump->basicBlock());
        while (path.size() < 8) {
            const auto *first = path.back();
            if (first->address() && program_->isFunctionEntry(*first->address())) break;
            const auto &incoming = nc::find(predecessors, first);
            if (incoming.size() != 1 || nc::contains(path, incoming.front())) break;
            path.push_back(incoming.front());
        }
        std::reverse(path.begin(), path.end());
        auto entries = getRelativeJumpTableEntries(path);
        if (!entries.empty()) tables.push_back(std::make_pair(jump, std::move(entries)));
        canceled_.poll();
    }
    foreach (const auto &pair, tables) {
        auto table = std::make_unique<ir::JumpTable>();
        foreach (ByteAddr address, pair.second) {
            table->push_back(ir::JumpTableEntry(address, program_->createBasicBlock(address)));
        }
        pair.first->thenTarget().setTable(std::move(table));
    }
    relativeJumps_.clear();
}

std::vector<ByteAddr> IRGenerator::getRelativeJumpTableEntries(const std::vector<ir::BasicBlock *> &path) {
    std::vector<ByteAddr> result;

    ir::dflow::Dataflow dataflow;
    ir::dflow::DataflowAnalyzer analyzer(dataflow, image_->platform().architecture(), canceled_, log_);
    ir::dflow::ReachingDefinitions definitions;
    foreach (auto basicBlock, path) {
        foreach (auto statement, basicBlock->statements()) {
            analyzer.execute(statement, definitions);
            if (statement->kind() == ir::Statement::CALL ||
                (statement->kind() == ir::Statement::INLINE_ASSEMBLY &&
                 !statement->as<ir::InlineAssembly>()->preservesRegisters())) {
                definitions.clear();
            }
        }
    }

    const auto *target = path.back()->getJump()->thenTarget().address();
    const auto access = ir::misc::recognizeJumpTableAccess(target, dataflow);
    if (!access || !access.relative) return result;

    boost::optional<ConstantValue> maxValue;
    for (std::size_t i = path.size() - 1; i > 0 && !maxValue; --i) {
        if (auto jump = path[i - 1]->getJump()) {
            auto check = ir::misc::recognizeBoundsCheck(jump, path[i], dataflow);
            if (check && ir::misc::isSameIndex(check.index(), access.entry.index(), dataflow)) {
                maxValue = check.maxValue();
            }
        }
    }
    if (!maxValue || *maxValue >= 65536) return result;

    image::Reader reader(image_);
    const auto byteOrder = image_->platform().architecture()->getByteOrder(ir::MemoryDomain::MEMORY);
    const ByteSize entrySize = access.entrySize / CHAR_BIT;
    for (ConstantValue i = 0; i <= *maxValue; ++i) {
        auto entry = reader.readInt<ConstantValue>(access.entry.base() + i * entrySize, entrySize, byteOrder);
        if (!entry) return std::vector<ByteAddr>();
        const ConstantValue offset = access.isSigned ? signExtend(*entry, access.entrySize) : *entry;
        const ByteAddr address = SizedValue(target->size(), access.base + (offset << access.shift)).value();
        if (!isInstructionAddress(address)) return std::vector<ByteAddr>();
        result.push_back(address);
    }
    return result;
}

bool IRGenerator::isInstructionAddress(ByteAddr address) {
    if (instructions_->get(address)) {
        return true;
    }

    auto section = image_->getSectionContainingAddress(address);
    if (!section || !section->isExecutable()) {
        return false;
    }

    if (!disassembler_) {
        disassembler_ = image_->platform().architecture()->createDisassembler();
    }

    return disassembler_->disassembleSingleInstruction(address, section) != nullptr;
}

void IRGenerator::addJumpToDirectSuccessor(ir::BasicBlock *basicBlock) {
    assert(basicBlock != nullptr);

    if (!basicBlock->getTerminator()) {
        if (basicBlock->successorAddress() && basicBlock->successorAddress() != basicBlock->address()) {
            if (auto directSuccessor = program_->getBasicBlockStartingAt(*basicBlock->successorAddress())) {
                basicBlock->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(directSuccessor)));
            }
        }
    }
}

} // namespace irgen
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

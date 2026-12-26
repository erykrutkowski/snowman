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
#include <functional>
#include <map>
#include <set>
#include <queue>

#include <boost/range/algorithm_ext/is_sorted.hpp>
#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <QStringList>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/Disassembler.h>
#include <nc/core/arch/Instructions.h>
#include <nc/core/arch/Register.h>
#include <nc/core/arch/Registers.h>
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

namespace {

/** Whether a symbol marks a piece of another function, with the same frame. */
bool isFunctionPart(const image::Image *image, ByteAddr address) {
    const auto *symbol = image->getSymbol(address);
    return image->isFunctionPart(address) ||
           (symbol && (symbol->name().endsWith(QLatin1String(".cold")) || symbol->name().contains(QLatin1String(".cold.")) ||
                       symbol->name().startsWith(QLatin1String("OUTLINED_FUNCTION_"))));
}

} // anonymous namespace

void IRGenerator::generate() {
    // Calls refer to imported functions directly. Their stubs are not a
    // part of the program that a reader is interested in.
    arch::Instructions instructions;
    foreach (const auto &instruction, instructions_->all()) {
        if (!image_->isStub(instruction->addr())) instructions.add(instruction);
    }
    image_->platform().architecture()->createInstructionAnalyzer()->createStatements(&instructions, program_, canceled_, log_);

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
            symbol->section() && symbol->section()->isCode() && !isFunctionPart(image_, *symbol->value())) {
            declareEntry(*symbol->value());
        }
    }

    foreach (const auto &range, image_->functionRanges()) {
        if (!instructions.get(range.first) || isFunctionPart(image_, range.first)) continue;
        // LLVM can also jump to the code that it moved out of several functions.
        const auto *basicBlock = program_->createBasicBlock(range.first);
        if (!basicBlock || !usesCallerState(basicBlock, false)) declareEntry(range.first);
    }

    foreach (const auto &pair, image_->exceptionHandlers()) {
        if (instructions_->get(pair.second.address)) program_->createBasicBlock(pair.second.address);
    }

    /* Compute jump targets. */
    foreach (auto basicBlock, program_->basicBlocks()) {
        computeJumpTargets(basicBlock);
        canceled_.poll();
    }
    // A call or a jump into a basic block splits it. The statements after this
    // place are then examined again, as a part of the new basic block.
    boost::unordered_set<const ir::Statement *> seen;
    directCalls_.erase(std::remove_if(directCalls_.begin(), directCalls_.end(),
        [&](const std::pair<ir::Call *, ByteAddr> &pair) { return !seen.insert(pair.first).second; }), directCalls_.end());
    relativeJumps_.erase(std::remove_if(relativeJumps_.begin(), relativeJumps_.end(),
        [&](const ir::Jump *jump) { return !seen.insert(jump).second; }), relativeJumps_.end());

    // There can be a call of outlined code between a jump and the code that
    // computes its target. The second pass handles calls through thunks.
    inlineOutlinedCode();
    computeRelativeJumpTables();
    computeThunks();
    resolveCalls();
    makeTailCalls();
    inlineOutlinedCode();
    addExceptionHandlers();
    findEndlessCalls();
    propagateNoReturn();
    findDeadCode();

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
    ir::dflow::DataflowAnalyzer analyzer(dataflow, image_->platform().architecture(), canceled_, log_, image_);
    ir::dflow::ReachingDefinitions definitions;

    const ir::Call *lastCall = nullptr;
    foreach (auto statement, basicBlock->statements()) {
        analyzer.execute(statement, definitions);

        switch (statement->kind()) {
            case ir::Statement::ASSIGNMENT: {
                const auto *right = statement->asAssignment()->right();
                if (const auto *dereference = right->asDereference()) right = dereference->address();
                const auto &value = dataflow.getValue(right)->abstractValue();
                if (value.isConcrete() && value.size() == image_->platform().architecture()->bitness()) {
                    const ByteAddr address = value.asConcrete().value();
                    const auto *section = image_->getSectionContainingAddress(address);
                    if (section && !section->isCode()) dataAddresses_.insert(address);
                }
                break;
            }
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
                auto call = statement->as<ir::Call>();
                auto addressValue = dataflow.getValue(call->target());
                lastCall = call;

                /* Record information about the function entry. */
                if (addressValue->abstractValue().isConcrete()) {
                    ByteAddr address = image_->skipStub(addressValue->abstractValue().asConcrete().value());

                    program_->addCalledAddress(address);
                    program_->createBasicBlock(address);
                    directCalls_.push_back(std::make_pair(call, address));
                    instruction2callee_[call->instruction()] = address;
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

                // This is a return in the next function; see findEndlessCalls().
                const auto *address = jump->thenTarget().address();
                if (lastCall && lastCall->instruction() && address && address->asMemoryLocationAccess()) {
                    const auto &value = dataflow.getValue(address)->abstractValue();
                    if (value.isConcrete() &&
                        static_cast<ByteAddr>(value.asConcrete().value()) == lastCall->instruction()->endAddr()) break;
                }

                // An index of a table is not constant. If it looks like that, the
                // program also jumps to an instruction between here and the
                // definition of the index, but this jump is not known yet.
                if (jump->isUnconditional() && address && dataflow.getValue(address)->abstractValue().isConcrete()) {
                    const auto access = ir::misc::recognizeJumpTableAccess(address, dataflow);
                    if (access && access.relative) {
                        relativeJumps_.push_back(jump);
                        break;
                    }
                }

                /* If the target basic block is unknown, try to guess it. */
                computeJumpTarget(jump->thenTarget(), dataflow);
                computeJumpTarget(jump->elseTarget(), dataflow);

                const auto &target = jump->thenTarget();
                if (jump->isUnconditional() && target.address() && !target.basicBlock() && !target.table()) {
                    auto address = ir::dflow::getFirstCopy(target.address(), dataflow)->asBinaryOperator();
                    if (address && address->operatorKind() == ir::BinaryOperator::ADD) {
                        relativeJumps_.push_back(jump);
                    } else if (target.address()->asMemoryLocationAccess() &&
                               dataflow.getDefinitions(target.address()).empty()) {
                        // The computation of the target can be in another basic
                        // block, or there is outlined code after it.
                        const auto *reg = image_->platform().architecture()->registers()->getRegister(
                            target.address()->asMemoryLocationAccess()->memoryLocation());
                        if (reg && !QStringList({"lr", "r14", "x30"}).contains(reg->lowercaseName())) {
                            relativeJumps_.push_back(jump);
                        }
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
    // A table makes the code of its branches reachable, and with it another
    // table. If no table is left, the remaining indexes can be constant.
    for (bool unchecked = false; !relativeJumps_.empty();) {
        const auto njumps = relativeJumps_.size();
        computeReachableJumpTables(unchecked);
        if (relativeJumps_.size() != njumps) {
            unchecked = false;
        } else if (!unchecked) {
            unchecked = true;
        } else if (computeConstantJumps()) {
            unchecked = false;
        } else {
            break;
        }
    }
    relativeJumps_.clear();
}

bool IRGenerator::computeConstantJumps() {
    const auto predecessors = getPredecessors();
    std::vector<ir::Jump *> unresolvedJumps;
    foreach (auto jump, relativeJumps_) {
        auto &target = jump->thenTarget();
        {
            ir::dflow::Dataflow dataflow;
            executeUntil(jump, dataflow);
            computeJumpTarget(target, dataflow);
        }
        if (!target.basicBlock() && !target.table()) {
            // Without optimizations, the index goes through the stack.
            std::vector<ir::BasicBlock *> path(1, jump->basicBlock());
            extendPath(path, predecessors);
            std::vector<std::unique_ptr<ir::Assignment>> bases;
            ir::dflow::Dataflow dataflow;
            ir::dflow::DataflowAnalyzer analyzer(dataflow, image_->platform().architecture(), canceled_, log_, image_);
            ir::dflow::ReachingDefinitions knownDefinitions;
            executePath(path, knownDefinitions, analyzer);
            if (addStackBases(path, dataflow, bases)) {
                foreach (const auto &assignment, bases) analyzer.execute(assignment.get(), knownDefinitions);
                executePath(path, knownDefinitions, analyzer);
            }
            if (dataflow.getValue(target.address())->abstractValue().isConcrete()) computeJumpTarget(target, dataflow);
        }
        if (!target.basicBlock() && !target.table()) unresolvedJumps.push_back(jump);
        canceled_.poll();
    }
    const bool changed = unresolvedJumps.size() != relativeJumps_.size();
    relativeJumps_ = std::move(unresolvedJumps);
    return changed;
}

IRGenerator::Predecessors IRGenerator::getPredecessors() const {
    Predecessors predecessors;
    foreach (auto basicBlock, program_->basicBlocks()) {
        if (!basicBlock->getTerminator()) {
            if (basicBlock->successorAddress()) {
                predecessors[program_->getBasicBlockStartingAt(*basicBlock->successorAddress())].push_back(basicBlock);
            }
        } else if (auto jump = basicBlock->getJump()) {
            auto addTarget = [&](const ir::JumpTarget &target) {
                if (target.basicBlock()) predecessors[target.basicBlock()].push_back(basicBlock);
                if (target.table()) {
                    foreach (const auto &entry, *target.table()) {
                        if (entry.basicBlock()) predecessors[entry.basicBlock()].push_back(basicBlock);
                    }
                }
            };
            addTarget(jump->thenTarget());
            addTarget(jump->elseTarget());
        }
    }
    return predecessors;
}

void IRGenerator::computeReachableJumpTables(bool unchecked) {
    // Tables created here do not add a predecessor to the block with the
    // bounds check, except for a switch in a loop. The path stops there.
    const auto predecessors = getPredecessors();

    // Read all the tables before splitting any basic block.
    std::vector<std::pair<ir::Jump *, std::vector<ByteAddr>>> tables;
    std::vector<ir::Jump *> unresolvedJumps;
    foreach (auto jump, relativeJumps_) {
        std::vector<ir::BasicBlock *> path(1, jump->basicBlock());
        extendPath(path, predecessors);
        recordReloadedAddresses(path, predecessors);
        std::vector<ByteAddr> entries;
        for (auto source : {TableSize::CHECK, TableSize::MASK, TableSize::GUESS}) {
            if (source == TableSize::GUESS && !unchecked) break;
            std::size_t npaths = 0;
            if (findJumpTableEntries(path, predecessors, source, npaths, entries) && !entries.empty()) break;
            entries.clear();
        }
        if (!entries.empty()) {
            // The other analyses can know less, e.g. when this function ends
            // with a call that seems to return.
            recordAddresses(jump->basicBlock(), predecessors);
            tables.push_back(std::make_pair(jump, std::move(entries)));
        } else {
            unresolvedJumps.push_back(jump);
        }
        canceled_.poll();
    }
    foreach (const auto &pair, tables) {
        auto table = std::make_unique<ir::JumpTable>();
        foreach (ByteAddr address, pair.second) {
            table->push_back(ir::JumpTableEntry(address,
                isFunctionEnd(address, pair.first) ? nullptr : program_->createBasicBlock(address)));
        }
        pair.first->thenTarget().setTable(std::move(table));
    }
    relativeJumps_ = std::move(unresolvedJumps);
}

void IRGenerator::recordReloadedAddresses(const std::vector<ir::BasicBlock *> &path, const Predecessors &predecessors) {
    const auto addressSize = image_->platform().architecture()->bitness();
    foreach (auto *basicBlock, path) {
        std::vector<std::pair<const ir::Assignment *, SizedValue>> addresses;
        const ir::Assignment *load = nullptr;
        foreach (const auto *statement, basicBlock->statements()) {
            const auto *assignment = statement->asAssignment();
            const auto *access = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
            // It can be known since the last time.
            if (load && !(access && access->memoryLocation() == load->left()->asMemoryLocationAccess()->memoryLocation() &&
                          assignment->right()->asConstant())) {
                std::vector<const ir::Term *> direct;
                const auto &location = load->left()->asMemoryLocationAccess()->memoryLocation();
                const auto address = findConstant(location, basicBlock, predecessors, direct, 0, statement);
                const auto *section = address ? image_->getSectionContainingAddress(address->value()) : nullptr;
                if (section && !section->isCode()) addresses.push_back(std::make_pair(load, *address));
            }
            load = access && access->size() == addressSize && getStackSlot(assignment->right()) ? assignment : nullptr;
        }
        foreach (const auto &pair, addresses) {
            auto copy = std::make_unique<ir::Assignment>(pair.first->left()->clone(), std::make_unique<ir::Constant>(pair.second));
            copy->setInstruction(pair.first->instruction());
            basicBlock->insertAfter(pair.first, std::move(copy));
        }
    }
}

void IRGenerator::recordAddresses(ir::BasicBlock *basicBlock, const Predecessors &predecessors) {
    const auto addressSize = image_->platform().architecture()->bitness();
    ir::dflow::Dataflow dataflow;
    executeUntil(basicBlock->statements().back(), dataflow);
    std::vector<ir::MemoryLocation> locations;
    foreach (const auto &termAndDefinitions, dataflow.term2definitions()) {
        const auto *read = termAndDefinitions.first->asMemoryLocationAccess();
        if (read && read->isRead() && termAndDefinitions.second.empty() && read->size() == addressSize &&
            !nc::contains(locations, read->memoryLocation())) locations.push_back(read->memoryLocation());
    }
    foreach (const auto &location, locations) {
        std::vector<const ir::Term *> direct;
        const auto address = findConstant(location, basicBlock, predecessors, direct, 0);
        const auto *section = address ? image_->getSectionContainingAddress(address->value()) : nullptr;
        if (!section || section->isCode()) continue;
        std::unique_ptr<ir::Term> value = std::make_unique<ir::Constant>(*address);
        if (const auto *unary = direct.front()->source()->asUnaryOperator()) {
            if (unary->operatorKind() == ir::UnaryOperator::BITS_TO_FLOAT) {
                value = std::make_unique<ir::UnaryOperator>(ir::UnaryOperator::BITS_TO_FLOAT, std::move(value), addressSize);
            }
        }
        auto assignment = std::make_unique<ir::Assignment>(std::make_unique<ir::MemoryLocationAccess>(location), std::move(value));
        assignment->setInstruction(basicBlock->statements().front()->instruction());
        basicBlock->pushFront(std::move(assignment));
    }
}

void IRGenerator::extendPath(std::vector<ir::BasicBlock *> &path, const Predecessors &predecessors) const {
    for (std::size_t nblocks = 1; nblocks < 8; ++nblocks) {
        const auto *first = path.front();
        if (first->address() && program_->isFunctionEntry(*first->address())) break;
        const auto &incoming = nc::find(predecessors, first);
        if (incoming.size() != 1 || nc::contains(path, incoming.front())) break;
        path.insert(path.begin(), incoming.front());
    }
}

IRGenerator::StackSlot IRGenerator::getStackSlot(const ir::Term *term) const {
    StackSlot result;
    const auto *dereference = term->asDereference();
    if (!dereference) return result;
    const auto *base = dereference->address();
    const auto *sum = base->asBinaryOperator();
    ConstantValue offset = 0;
    if (sum && sum->operatorKind() == ir::BinaryOperator::ADD && sum->right()->asConstant()) {
        base = sum->left();
        offset = sum->right()->asConstant()->value().value();
    }
    const auto *access = base->asMemoryLocationAccess();
    const auto *architecture = image_->platform().architecture();
    const auto *reg = access && access->isRead() ? architecture->registers()->getRegister(access->memoryLocation()) : nullptr;
    if (!reg || (architecture->name() != QLatin1String("aarch64") &&
                 !architecture->name().startsWith(QLatin1String("arm"))) ||
        !QStringList({"sp", "r13", "x29", "fp", "r7", "r11"}).contains(reg->lowercaseName())) return result;
    result.base = access->memoryLocation();
    result.offset = offset;
    result.size = dereference->size();
    return result;
}

bool IRGenerator::findDefinitions(const ir::MemoryLocation &location, const ir::BasicBlock *basicBlock,
                                  const Predecessors &predecessors, std::vector<const ir::Term *> &direct,
                                  std::vector<const ir::Term *> &results, bool lowPart, const ir::Statement *before,
                                  std::vector<ir::MemoryLocation> *arguments) {
    // A place where a register or a stack slot must have the value: before a
    // statement, or at the end of a basic block.
    struct Place {
        ir::MemoryLocation location;
        const ir::BasicBlock *basicBlock;
        const ir::Statement *statement;
        StackSlot slot;
    };
    std::vector<Place> queue;
    std::set<std::pair<std::pair<ir::MemoryLocation, ConstantValue>, const ir::BasicBlock *>> visited;

    // Returns false if the value comes from the caller. A basic block without
    // predecessors is a branch of a jump that is not resolved yet. A function
    // only saves the values of the preserved registers for its caller, and its
    // stack slots have no values yet. If it seems to use them, some path is not
    // possible, e.g. a call does not return.
    auto addPredecessors = [&](const ir::MemoryLocation &where, const StackSlot &slot, const ir::BasicBlock *next) {
        if (next->address() && program_->isFunctionEntry(*next->address())) {
            if (slot || image_->platform().architecture()->isPreservedRegister(where)) return true;
            if (arguments && !nc::contains(*arguments, where)) arguments->push_back(where);
            return arguments != nullptr;
        }
        const auto key = std::make_pair(where, slot ? slot.offset : ConstantValue(-1));
        foreach (const auto *predecessor, nc::find(predecessors, next)) {
            if (visited.insert(std::make_pair(key, predecessor)).second) queue.push_back(Place{where, predecessor, nullptr, slot});
        }
        return true;
    };

    if (before) {
        queue.push_back(Place{location, basicBlock, before, StackSlot()});
    } else if (!addPredecessors(location, StackSlot(), basicBlock)) {
        return false;
    }
    while (!queue.empty()) {
        if (visited.size() > 1024) return false;
        const auto place = queue.back();
        queue.pop_back();

        const ir::Assignment *definition = nullptr;
        foreach (const auto *statement, place.basicBlock->statements()) {
            if (statement == place.statement) break;
            const auto *assignment = statement->asAssignment();
            const auto *access = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
            // For a stack slot, this is a change of its base.
            if (access && access->memoryLocation().overlaps(place.location)) definition = assignment;
            if (place.slot && assignment) {
                const auto slot = getStackSlot(assignment->left());
                if (slot && slot.base == place.slot.base &&
                    static_cast<SignedConstantValue>(slot.offset - place.slot.offset) < place.slot.size / CHAR_BIT &&
                    static_cast<SignedConstantValue>(place.slot.offset - slot.offset) < slot.size / CHAR_BIT) definition = assignment;
            }
        }
        if (!definition) {
            if (!addPredecessors(place.location, place.slot, place.basicBlock)) return false;
            continue;
        }
        if (place.slot) {
            const auto slot = getStackSlot(definition->left());
            if (!slot) continue; // The frame does not exist before this statement.
            if (slot.offset != place.slot.offset || slot.size != place.slot.size) return false;
        } else {
            const auto &written = definition->left()->asMemoryLocationAccess()->memoryLocation();
            if (written != place.location && !(lowPart && written.covers(place.location) &&
                                               written.addr() == place.location.addr())) return false;
            if (place.location == location && !nc::contains(direct, definition->left())) direct.push_back(definition->left());
        }

        // The value can be in a preserved register during a call.
        const auto *right = definition->right();
        if (const auto *unary = right->asUnaryOperator()) {
            // A preserved vector register can also contain an address.
            if (unary->operatorKind() == ir::UnaryOperator::BITS_TO_FLOAT ||
                (lowPart && unary->operatorKind() == ir::UnaryOperator::ZERO_EXTEND)) right = unary->operand();
        }
        const auto *source = right->asMemoryLocationAccess();
        const auto size = place.slot ? place.slot.size : place.location.size<SmallBitSize>();
        if (source && source->size() == size &&
            !image_->platform().architecture()->isGlobalMemory(source->memoryLocation())) {
            queue.push_back(Place{source->memoryLocation(), place.basicBlock, definition, StackSlot()});
        } else if (const auto slot = right->size() == size ? getStackSlot(right) : StackSlot()) {
            queue.push_back(Place{slot.base, place.basicBlock, definition, slot});
        } else if (!nc::contains(results, definition->left())) {
            results.push_back(definition->left());
        }
        if (direct.size() + results.size() > 64) return false;
    }
    return (!results.empty() && !direct.empty()) || (arguments && !arguments->empty());
}

void IRGenerator::executeUntil(const ir::Statement *last, ir::dflow::Dataflow &dataflow) const {
    ir::dflow::DataflowAnalyzer analyzer(dataflow, image_->platform().architecture(), canceled_, log_, image_);
    ir::dflow::ReachingDefinitions definitions;
    foreach (const auto *statement, last->basicBlock()->statements()) {
        analyzer.execute(statement, definitions);
        if (statement == last) break;
        if (statement->asCall()) definitions.clear();
    }
}

void IRGenerator::executePath(const std::vector<ir::BasicBlock *> &path, const ir::dflow::ReachingDefinitions &knownDefinitions,
                              ir::dflow::DataflowAnalyzer &analyzer) const {
    const auto *architecture = image_->platform().architecture();
    auto isPreserved = [&](const ir::MemoryLocation &location) {
        const auto *reg = architecture->registers()->getRegister(location);
        return architecture->isPreservedRegister(location) ||
               (reg && QStringList({"sp", "r13"}).contains(reg->lowercaseName()));
    };
    auto definitions = knownDefinitions;
    foreach (const auto *basicBlock, path) {
        foreach (const auto *statement, basicBlock->statements()) {
            analyzer.execute(statement, definitions);
            const auto *assembly = statement->as<ir::InlineAssembly>();
            if (!statement->asCall() && (!assembly || assembly->preservesRegisters())) continue;
            definitions.filterOut([&](const ir::MemoryLocation &location, const ir::Term *) {
                return !isPreserved(location);
            });
            foreach (const auto &chunk, knownDefinitions.chunks()) {
                if (!isPreserved(chunk.location())) definitions.addDefinition(chunk.location(), chunk.definitions().front());
            }
        }
    }
}

namespace {

const ir::Term *peelZeroExtensions(const ir::Term *term, const ir::dflow::Dataflow &dataflow) {
    term = ir::dflow::getFirstCopy(term, dataflow);
    while (term->asUnaryOperator() && term->asUnaryOperator()->operatorKind() == ir::UnaryOperator::ZERO_EXTEND) {
        term = ir::dflow::getFirstCopy(term->asUnaryOperator()->operand(), dataflow);
    }
    return term;
}

/** Whether both terms are the same value of a variable in the stack frame, loaded twice. */
bool isSameVariable(const ir::Term *first, const ir::Term *second, const ir::dflow::Dataflow &dataflow) {
    first = peelZeroExtensions(first, dataflow);
    second = peelZeroExtensions(second, dataflow);
    if (!first->asDereference() || !second->asDereference()) return false;
    const auto &location = dataflow.getMemoryLocation(first);
    return location && location.domain() == ir::MemoryDomain::STACK && location == dataflow.getMemoryLocation(second) &&
           dataflow.getDefinitions(first) == dataflow.getDefinitions(second);
}

/** Returns the value whose lowest 8 or 16 bits are the given term. */
const ir::Term *peelLowBits(const ir::Term *term, const ir::dflow::Dataflow &dataflow) {
    const auto *low = peelZeroExtensions(term, dataflow);
    const auto *unary = low->asUnaryOperator();
    if (unary && unary->operatorKind() == ir::UnaryOperator::TRUNCATE && unary->size() >= 8) return unary->operand();
    const auto *binary = low->asBinaryOperator();
    if (binary && binary->operatorKind() == ir::BinaryOperator::AND) {
        const auto &mask = dataflow.getValue(binary->right())->abstractValue();
        if (mask.isConcrete() && (mask.asConcrete().value() == 0xff || mask.asConcrete().value() == 0xffff)) return binary->left();
    }
    return term;
}

} // anonymous namespace

boost::optional<ConstantValue> IRGenerator::getIndexMask(const ir::Term *index, const ir::dflow::Dataflow &dataflow) {
    // The value can seem to be constant; see computeJumpTargets().
    index = peelZeroExtensions(index, dataflow);
    const auto *binary = index->asBinaryOperator();
    if (binary && binary->operatorKind() == ir::BinaryOperator::AND) {
        const auto &mask = dataflow.getValue(binary->right())->abstractValue();
        if (mask.isConcrete()) return mask.asConcrete().value();
    }
    const auto &value = dataflow.getValue(index)->abstractValue();
    // No table has more entries.
    if (value.isComplete() && !value.isConcrete() && value.oneBits() < 65536) return value.oneBits();
    return boost::none;
}

boost::optional<ConstantValue> IRGenerator::findIndexMask(const ir::Term *index, const ir::BasicBlock *basicBlock,
                                                          const Predecessors &predecessors, const ir::dflow::Dataflow &dataflow) {
    index = peelZeroExtensions(index, dataflow);
    const auto *access = index->asMemoryLocationAccess();
    std::vector<const ir::Term *> direct, results;
    if (!access || !index->isRead() || !dataflow.getDefinitions(index).empty() ||
        !findDefinitions(access->memoryLocation(), basicBlock, predecessors, direct, results, true)) return boost::none;

    ConstantValue result = 0;
    foreach (const auto *definition, results) {
        ir::dflow::Dataflow local;
        executeUntil(definition->statement(), local);
        // Unlike the values on the path to a jump, a constant here does not
        // depend on where the basic block was entered.
        const auto &value = local.getValue(definition->source())->abstractValue();
        const auto mask = value.isConcrete() ? boost::optional<ConstantValue>(value.asConcrete().value())
                                             : getIndexMask(definition->source(), local);
        if (!mask) return boost::none;
        result = std::max(result, *mask);
    }
    return result;
}

bool IRGenerator::findJumpTableEntries(const std::vector<ir::BasicBlock *> &path, const Predecessors &predecessors,
                                       TableSize source, std::size_t &npaths, std::vector<ByteAddr> &entries) {
    if (++npaths > 32) return false;

    bool isPossible = true;
    auto result = getRelativeJumpTableEntries(path, predecessors, source, isPossible);
    // A conditional comparison sets the flags to a constant if its condition
    // is false, and the check fails. The shortest path is a part of all the
    // others: if it is not possible, the jump itself is in dead code.
    if (!isPossible && npaths > 1) return true;
    if (!result.empty()) {
        // A compiler can duplicate the bounds check, e.g. at the entry and at
        // the end of a loop. Then the largest index is allowed.
        if (result.size() > entries.size()) entries = std::move(result);
        return true;
    }

    const auto *first = path.front();
    const auto &incoming = nc::find(predecessors, first);
    if (incoming.empty() || incoming.size() > 16 || (first->address() && program_->isFunctionEntry(*first->address()))) return false;
    foreach (auto *predecessor, incoming) {
        if (nc::contains(path, predecessor)) return false;
        auto longPath = path;
        longPath.insert(longPath.begin(), predecessor);
        extendPath(longPath, predecessors);
        if (!findJumpTableEntries(longPath, predecessors, source, npaths, entries)) return false;
    }
    return true;
}

bool IRGenerator::haveSameValue(const ir::Term *first, const ir::Term *second, const ir::BasicBlock *basicBlock,
                                const Predecessors &predecessors, const ir::dflow::Dataflow &dataflow) {
    std::vector<const ir::Term *> results[2];
    std::vector<ir::MemoryLocation> arguments[2];
    for (int i = 0; i < 2; ++i) {
        const auto *term = peelZeroExtensions(i ? second : first, dataflow);
        const auto *access = term->asMemoryLocationAccess();
        if (!access || !access->isRead() || !dataflow.getDefinitions(term).empty() || access->size() < 32 ||
            image_->platform().architecture()->isGlobalMemory(access->memoryLocation())) return false;
        std::vector<const ir::Term *> direct;
        if (!findDefinitions(access->memoryLocation().resized(32), basicBlock, predecessors, direct, results[i], true,
                             nullptr, &arguments[i])) return false;
        std::sort(results[i].begin(), results[i].end());
        std::sort(arguments[i].begin(), arguments[i].end());
    }
    return results[0] == results[1] && arguments[0] == arguments[1];
}

const ir::Term *IRGenerator::findConstantDefinition(const ir::MemoryLocation &location, const ir::BasicBlock *basicBlock,
                                                    const Predecessors &predecessors, ir::dflow::Dataflow &dataflow) {
    std::vector<const ir::Term *> direct;
    const auto value = findConstant(location, basicBlock, predecessors, direct, 0);
    if (!value) return nullptr;
    dataflow.setMemoryLocation(direct.front(), location);
    dataflow.getValue(direct.front())->setAbstractValue(ir::dflow::AbstractValue(*value));
    if (const auto *unary = direct.front()->source()->asUnaryOperator()) {
        if (unary->operatorKind() == ir::UnaryOperator::BITS_TO_FLOAT) {
            dataflow.getValue(unary->operand())->setAbstractValue(ir::dflow::AbstractValue(*value));
        }
    }
    return direct.front();
}

boost::optional<SizedValue> IRGenerator::findConstant(const ir::MemoryLocation &location, const ir::BasicBlock *basicBlock,
                                                      const Predecessors &predecessors, std::vector<const ir::Term *> &direct,
                                                      int depth, const ir::Statement *before) {
    const int maxDepth = 3;
    std::vector<const ir::Term *> results;
    if (!findDefinitions(location, basicBlock, predecessors, direct, results, false, before)) return boost::none;

    // Compilers load the address again after a call in the loop.
    boost::optional<SizedValue> constant;
    foreach (const auto *result, results) {
        ir::dflow::Dataflow dataflow;
        executeUntil(result->statement(), dataflow);
        const auto &value = dataflow.getValue(result)->abstractValue();
        boost::optional<SizedValue> other;
        if (value.isConcrete()) {
            other = value.asConcrete();
        } else if (const auto *sum = depth < maxDepth ? result->source()->asBinaryOperator() : nullptr) {
            // The two instructions that compute an address can be in two basic blocks.
            const auto *base = ir::dflow::getFirstCopy(sum->left(), dataflow)->asMemoryLocationAccess();
            const auto &offset = dataflow.getValue(sum->right())->abstractValue();
            if (sum->operatorKind() == ir::BinaryOperator::ADD && offset.isConcrete() && base && base->isRead() &&
                dataflow.getDefinitions(base).empty()) {
                std::vector<const ir::Term *> definitions;
                if (const auto start = findConstant(base->memoryLocation(), result->statement()->basicBlock(),
                                                    predecessors, definitions, depth + 1)) {
                    other = SizedValue(sum->size(), start->value() + offset.asConcrete().value());
                }
            }
        }
        if (!other || (constant && constant->value() != other->value())) return boost::none;
        constant = other;
    }
    return constant;
}

bool IRGenerator::addStackBases(const std::vector<ir::BasicBlock *> &path, const ir::dflow::Dataflow &dataflow,
                                std::vector<std::unique_ptr<ir::Assignment>> &bases) const {
    std::vector<ir::MemoryLocation> locations;
    foreach (const auto *basicBlock, path) {
        foreach (const auto *statement, basicBlock->statements()) {
            const auto *assignment = statement->asAssignment();
            const auto *dereference = assignment ? assignment->left()->asDereference() : nullptr;
            if (!dereference) continue;
            const auto *base = dereference->address();
            const auto *sum = base->asBinaryOperator();
            if (sum && sum->operatorKind() == ir::BinaryOperator::ADD && sum->right()->asConstant()) base = sum->left();

            // The path can start with the allocation of the frame.
            for (int i = 0; i < 4; ++i) {
                base = ir::dflow::getFirstCopy(base, dataflow);
                sum = base->asBinaryOperator();
                if (!sum || !sum->right()->asConstant() || (sum->operatorKind() != ir::BinaryOperator::ADD &&
                                                            sum->operatorKind() != ir::BinaryOperator::SUB)) break;
                base = sum->left();
            }
            const auto *access = base->asMemoryLocationAccess();
            if (access && access->isRead() && dataflow.getDefinitions(access).empty() &&
                !nc::contains(locations, access->memoryLocation())) locations.push_back(access->memoryLocation());
        }
    }
    foreach (const auto &location, locations) {
        // Far enough from each other, because their distance is unknown.
        const auto size = location.size<SmallBitSize>();
        const ConstantValue offset = bases.size() << 24;
        bases.push_back(std::make_unique<ir::Assignment>(std::make_unique<ir::MemoryLocationAccess>(location),
            std::make_unique<ir::BinaryOperator>(ir::BinaryOperator::ADD,
                std::make_unique<ir::Intrinsic>(ir::Intrinsic::ZERO_STACK_OFFSET, size),
                std::make_unique<ir::Constant>(SizedValue(size, offset)), size)));
    }
    return !bases.empty();
}

std::vector<ByteAddr> IRGenerator::getRelativeJumpTableEntries(const std::vector<ir::BasicBlock *> &path,
                                                               const Predecessors &predecessors, TableSize source,
                                                               bool &isPossible) {
    std::vector<ByteAddr> result;
    isPossible = true;

    std::vector<std::unique_ptr<ir::Assignment>> bases;
    ir::dflow::Dataflow dataflow;
    ir::dflow::DataflowAnalyzer analyzer(dataflow, image_->platform().architecture(), canceled_, log_, image_);
    ir::dflow::ReachingDefinitions knownDefinitions;
    executePath(path, knownDefinitions, analyzer);

    for (std::size_t i = 1; i < path.size(); ++i) {
        const auto *jump = path[i - 1]->getJump();
        if (!jump || !jump->condition()) continue;
        const auto &condition = dataflow.getValue(jump->condition())->abstractValue();
        if (!condition.isConcrete()) continue;
        const auto &taken = condition.asConcrete().value() ? jump->thenTarget() : jump->elseTarget();
        if (taken.basicBlock() != path[i]) isPossible = false;
    }

    const auto *target = path.back()->getJump()->thenTarget().address();
    auto access = ir::misc::recognizeJumpTableAccess(target, dataflow);
    if (!access) {
        // The addresses can be known since before the path.
        std::vector<ir::MemoryLocation> unknown;
        foreach (const auto &termAndDefinitions, dataflow.term2definitions()) {
            const auto *read = termAndDefinitions.first->asMemoryLocationAccess();
            if (read && termAndDefinitions.second.empty() && read->size() == target->size() &&
                !nc::contains(unknown, read->memoryLocation())) unknown.push_back(read->memoryLocation());
        }
        foreach (const auto &location, unknown) {
            if (const auto *definition = findConstantDefinition(location, path.front(), predecessors, dataflow)) {
                knownDefinitions.addDefinition(location, definition);
            }
        }
        if (knownDefinitions.empty()) return result;
        executePath(path, knownDefinitions, analyzer);
        access = ir::misc::recognizeJumpTableAccess(target, dataflow);
    }
    if (!access || !access.relative) return result;

    auto getMaxValue = [&]() {
        boost::optional<ConstantValue> maxValue;
        for (std::size_t i = path.size() - 1; i > 0 && !maxValue; --i) {
            if (auto jump = path[i - 1]->getJump()) {
                auto check = ir::misc::recognizeBoundsCheck(jump, path[i], dataflow);
                auto isIndex = [&](const ir::Term *term) {
                    return ir::misc::isSameIndex(term, access.entry.index(), dataflow) ||
                           isSameVariable(term, access.entry.index(), dataflow) ||
                           haveSameValue(term, access.entry.index(), path.front(), predecessors, dataflow);
                };
                // If a compiler knows that the index fits into 16 bits, it can
                // check these bits and then use the whole register.
                if (!check) continue;
                if (isIndex(check.index()) || isIndex(peelLowBits(check.index(), dataflow))) {
                    maxValue = check.maxValue();
                    continue;
                }
                // ARM code checks the upper bits if the largest index is not
                // a valid immediate value, e.g. index >> 1 <= 144.
                const auto *shift = peelZeroExtensions(check.index(), dataflow)->asBinaryOperator();
                if (!shift || shift->operatorKind() != ir::BinaryOperator::SHR) continue;
                const auto &distance = dataflow.getValue(shift->right())->abstractValue();
                if (distance.isConcrete() && distance.asConcrete().value() < 8 && check.maxValue() < 65536 &&
                    isIndex(shift->left())) {
                    maxValue = ((check.maxValue() + 1) << distance.asConcrete().value()) - 1;
                }
            }
        }
        return maxValue;
    };
    auto maxValue = getMaxValue();
    if (!maxValue && addStackBases(path, dataflow, bases)) {
        // Without optimizations, the index is stored between the check and
        // the jump.
        foreach (const auto &assignment, bases) analyzer.execute(assignment.get(), knownDefinitions);
        executePath(path, knownDefinitions, analyzer);
        access = ir::misc::recognizeJumpTableAccess(target, dataflow);
        if (!access || !access.relative) return result;
        maxValue = getMaxValue();
    }
    const bool guess = !maxValue && source == TableSize::GUESS;
    if (!maxValue && source != TableSize::CHECK) {
        // The index can be a few bits of a value that need no check. A
        // compiler computes them before a loop if they do not change.
        auto mask = getIndexMask(access.entry.index(), dataflow);
        if (!mask) mask = findIndexMask(access.entry.index(), path.front(), predecessors, dataflow);
        if (guess) {
            maxValue = std::min<ConstantValue>(mask ? *mask : 1023, 1023);
        } else if (mask && *mask < 255) {
            // A whole byte can have a smaller table if the program never uses
            // the other values.
            maxValue = mask;
        }
    }
    if (!maxValue || *maxValue >= 65536) return result;

    image::Reader reader(image_);
    const auto byteOrder = image_->platform().architecture()->getByteOrder(ir::MemoryDomain::MEMORY);
    const ByteSize entrySize = access.entrySize / CHAR_BIT;
    if (guess) {
        // The table ends where the next object starts.
        const ByteAddr base = access.entry.base();
        const auto *section = image_->getSectionContainingAddress(base);
        const auto next = dataAddresses_.upper_bound(base);
        ByteAddr end = section ? section->endAddr() : base;
        if (next != dataAddresses_.end()) end = std::min(end, *next);
        if (end - base < entrySize) return result;
        maxValue = std::min<ConstantValue>(*maxValue, (end - base) / entrySize - 1);
    }
    // On 32-bit ARM, there are no unwind tables with the ends of functions,
    // but the table follows the jump. It ends at the first of its branches.
    const ByteAddr start = access.entry.base();
    const auto *jumpInstruction = path.back()->getJump()->instruction();
    const bool isInline = guess && image_->functionRanges().empty() && jumpInstruction &&
                          start >= jumpInstruction->endAddr() && start - jumpInstruction->endAddr() < 4;
    boost::optional<ByteAddr> firstBranch;
    for (ConstantValue i = 0; i <= *maxValue; ++i) {
        if (isInline && firstBranch && start + ByteSize(i * entrySize) >= *firstBranch) break;
        auto entry = reader.readInt<ConstantValue>(access.entry.base() + i * entrySize, entrySize, byteOrder);
        if (!entry && guess) break;
        if (!entry) return std::vector<ByteAddr>();
        const ConstantValue offset = access.isSigned ? signExtend(*entry, access.entrySize) : *entry;
        const ByteAddr address = SizedValue(target->size(), access.base + (offset << access.shift)).value();
        if (!isInstructionAddress(address) && (guess || !isCodeEnd(address))) {
            if (guess) break;
            return std::vector<ByteAddr>();
        }
        if (isInline && address >= start) {
            if (address < start + ByteSize((i + 1) * entrySize)) break;
            if (!firstBranch || address < *firstBranch) firstBranch = address;
        }
        result.push_back(address);
    }
    if (isInline) {
        // Only the padding can be between the table and the branch.
        const ByteAddr end = start + ByteSize(result.size() * entrySize);
        if (!firstBranch || *firstBranch < end || *firstBranch - end >= 4 ||
            std::set<ByteAddr>(result.begin(), result.end()).size() < 2) result.clear();
        return result;
    }
    if (guess) result.resize(getJumpTableSize(result, *maxValue + 1, path.back()->getJump(), predecessors));
    return result;
}

bool IRGenerator::isCodeEnd(ByteAddr address) const {
    for (int size : {2, 4}) {
        const auto &instruction = instructions_->get(address - size);
        if (instruction && instruction->endAddr() == address) return true;
    }
    return false;
}

bool IRGenerator::isFunctionEnd(ByteAddr address, const ir::Jump *jump) {
    if (!jump->instruction() || isFunctionPart(image_, address)) return false;
    // On 32-bit ARM, the constants of the function follow its code.
    if (!isInstructionAddress(address)) return true;
    const auto &ranges = image_->functionRanges();
    auto range = ranges.upper_bound(jump->instruction()->addr());
    if (range != ranges.begin() && (--range)->second == address) return true;
    // On 32-bit ARM, there are no unwind tables with the ends of functions.
    if (address <= jump->instruction()->addr()) return false;
    if (image_->platform().architecture()->name().startsWith(QLatin1String("arm"))) {
        // Assemblers align the next function with NOP or MOV of a register to itself.
        image::Reader reader(image_);
        const auto byteOrder = image_->platform().architecture()->getByteOrder(ir::MemoryDomain::MEMORY);
        for (int i = 0; i < 8 && !program_->isFunctionEntry(address); ++i) {
            const auto size = instructions_->get(address)->size();
            const auto word = reader.readInt<uint32_t>(address, size, byteOrder);
            if (!word || !(size == 2 ? *word == 0xbf00 || *word == 0x46c0 : *word == 0xe320f000 || *word == 0xe1a00000)) return false;
            address += size;
            if (!isInstructionAddress(address)) return false;
        }
    }
    return program_->isFunctionEntry(address);
}

std::size_t IRGenerator::getJumpTableSize(const std::vector<ByteAddr> &entries, std::size_t maxSize, const ir::Jump *jump,
                                          const Predecessors &predecessors) {
    if (!jump->instruction()) return 0;
    const auto &ranges = image_->functionRanges();
    auto range = ranges.upper_bound(jump->instruction()->addr());
    if (range == ranges.begin()) return 0;
    --range;
    if (jump->instruction()->addr() >= range->second) return 0;

    // Normally, a branch starts after an instruction that ends the previous
    // one. An entry can also be the target of a fallthrough, if the table
    // goes on with branches that nothing else leads to.
    std::size_t result = 0;
    std::set<ByteAddr> branches;
    for (std::size_t i = 0; i < entries.size() && i < result + 8; ++i) {
        if (isFunctionEnd(entries[i], jump)) {
            if (i == result) result = i + 1;
            continue;
        }
        if (entries[i] < range->first || entries[i] >= range->second) break;
        const auto *basicBlock = program_->getBasicBlockStartingAt(entries[i]);
        if (!basicBlock) continue;
        const bool isNew = branches.insert(entries[i]).second && nc::find(predecessors, basicBlock).empty();
        if (i == result || isNew) result = i + 1;
    }
    if (branches.size() < 2) return 0;

    // A few more entries lead into the middle of basic blocks. If there is
    // nothing else before the next object, they are a part of the table.
    if (entries.size() == maxSize && maxSize < result + 8 &&
        std::all_of(entries.begin(), entries.end(), [&](ByteAddr entry) {
            return entry >= range->first && entry <= range->second;
        })) return maxSize;
    return result;
}

bool IRGenerator::joinsOtherCode(ByteAddr address, const Predecessors &predecessors) const {
    const auto *start = program_->getBasicBlockStartingAt(address);
    if (!start || !nc::find(predecessors, start).empty()) return false;

    boost::unordered_set<const ir::BasicBlock *> visited;
    std::vector<const ir::BasicBlock *> queue(1, start);
    visited.insert(start);
    std::vector<const ir::BasicBlock *> trace;
    while (!queue.empty() && trace.size() < 1024) {
        const auto *basicBlock = queue.back();
        queue.pop_back();
        trace.push_back(basicBlock);
        auto addSuccessor = [&](const ir::BasicBlock *successor) {
            if (successor && visited.insert(successor).second) queue.push_back(successor);
        };
        if (const auto *jump = basicBlock->getJump()) {
            addSuccessor(jump->thenTarget().basicBlock());
            addSuccessor(jump->elseTarget().basicBlock());
        } else if (!basicBlock->getTerminator() && basicBlock->successorAddress()) {
            addSuccessor(program_->getBasicBlockStartingAt(*basicBlock->successorAddress()));
        }
    }
    return std::any_of(trace.begin(), trace.end(), [&](const ir::BasicBlock *basicBlock) {
        if (basicBlock->address() && program_->isFunctionEntry(*basicBlock->address())) return false;
        const auto &incoming = nc::find(predecessors, basicBlock);
        return std::any_of(incoming.begin(), incoming.end(),
                           [&](const ir::BasicBlock *predecessor) { return !nc::contains(visited, predecessor); });
    });
}

void IRGenerator::findDeadCode() {
    const auto predecessors = getPredecessors();
    // Without unwinding tables, a function ends where the next known one starts.
    auto ranges = image_->functionRanges();
    std::vector<ByteAddr> entries;
    foreach (const auto *basicBlock, program_->basicBlocks()) {
        if (basicBlock->address() && program_->isFunctionEntry(*basicBlock->address())) entries.push_back(*basicBlock->address());
    }
    std::sort(entries.begin(), entries.end());
    for (std::size_t i = 0; i + 1 < entries.size(); ++i) {
        auto range = ranges.upper_bound(entries[i]);
        const auto end = range == ranges.end() ? entries[i + 1] : std::min(entries[i + 1], range->first);
        if (range == ranges.begin() || std::prev(range)->second <= entries[i]) ranges.insert(std::make_pair(entries[i], end));
    }

    auto getRange = [&](ByteAddr address) {
        auto range = ranges.upper_bound(address);
        if (range == ranges.begin()) return ranges.end();
        --range;
        return address < range->second ? range : ranges.end();
    };

    auto isReturn = [&](const ir::Jump *jump) {
        const auto *architecture = image_->platform().architecture();
        auto getName = [&](const ir::Term *term) {
            const auto *access = term->asMemoryLocationAccess();
            const auto *reg = access ? architecture->registers()->getRegister(access->memoryLocation()) : nullptr;
            return reg ? reg->lowercaseName() : QString();
        };
        const auto *address = jump->thenTarget().address();
        if (QStringList({"lr", "r14", "x30"}).contains(getName(address))) return true;
        if (!architecture->name().startsWith(QLatin1String("arm"))) return false;

        // On 32-bit ARM, a function can load the return address into PC.
        ir::dflow::Dataflow dataflow;
        executeUntil(jump, dataflow);
        address = ir::dflow::getFirstCopy(address, dataflow);
        const auto *mask = address->asBinaryOperator();
        if (mask && mask->operatorKind() == ir::BinaryOperator::AND) address = ir::dflow::getFirstCopy(mask->left(), dataflow);
        const auto *dereference = address->asDereference();
        if (!dereference) return false;
        const auto *base = ir::dflow::getFirstCopy(dereference->address(), dataflow);
        for (int i = 0; i < 4 && base->asBinaryOperator() && base->asBinaryOperator()->right()->asConstant(); ++i) {
            base = ir::dflow::getFirstCopy(base->asBinaryOperator()->left(), dataflow);
        }
        return QStringList({"sp", "r13", "r7", "r11"}).contains(getName(base));
    };

    std::set<ByteAddr> unknown; // Functions with unknown jumps.
    std::vector<ByteAddr> addresses;
    foreach (const auto *basicBlock, program_->basicBlocks()) {
        const auto *last = basicBlock->getTerminator();
        if (!last || !last->instruction()) continue;
        if (const auto *jump = basicBlock->getJump()) {
            const auto &target = jump->thenTarget();
            if (target.basicBlock() || target.table() || !target.address()) continue;
            const auto *intrinsic = target.address()->asIntrinsic();
            if (intrinsic && intrinsic->intrinsicKind() == ir::Intrinsic::RETURN_ADDRESS) continue; // After a tail call.
            if (isReturn(jump)) continue;
            const auto range = getRange(jump->instruction()->addr());
            if (range != ranges.end()) unknown.insert(range->first);
        } else if (last->kind() == ir::Statement::HALT) {
            addresses.push_back(last->instruction()->endAddr());
        }
    }
    foreach (auto address, addresses) {
        const auto range = getRange(address);
        if (range == ranges.end() || range->first >= address || nc::contains(unknown, range->first)) continue;
        // Without symbols, this can also be the start of the next function.
        if (nc::contains(image_->functionRanges(), range->first) || joinsOtherCode(address, predecessors)) {
            program_->addDeadCode(address);
        }
    }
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

namespace {

/** Whether a function never returns to its caller. */
bool isNoReturn(const image::Symbol *symbol) {
    static const char *const names[] = {
        "abort", "exit", "_exit", "_Exit", "quick_exit", "pthread_exit", "longjmp", "siglongjmp", "_longjmp",
        "__assert", "__assert2", "__assert_fail", "__assert_rtn", "__stack_chk_fail", "__fortify_fatal",
        "__fortify_chk_fail",
        "__android_log_assert", "__cxa_throw", "__cxa_rethrow", "__cxa_bad_cast", "__cxa_bad_typeid",
        "__cxa_throw_bad_array_new_length", "__cxa_pure_virtual", "__cxa_deleted_virtual", "__cxa_call_unexpected",
        "_ZSt9terminatev", "_ZSt10unexpectedv", "_Unwind_Resume", "__cxa_end_cleanup", "__clang_call_terminate",
        "__libc_fatal", "__aeabi_unwind_resume"
    };
    if (!symbol || symbol->type() != image::SymbolType::FUNCTION) return false;
    for (const char *name : names) {
        if (symbol->name() == QLatin1String(name)) return true;
    }
    // Both C++ libraries throw their own exceptions in such functions.
    return symbol->name().startsWith(QLatin1String("_Z")) &&
           ((symbol->name().contains(QLatin1String("__throw_")) && !symbol->name().contains(QLatin1String("__throw_if"))) ||
            symbol->name().contains(QLatin1String("__libcpp_verbose_abort")));
}

} // anonymous namespace

void IRGenerator::computeThunks() {
    const auto *registers = image_->platform().architecture()->registers();

    foreach (auto basicBlock, program_->basicBlocks()) {
        const auto *jump = basicBlock->getJump();
        if (!basicBlock->address() || !jump || !jump->isUnconditional() || basicBlock->statements().size() < 2) continue;

        const auto *target = jump->thenTarget().basicBlock();
        const auto *address = jump->thenTarget().address();
        if (!target || !target->address() || !address || !address->asMemoryLocationAccess()) continue;

        // The ABI lets a linker change only these registers between a call
        // and the callee.
        const auto &location = address->asMemoryLocationAccess()->memoryLocation();
        const auto *reg = registers->getRegister(location);
        if (!reg || !QStringList({"ip", "r12", "x16", "x17"}).contains(reg->lowercaseName())) continue;

        const bool isThunk = std::all_of(basicBlock->statements().begin(), basicBlock->statements().end(),
            [&](const ir::Statement *statement) {
                if (statement == jump) return true;
                const auto *assignment = statement->asAssignment();
                const auto *left = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
                if (!left) return false;
                if (location.covers(left->memoryLocation())) return true;
                // ARM instructions read the program counter as a register.
                const auto *other = registers->getRegister(left->memoryLocation());
                return other && QStringList({"pc", "r15"}).contains(other->lowercaseName());
            });
        if (isThunk) thunks_[*basicBlock->address()] = *target->address();
    }
}

ByteAddr IRGenerator::skipThunks(ByteAddr address) {
    // A chain longer than this would be a loop.
    for (int i = 0; i < 4; ++i) {
        address = image_->skipStub(address);
        auto thunk = thunks_.find(address);
        if (thunk == thunks_.end()) break;
        program_->addThunk(address);
        address = thunk->second;
    }
    return image_->skipStub(address);
}

void IRGenerator::resolveCalls() {
    foreach (auto &pair, directCalls_) {
        auto call = pair.first;
        const auto address = pair.second = skipThunks(pair.second);
        program_->addCalledAddress(address);

        // Call the function itself instead of the import stub.
        if (auto constant = call->target()->asConstant()) {
            if (static_cast<ByteAddr>(constant->value().value()) != address) {
                call->setTarget(std::make_unique<ir::Constant>(SizedValue(constant->size(), address)));
            }
        }

        if (isNoReturn(image_->getSymbol(address))) endPath(call);
    }
}

void IRGenerator::endPath(ir::Call *call) {
    const auto *instruction = call->instruction();
    if (!instruction) return;

    // Move the following instructions to their own basic block.
    if (call->basicBlock()->address() && call->basicBlock()->successorAddress() &&
        *call->basicBlock()->successorAddress() > instruction->endAddr()) {
        program_->createBasicBlock(instruction->endAddr());
    }

    auto &statements = call->basicBlock()->statements();
    while (statements.back() != call) statements.pop_back();
    auto halt = std::make_unique<ir::Halt>();
    halt->setInstruction(instruction);
    call->basicBlock()->pushBack(std::move(halt));
}

bool IRGenerator::endsWithLastCall(const ir::BasicBlock *basicBlock) const {
    if (basicBlock->statements().empty() || !basicBlock->successorAddress()) return false;

    // On x86, a call of the next instruction obtains its address.
    const auto next = *basicBlock->successorAddress();
    const auto *last = basicBlock->statements().back()->instruction();
    const auto callee = instruction2callee_.find(last);
    return last && last->endAddr() == next && program_->isFunctionEntry(next) &&
           callee != instruction2callee_.end() && callee->second != next;
}

void IRGenerator::addExceptionHandlers() {
    if (image_->exceptionHandlers().empty()) return;

    // Registers where the unwinder passes the exception to a handler.
    const auto *architecture = image_->platform().architecture();
    if (architecture->name() != QLatin1String("aarch64")) return;
    auto getRegister = [&](const char *name) {
        const auto &registers = architecture->registers()->registers();
        const auto i = std::find_if(registers.begin(), registers.end(),
            [&](const arch::Register *reg) { return reg->lowercaseName() == QLatin1String(name); });
        assert(i != registers.end());
        return (*i)->memoryLocation();
    };
    const std::pair<ir::MemoryLocation, int> parameters[] = {
        std::make_pair(getRegister("x0"), static_cast<int>(ir::Intrinsic::EXCEPTION_OBJECT)),
        std::make_pair(getRegister("x1"), static_cast<int>(ir::Intrinsic::EXCEPTION_SELECTOR))
    };

    foreach (auto basicBlock, program_->basicBlocks()) {
        foreach (auto statement, basicBlock->statements()) {
            auto call = statement->as<ir::Call>();
            if (!call || !call->instruction()) continue;
            const auto *handler = image_->getExceptionHandler(call->instruction()->addr());
            if (handler && program_->getBasicBlockStartingAt(handler->address)) throwingCalls_.push_back(call);
        }
    }

    // Other code can jump to a handler too. Set its parameters separately.
    boost::unordered_map<ByteAddr, ir::BasicBlock *> address2handler;
    foreach (auto call, throwingCalls_) {
        const auto address = image_->getExceptionHandler(call->instruction()->addr())->address;
        auto &handler = address2handler[address];
        if (!handler) {
            handler = program_->createBasicBlock();
            foreach (const auto &parameter, parameters) {
                handler->pushBack(std::make_unique<ir::Assignment>(
                    std::make_unique<ir::MemoryLocationAccess>(parameter.first),
                    std::make_unique<ir::Intrinsic>(parameter.second, parameter.first.size<SmallBitSize>())));
            }
            handler->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(program_->getBasicBlockStartingAt(address))));
        }
        call->setHandler(handler);
    }
}

void IRGenerator::findEndlessCalls() {
    // Finds the register that gets the return address with the given call.
    auto getLinkRegister = [](const ir::BasicBlock::Statements &statements, const ir::Statement *call) {
        auto i = statements.get_iterator(call);
        for (++i; i != statements.end() && (*i)->instruction() == call->instruction(); ++i) {
            const auto *assignment = (*i)->asAssignment();
            const auto *access = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
            const auto *constant = assignment ? assignment->right()->asConstant() : nullptr;
            if (access && constant && static_cast<ByteAddr>(constant->value().value()) == call->instruction()->endAddr()) {
                return access->memoryLocation();
            }
        }
        return ir::MemoryLocation();
    };

    ir::MemoryLocation link;
    foreach (const auto &pair, directCalls_) {
        if (!pair.first->instruction()) continue;
        link = getLinkRegister(pair.first->basicBlock()->statements(), pair.first);
        if (link) break;
    }
    if (!link) return;

    Predecessors predecessors;
    std::vector<ir::BasicBlock *> queue;
    foreach (auto basicBlock, program_->basicBlocks()) {
        if (const auto *jump = basicBlock->getJump()) {
            auto addTarget = [&](const ir::JumpTarget &target) {
                if (target.basicBlock()) predecessors[target.basicBlock()].push_back(basicBlock);
                const auto *address = target.address() ? target.address()->asMemoryLocationAccess() : nullptr;
                if (address && !target.basicBlock() && address->memoryLocation() == link) queue.push_back(basicBlock);
            };
            addTarget(jump->thenTarget());
            addTarget(jump->elseTarget());
        } else if (!basicBlock->getTerminator() && basicBlock->successorAddress()) {
            if (auto *next = program_->getBasicBlockStartingAt(*basicBlock->successorAddress())) {
                predecessors[next].push_back(basicBlock);
            }
        }
    }

    // Follow the paths back from the returns to the last write.
    boost::unordered_set<const ir::BasicBlock *> visited(queue.begin(), queue.end());
    std::vector<ir::Call *> calls;
    while (!queue.empty()) {
        auto *basicBlock = queue.back();
        queue.pop_back();

        const ir::Statement *lastWrite = nullptr;
        ir::Call *lastCall = nullptr;
        foreach (auto *statement, basicBlock->statements()) {
            const auto *assembly = statement->as<ir::InlineAssembly>();
            const auto *assignment = statement->asAssignment();
            const auto *access = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
            if (assembly && !assembly->preservesRegisters()) {
                lastWrite = statement;
                lastCall = nullptr;
            } else if (auto *call = statement->as<ir::Call>()) {
                lastWrite = statement;
                lastCall = call;
            } else if (access && access->memoryLocation().overlaps(link) &&
                       !(lastCall && statement->instruction() == lastCall->instruction())) {
                lastWrite = statement;
                lastCall = nullptr;
            }
        }
        if (!lastWrite) {
            foreach (auto *predecessor, nc::find(predecessors, basicBlock)) {
                if (visited.insert(predecessor).second) queue.push_back(predecessor);
            }
        } else if (lastCall && lastCall->instruction() && getLinkRegister(basicBlock->statements(), lastCall) == link) {
            // A function in this program can restore the register for its
            // caller. Compilers share the end of functions in this way.
            const auto callee = instruction2callee_.find(lastCall->instruction());
            if (callee == instruction2callee_.end() || !instructions_->get(callee->second) || image_->isStub(callee->second)) {
                calls.push_back(lastCall);
            }
        }
    }
    foreach (auto *call, calls) endPath(call);
}

void IRGenerator::findLastCalls(std::map<ByteAddr, std::vector<ir::Call *>> &callee2calls) {
    const auto &ranges = image_->functionRanges();
    if (ranges.empty()) return;

    auto isLast = [&](const ir::Call *call) {
        if (!call->instruction()) return false;
        auto range = ranges.upper_bound(call->instruction()->addr());
        return range != ranges.begin() && (--range)->second == call->instruction()->endAddr();
    };
    // Code that can run after a call, but also without it.
    boost::unordered_set<ByteAddr> targets;
    foreach (const auto &pair, image_->exceptionHandlers()) targets.insert(pair.second.address);
    foreach (const auto *basicBlock, program_->basicBlocks()) {
        const auto *jump = basicBlock->getJump();
        if (!jump) continue;
        for (const auto *target : {&jump->thenTarget(), &jump->elseTarget()}) {
            if (target->basicBlock() && target->basicBlock()->address()) targets.insert(*target->basicBlock()->address());
            if (!target->table()) continue;
            foreach (const auto &entry, *target->table()) targets.insert(entry.address());
        }
    }

    for (auto i = callee2calls.begin(); i != callee2calls.end();) {
        // A program can also promise that a call does not return, although the
        // same function returns elsewhere.
        bool returns = false;
        std::vector<ir::Call *> last;
        foreach (auto *call, i->second) {
            // A tail call is a jump, which often is the last instruction.
            const auto *terminator = call->basicBlock()->getTerminator();
            if (terminator && terminator->instruction() == call->instruction()) continue;
            if (isLast(call)) last.push_back(call);
            else returns = returns || !call->instruction() || !nc::contains(targets, call->instruction()->endAddr());
        }
        returns = returns || last.size() < 2;
        foreach (auto *call, returns ? last : i->second) endPath(call);
        if (returns) ++i;
        else i = callee2calls.erase(i);
    }
}

void IRGenerator::propagateNoReturn() {
    std::map<ByteAddr, std::vector<ir::Call *>> callee2calls;
    foreach (const auto &pair, directCalls_) {
        callee2calls[pair.second].push_back(pair.first);
    }
    findLastCalls(callee2calls);

    typedef boost::unordered_set<const ir::BasicBlock *> Blocks;

    bool changed;
    do {
        changed = false;
        canceled_.poll();

        // Basic blocks from which a return or an end of all paths is reachable.
        boost::unordered_map<const ir::BasicBlock *, std::vector<const ir::BasicBlock *>> predecessors;
        Blocks returning, halting;
        std::vector<const ir::BasicBlock *> returns, halts;

        foreach (const auto *basicBlock, program_->basicBlocks()) {
            bool known = true;
            auto addTarget = [&](const ir::JumpTarget &target) {
                if (target.basicBlock()) {
                    predecessors[target.basicBlock()].push_back(basicBlock);
                } else if (target.table()) {
                    foreach (const auto &entry, *target.table()) {
                        if (entry.basicBlock()) predecessors[entry.basicBlock()].push_back(basicBlock);
                        else known = false;
                    }
                } else {
                    known = false;
                }
            };
            if (const auto *jump = basicBlock->getJump()) {
                addTarget(jump->thenTarget());
                if (jump->isConditional()) addTarget(jump->elseTarget());
            } else if (basicBlock->getTerminator() || endsWithLastCall(basicBlock)) {
                halts.push_back(basicBlock);
            } else {
                const auto *next = basicBlock->successorAddress() && basicBlock->successorAddress() != basicBlock->address()
                    ? program_->getBasicBlockStartingAt(*basicBlock->successorAddress()) : nullptr;
                if (next) predecessors[next].push_back(basicBlock);
                else known = false;
            }
            if (!known) returns.push_back(basicBlock);
        }
        foreach (const auto *call, throwingCalls_) {
            predecessors[call->handler()].push_back(call->basicBlock());
        }

        auto visitPredecessors = [&](std::vector<const ir::BasicBlock *> &queue, Blocks &visited) {
            visited.insert(queue.begin(), queue.end());
            while (!queue.empty()) {
                const auto *basicBlock = queue.back();
                queue.pop_back();
                foreach (const auto *predecessor, nc::find(predecessors, basicBlock)) {
                    if (visited.insert(predecessor).second) queue.push_back(predecessor);
                }
            }
        };
        visitPredecessors(returns, returning);
        visitPredecessors(halts, halting);

        for (auto i = callee2calls.begin(); i != callee2calls.end();) {
            const auto *entry = program_->getBasicBlockStartingAt(i->first);
            // An endless loop alone can be a result of an incomplete analysis.
            if (entry && !entry->statements().empty() && !nc::contains(returning, entry) && nc::contains(halting, entry)) {
                foreach (auto *call, i->second) endPath(call);
                i = callee2calls.erase(i);
                changed = true;
            } else {
                ++i;
            }
        }
    } while (changed);
}

void IRGenerator::computeReturnRegisters() {
    const auto *architecture = image_->platform().architecture();
    if (!architecture->name().startsWith(QLatin1String("arm"))) return;

    auto isRegister = [&](const ir::Term *term, const char *name) {
        const auto *access = term->asMemoryLocationAccess();
        const auto *reg = access ? architecture->registers()->getRegister(access->memoryLocation()) : nullptr;
        return reg && reg->lowercaseName() == QLatin1String(name);
    };
    foreach (const auto *basicBlock, program_->basicBlocks()) {
        foreach (const auto *statement, basicBlock->statements()) {
            const auto *assignment = statement->asAssignment();
            const auto *left = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
            if (!left || nc::contains(returnRegisters_, left->memoryLocation())) continue;

            const auto *source = assignment->right();
            if (const auto *dereference = source->asDereference()) {
                source = dereference->address();
                if (const auto *sum = source->asBinaryOperator()) source = sum->left();
                if (isRegister(source, "sp")) returnRegisters_.push_back(left->memoryLocation());
            } else if (isRegister(source, "lr")) {
                returnRegisters_.push_back(left->memoryLocation());
            }
        }
    }
}

bool IRGenerator::isIndirectTailCall(const ir::BasicBlock *basicBlock, const Predecessors &predecessors) {
    const auto *architecture = image_->platform().architecture();
    const bool a64 = architecture->name() == QLatin1String("aarch64");
    if (!a64 && !architecture->name().startsWith(QLatin1String("arm"))) return false;

    const auto *jump = basicBlock->getJump();
    const auto &target = jump->thenTarget();
    if (!jump->instruction() || !target.address() || target.basicBlock() || target.table() ||
        nc::contains(relativeJumps_, jump)) return false;

    auto getName = [&](const ir::Term *term) {
        const auto *access = term->asMemoryLocationAccess();
        const auto *reg = access ? architecture->registers()->getRegister(access->memoryLocation()) : nullptr;
        return reg ? reg->lowercaseName() : QString();
    };
    const QStringList linkRegisters({"lr", "r14", "x30"});

    // A function restores the return address together with the stack pointer
    // when it ends. In between, the register can have any other value.
    const auto &statements = basicBlock->statements();
    const ir::Statement *restored = nullptr;
    bool isReleased = false;
    foreach (const auto *statement, statements) {
        const auto *assignment = statement->asAssignment();
        if (statement->asCall()) restored = nullptr;
        if (!assignment) continue;
        const auto name = getName(assignment->left());
        if (linkRegisters.contains(name)) {
            const auto *dereference = assignment->right()->asDereference();
            const auto *address = dereference ? dereference->address() : nullptr;
            if (address && address->asBinaryOperator()) address = address->asBinaryOperator()->left();
            restored = address && getName(address) == QLatin1String("sp") ? statement : nullptr;
            isReleased = false;
        } else if (name == QLatin1String("sp") && restored) {
            isReleased = true;
        }
    }
    if (restored && isReleased) {
        // POP {PC} returns, even if LR held another value before.
        const auto *dereference = target.address()->asDereference();
        const auto *address = dereference ? dereference->address() : target.address();
        if (address->asBinaryOperator()) address = address->asBinaryOperator()->left();
        const auto name = getName(address);
        if (!linkRegisters.contains(name) && name != QLatin1String("pc") && !(dereference && name == QLatin1String("sp"))) return true;
    }

    // Follow copies of the address back to the load of the pointer.
    auto position = statements.get_iterator(static_cast<const ir::Statement *>(jump));
    const auto *term = target.address();
    for (int depth = 0; depth < 8; ++depth) {
        if (const auto *access = term->asMemoryLocationAccess()) {
            // BR never returns by convention. BX can use any register.
            if (QStringList({"lr", "pc", "x30"}).contains(getName(term))) return false;
            const ir::Term *source = nullptr;
            while (position != statements.begin()) {
                const auto *assignment = (*--position)->asAssignment();
                const auto *left = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
                if (left && left->memoryLocation().overlaps(access->memoryLocation())) {
                    if (left->memoryLocation() != access->memoryLocation()) return false;
                    source = assignment->right();
                    break;
                }
            }
            if (!source) {
                std::vector<const ir::Term *> direct, results;
                std::vector<ir::MemoryLocation> arguments;
                if (!a64 && findDefinitions(access->memoryLocation(), basicBlock, predecessors, direct, results, false, nullptr, &arguments)) {
                    // Only a value from the link register or the stack can be the return address.
                    return std::none_of(arguments.begin(), arguments.end(), [&](const ir::MemoryLocation &location) {
                        const auto *reg = architecture->registers()->getRegister(location);
                        return reg && linkRegisters.contains(reg->lowercaseName());
                    }) && std::all_of(results.begin(), results.end(), [&](const ir::Term *result) {
                        const auto *dereference = result->source()->asDereference();
                        const auto *address = dereference ? dereference->address() : nullptr;
                        if (const auto *sum = address ? address->asBinaryOperator() : nullptr) {
                            // It can be a table of jump targets.
                            ir::dflow::Dataflow dataflow;
                            executeUntil(result->statement(), dataflow);
                            if (!dataflow.getValue(sum->right())->abstractValue().isConcrete() &&
                                dataflow.getValue(sum->left())->abstractValue().isConcrete()) return false;
                            address = sum->left();
                        }
                        return address && address->asMemoryLocationAccess() && !QStringList({"sp", "pc"}).contains(getName(address));
                    });
                }
                return std::none_of(returnRegisters_.begin(), returnRegisters_.end(),
                    [&](const ir::MemoryLocation &reg) { return reg.overlaps(access->memoryLocation()); });
            }
            term = source;
        } else if (const auto *dereference = term->asDereference()) {
            const auto *address = dereference->address();
            if (const auto *sum = address->asBinaryOperator()) {
                // A constant index in the table of virtual functions can be in a register.
                ir::dflow::Dataflow dataflow;
                executeUntil(jump, dataflow);
                if (sum->operatorKind() != ir::BinaryOperator::ADD) return false;
                if (!dataflow.getValue(sum->right())->abstractValue().isConcrete()) {
                    // The program does not load the address of a table of jump
                    // targets from memory, only that of a table of functions.
                    if (dataflow.getValue(sum->left())->abstractValue().isConcrete()) return false;
                    const auto *base = ir::dflow::getFirstCopy(sum->left(), dataflow)->asDereference();
                    const auto *start = base ? base->address() : nullptr;
                    if (start && start->asBinaryOperator()) start = start->asBinaryOperator()->left();
                    return start && !QStringList({"sp", "r11", "x29"}).contains(getName(start));
                }
                address = sum->left();
            }
            if (a64 && getName(address) == QLatin1String("sp")) {
                // The function released its stack frame after loading a
                // pointer that it kept there during a call.
                return std::any_of(position, statements.end(), [&](const ir::Statement *statement) {
                    const auto *assignment = statement->asAssignment();
                    return assignment && getName(assignment->left()) == QLatin1String("sp");
                });
            }
            return address->asMemoryLocationAccess() && !QStringList({"sp", "pc"}).contains(getName(address));
        } else if (const auto *binary = term->asBinaryOperator()) {
            const auto isZero = [](const ir::Term *operand) {
                return operand->asConstant() && operand->asConstant()->value().value() == 0;
            };
            if (binary->operatorKind() == ir::BinaryOperator::AND && binary->right()->asConstant()) {
                term = binary->left(); // Bit 0 selects the instruction set.
            } else if (binary->operatorKind() == ir::BinaryOperator::OR && isZero(binary->left())) {
                term = binary->right(); // A64 encodes MOV this way.
            } else if (binary->operatorKind() == ir::BinaryOperator::OR && isZero(binary->right())) {
                term = binary->left();
            } else {
                return false;
            }
        } else {
            return false;
        }
    }
    return false;
}

bool IRGenerator::isReachable(const ir::BasicBlock *from, const ir::BasicBlock *to) const {
    boost::unordered_set<const ir::BasicBlock *> visited;
    std::vector<const ir::BasicBlock *> queue(1, from);
    visited.insert(from);
    while (!queue.empty()) {
        const auto *basicBlock = queue.back();
        queue.pop_back();
        if (basicBlock == to) return true;

        bool known = true;
        auto addSuccessor = [&](const ir::BasicBlock *successor) {
            if (!successor) known = false;
            else if (visited.insert(successor).second) queue.push_back(successor);
        };
        auto addTarget = [&](const ir::JumpTarget &target) {
            if (target.table()) {
                foreach (const auto &entry, *target.table()) {
                    if (entry.basicBlock()) addSuccessor(entry.basicBlock());
                }
            } else if (target.basicBlock() || !target.address() || !target.address()->asMemoryLocationAccess()) {
                addSuccessor(target.basicBlock());
            }
        };
        if (const auto *jump = basicBlock->getJump()) {
            addTarget(jump->thenTarget());
            if (jump->isConditional()) addTarget(jump->elseTarget());
        } else if (!basicBlock->getTerminator() && basicBlock->successorAddress()) {
            addSuccessor(program_->getBasicBlockStartingAt(*basicBlock->successorAddress()));
        }
        // It can be a branch of a jump that is not resolved.
        if (!known) return true;
    }
    return false;
}

void IRGenerator::makeTailCalls() {
    computeReturnRegisters();
    const auto predecessors = getPredecessors();

    std::vector<ByteAddr> entries;
    foreach (auto basicBlock, program_->basicBlocks()) {
        if (basicBlock->address() && program_->isFunctionEntry(*basicBlock->address())) {
            entries.push_back(*basicBlock->address());
        }
    }
    std::sort(entries.begin(), entries.end());

    // Address of the function called by a jump to a basic block, if any.
    auto getCallee = [&](const ir::Jump *jump, const ir::BasicBlock *target) -> boost::optional<ByteAddr> {
        if (!target || !target->address() || !jump->instruction()) return boost::none;
        const auto address = *target->address();
        if (nc::contains(thunks_, address)) return skipThunks(address);
        if (image_->isStub(address)) {
            const auto *symbol = image_->getSymbol(image_->skipStub(address));
            return symbol && symbol->type() == image::SymbolType::FUNCTION
                ? boost::optional<ByteAddr>(image_->skipStub(address)) : boost::none;
        }
        if (!program_->isFunctionEntry(address) || isFunctionPart(image_, address)) return boost::none;

        // A jump to the beginning of the same function is a loop.
        const auto source = jump->instruction()->addr();
        auto next = std::upper_bound(entries.begin(), entries.end(), source);
        while (next != entries.begin() && isFunctionPart(image_, *std::prev(next))) --next;
        if (next == entries.begin() || (*std::prev(next) == address && isReachable(target, jump->basicBlock()))) return boost::none;
        return address;
    };

    auto addCall = [&](ir::BasicBlock *basicBlock, const ir::Jump *jump, ByteAddr address) {
        const auto size = image_->platform().architecture()->bitness();
        const auto *instruction = jump->instruction();
        auto append = [&](std::unique_ptr<ir::Statement> statement) {
            statement->setInstruction(instruction);
            basicBlock->pushBack(std::move(statement));
        };
        auto call = std::make_unique<ir::Call>(std::make_unique<ir::Constant>(SizedValue(size, address)));
        directCalls_.push_back(std::make_pair(call.get(), address));
        append(std::move(call));
        if (isNoReturn(image_->getSymbol(address))) {
            append(std::make_unique<ir::Halt>());
        } else {
            append(std::make_unique<ir::Jump>(ir::JumpTarget(
                std::make_unique<ir::Intrinsic>(ir::Intrinsic::RETURN_ADDRESS, size))));
        }
        program_->addCalledAddress(address);
    };

    std::vector<ir::BasicBlock *> basicBlocks(program_->basicBlocks().begin(), program_->basicBlocks().end());
    foreach (auto basicBlock, basicBlocks) {
        auto jump = basicBlock->getJump();
        if (!jump) continue;
        if (jump->isUnconditional()) {
            if (auto address = getCallee(jump, jump->thenTarget().basicBlock())) {
                auto removed = basicBlock->statements().pop_back();
                addCall(basicBlock, removed->asJump(), *address);
            } else if (isIndirectTailCall(basicBlock, predecessors)) {
                auto removed = basicBlock->statements().pop_back();
                const auto *address = removed->asJump()->thenTarget().address();
                std::unique_ptr<ir::Statement> statements[] = {
                    std::make_unique<ir::Call>(address->clone()),
                    std::make_unique<ir::Jump>(ir::JumpTarget(
                        std::make_unique<ir::Intrinsic>(ir::Intrinsic::RETURN_ADDRESS, address->size())))
                };
                for (auto &statement : statements) {
                    statement->setInstruction(removed->instruction());
                    basicBlock->pushBack(std::move(statement));
                }
            }
        } else {
            for (auto target : {&jump->thenTarget(), &jump->elseTarget()}) {
                if (auto address = getCallee(jump, target->basicBlock())) {
                    // The other target of a conditional jump is a part of
                    // this function, even if an entry directly follows it.
                    if (target == &jump->elseTarget() && jump->instruction() &&
                        *target->basicBlock()->address() == jump->instruction()->endAddr()) continue;
                    auto *tail = program_->createBasicBlock();
                    addCall(tail, jump, *address);
                    target->setBasicBlock(tail);
                }
            }
        }
        canceled_.poll();
    }
}

std::vector<const ir::BasicBlock *> IRGenerator::getCalledCode(const ir::BasicBlock *entry) const {
    const std::size_t maxBlocks = 32, maxStatements = 64;
    const auto *architecture = image_->platform().architecture();
    const std::vector<const ir::BasicBlock *> none;

    // The code must return to its caller, not to an address of its own.
    auto isReturn = [&](const ir::Jump *jump) {
        const auto *target = jump->thenTarget().address();
        if (!jump->isUnconditional() || !target || jump->thenTarget().basicBlock() || jump->thenTarget().table()) return false;
        const auto *intrinsic = target->asIntrinsic();
        const auto *access = target->asMemoryLocationAccess();
        const auto *reg = access ? architecture->registers()->getRegister(access->memoryLocation()) : nullptr;
        return (intrinsic && intrinsic->intrinsicKind() == ir::Intrinsic::RETURN_ADDRESS) ||
               (reg && QStringList({"lr", "x30"}).contains(reg->lowercaseName()));
    };

    bool returns = false;
    std::vector<const ir::BasicBlock *> result(1, entry);
    auto add = [&](const ir::BasicBlock *basicBlock) {
        if (basicBlock && !nc::contains(result, basicBlock)) result.push_back(basicBlock);
        return basicBlock != nullptr;
    };
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto *basicBlock = result[i];
        if (result.size() > maxBlocks || basicBlock->statements().size() > maxStatements) return none;

        const auto *jump = basicBlock->getJump();
        if (!jump) {
            if (basicBlock->getTerminator() || !basicBlock->successorAddress() ||
                !add(program_->getBasicBlockStartingAt(*basicBlock->successorAddress()))) return none;
        } else if (isReturn(jump)) {
            returns = true;
        } else if (jump->thenTarget().table() || !add(jump->thenTarget().basicBlock()) ||
                   (jump->isConditional() && (jump->elseTarget().table() || !add(jump->elseTarget().basicBlock())))) {
            return none;
        }
    }
    return returns ? result : none;
}

bool IRGenerator::isOutlinedCode(const ir::BasicBlock *basicBlock) const {
    const auto code = getCalledCode(basicBlock);
    if (code.empty()) return false;

    const auto *symbol = image_->getSymbol(*basicBlock->address());
    if (symbol && symbol->name().startsWith(QLatin1String("OUTLINED_FUNCTION_"))) return true;
    return usesCallerState(basicBlock, code.size() == 1);
}

bool IRGenerator::isUsedAfterCall(const ir::Call *call, std::vector<ir::MemoryLocation> registers) const {
    bool found = false;
    std::function<void(const ir::Term *)> visit = [&](const ir::Term *term) {
        if (const auto *access = term->asMemoryLocationAccess()) {
            found = found || std::any_of(registers.begin(), registers.end(),
                [&](const ir::MemoryLocation &reg) { return reg.overlaps(access->memoryLocation()); });
        }
        term->callOnChildren([&](const ir::Term *child) { visit(child); });
    };

    bool after = false;
    foreach (const auto *statement, call->basicBlock()->statements()) {
        if (!after || statement->instruction() == call->instruction()) {
            after = after || statement == call;
            continue;
        }
        if (const auto *assignment = statement->asAssignment()) {
            visit(assignment->right());
            if (const auto *access = assignment->left()->asMemoryLocationAccess()) {
                // A part of a register keeps the rest of the old value.
                registers.erase(std::remove_if(registers.begin(), registers.end(),
                    [&](const ir::MemoryLocation &reg) { return access->memoryLocation().overlaps(reg); }), registers.end());
            } else {
                assignment->left()->callOnChildren([&](const ir::Term *child) { visit(child); });
            }
        } else if (const auto *jump = statement->asJump()) {
            if (jump->condition()) visit(jump->condition());
        } else if (statement->asCall() || statement->kind() == ir::Statement::INLINE_ASSEMBLY) {
            break;
        }
        if (found || registers.empty()) break;
    }
    return found;
}

bool IRGenerator::usesCallerState(const ir::BasicBlock *basicBlock, bool returns) const {
    const auto *architecture = image_->platform().architecture();
    const auto &statements = basicBlock->statements();
    if (architecture->name() != QLatin1String("aarch64")) return false;
    auto getName = [&](const ir::Term *term) {
        const auto *access = term->asMemoryLocationAccess();
        const auto *reg = access ? architecture->registers()->getRegister(access->memoryLocation()) : nullptr;
        return reg ? reg->lowercaseName() : QString();
    };

    // No function gets a value in X9 to X15, and a function only saves the
    // values of X19 to X29 and D8 to D15 for its caller. The flags have no
    // meaning, and SP is the same at the end. X8 can be the address where a
    // function stores a large result, but not an integer.
    std::vector<ir::MemoryLocation> privateRegisters;
    ir::MemoryLocation stackPointer, resultAddress;
    foreach (const auto *reg, architecture->registers()->registers()) {
        const auto name = reg->lowercaseName();
        const int number = name.startsWith(QLatin1Char('x')) ? name.mid(1).toInt() : 0;
        const bool isFlag = reg->memoryLocation().size() == 1;
        const int vector = name.startsWith(QLatin1Char('d')) ? name.mid(1).toInt() : 0;
        if ((number >= 9 && number <= 15) || (number >= 19 && number <= 29) || (vector >= 8 && vector <= 15) || isFlag) {
            privateRegisters.push_back(reg->memoryLocation());
        } else if (number == 8) {
            resultAddress = reg->memoryLocation();
        } else if (name == QLatin1String("sp")) {
            stackPointer = reg->memoryLocation();
        }
    }

    bool foreign = false;
    std::vector<ir::MemoryLocation> written;
    std::function<void(const ir::Term *)> visit = [&](const ir::Term *term) {
        if (const auto *access = term->asMemoryLocationAccess()) {
            const auto overlaps = [&](const ir::MemoryLocation &reg) { return reg.overlaps(access->memoryLocation()); };
            const bool isInteger = resultAddress.overlaps(access->memoryLocation()) && access->size() < resultAddress.size();
            foreign = foreign || ((isInteger || std::any_of(privateRegisters.begin(), privateRegisters.end(), overlaps)) &&
                                  std::none_of(written.begin(), written.end(), overlaps));
        }
        term->callOnChildren([&](const ir::Term *child) { visit(child); });
    };

    SignedConstantValue stackOffset = 0;
    foreach (const auto *statement, statements) {
        // The effect of an unknown instruction could be the missing write.
        if (statement->kind() == ir::Statement::INLINE_ASSEMBLY) return false;
        const auto *assignment = statement->asAssignment();
        if (!assignment) continue;

        const auto *left = assignment->left()->asMemoryLocationAccess();
        if (left && left->memoryLocation().overlaps(stackPointer)) {
            const auto *sum = assignment->right()->asBinaryOperator();
            const auto *constant = sum ? sum->right()->asConstant() : nullptr;
            if (!constant || getName(sum->left()) != QLatin1String("sp")) return false;
            if (sum->operatorKind() == ir::BinaryOperator::ADD) stackOffset += constant->value().signedValue();
            else if (sum->operatorKind() == ir::BinaryOperator::SUB) stackOffset -= constant->value().signedValue();
            else return false;
            continue;
        }
        if (const auto *dereference = assignment->left()->asDereference()) {
            visit(dereference->address());
            const auto *source = assignment->right();
            if (const auto *unary = source->asUnaryOperator()) {
                if (unary->operatorKind() == ir::UnaryOperator::FLOAT_VALUE || unary->operatorKind() == ir::UnaryOperator::FLOAT_TO_BITS) source = unary->operand();
            }
            if (source->asMemoryLocationAccess()) continue; // Can be a save.
        }
        visit(assignment->right());
        if (left) written.push_back(left->memoryLocation());
    }
    return foreign || (returns && stackOffset != 0);
}

void IRGenerator::inlineOutlinedCode() {
    const int maxDepth = 3; // LLVM can outline parts of outlined code again.
    const auto name = image_->platform().architecture()->name();
    if (name != QLatin1String("aarch64") && !name.startsWith(QLatin1String("arm"))) return;

    // Decide before the first change. The code itself can contain such calls.
    enum Kind { FUNCTION, SMALL_FUNCTION, OUTLINED };
    std::map<ByteAddr, Kind> kinds;
    foreach (const auto &pair, directCalls_) {
        if (nc::contains(kinds, pair.second)) continue;
        const auto *body = program_->getBasicBlockStartingAt(pair.second);
        kinds[pair.second] = !body || getCalledCode(body).empty() ? FUNCTION : isOutlinedCode(body) ? OUTLINED : SMALL_FUNCTION;
    }

    // No function returns something in the flags or in X9 to X15.
    std::vector<ir::MemoryLocation> registers;
    if (name == QLatin1String("aarch64")) {
        foreach (const auto *reg, image_->platform().architecture()->registers()->registers()) {
            const auto registerName = reg->lowercaseName();
            const int number = registerName.startsWith(QLatin1Char('x')) ? registerName.mid(1).toInt() : 0;
            if ((number >= 9 && number <= 15) || reg->memoryLocation().size() == 1) registers.push_back(reg->memoryLocation());
        }
        foreach (const auto &pair, directCalls_) {
            auto &kind = kinds[pair.second];
            if (kind == SMALL_FUNCTION && isUsedAfterCall(pair.first, registers)) kind = OUTLINED;
        }
    }

    struct Block {
        const ir::BasicBlock *original;
        const ir::BasicBlock *successor; ///< The next one, if there is no jump.
        std::vector<std::unique_ptr<ir::Statement>> statements;
    };

    std::vector<std::pair<ir::Call *, ByteAddr>> remaining, queue;
    queue.swap(directCalls_);
    for (int depth = 0; !queue.empty(); ++depth) {
        std::vector<std::pair<ir::Call *, ByteAddr>> added;
        // Take the bodies as they are now, for the calls inside them.
        std::map<ByteAddr, std::vector<Block>> bodies;
        foreach (const auto &pair, queue) {
            if (depth == maxDepth || nc::find(kinds, pair.second) != OUTLINED || nc::contains(bodies, pair.second)) continue;
            const auto code = getCalledCode(program_->getBasicBlockStartingAt(pair.second));
            if (code.empty()) continue;
            auto &body = bodies[pair.second];
            foreach (const auto *basicBlock, code) {
                Block block;
                block.original = basicBlock;
                block.successor = !basicBlock->getTerminator() && basicBlock->successorAddress() ?
                    program_->getBasicBlockStartingAt(*basicBlock->successorAddress()) : nullptr;
                foreach (const auto *statement, basicBlock->statements()) {
                    block.statements.push_back(statement->clone());
                }
                body.push_back(std::move(block));
            }
        }
        foreach (const auto &pair, queue) {
            auto *call = pair.first;
            auto body = bodies.find(pair.second);
            if (body == bodies.end()) {
                remaining.push_back(pair);
                continue;
            }
            auto addCall = [&](ir::Statement *copy) {
                if (auto *nested = copy->as<ir::Call>()) {
                    if (const auto *constant = nested->target()->asConstant()) {
                        added.push_back(std::make_pair(nested, static_cast<ByteAddr>(constant->value().value())));
                    }
                }
            };
            auto *basicBlock = call->basicBlock();
            if (body->second.size() == 1) {
                foreach (const auto &statement, body->second.front().statements) {
                    // The addresses of the instructions in a basic block must increase.
                    if (!statement->isTerminator()) addCall(basicBlock->insertBefore(call, statement->clone(call->instruction())));
                }
                basicBlock->erase(call);
                continue;
            }

            // The code after the call gets a basic block of its own.
            auto *next = program_->createBasicBlock(call->instruction()->endAddr());
            std::vector<ir::Statement *> trailing;
            bool after = false;
            foreach (auto *statement, basicBlock->statements()) {
                if (after) trailing.push_back(statement);
                after = after || statement == call;
            }
            if (!trailing.empty()) {
                auto *rest = program_->createBasicBlock();
                foreach (auto *statement, trailing) rest->pushBack(basicBlock->erase(statement));
                if (!rest->getTerminator()) rest->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(next)));
                next = rest;
            }

            std::map<const ir::BasicBlock *, ir::BasicBlock *> copies;
            foreach (const auto &block, body->second) copies[block.original] = program_->createBasicBlock();
            foreach (const auto &block, body->second) {
                auto *copy = copies[block.original];
                foreach (const auto &statement, block.statements) {
                    const auto *jump = statement->asJump();
                    if (!jump) {
                        addCall(copy->pushBack(statement->clone(call->instruction())));
                    } else if (jump->isConditional()) {
                        copy->pushBack(std::make_unique<ir::Jump>(jump->condition()->clone(),
                            ir::JumpTarget(copies[jump->thenTarget().basicBlock()]), ir::JumpTarget(copies[jump->elseTarget().basicBlock()])));
                    } else {
                        const auto *target = jump->thenTarget().basicBlock();
                        copy->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(target ? copies[target] : next)));
                    }
                }
                if (block.successor) copy->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(copies[block.successor])));
            }
            basicBlock->erase(call);
            basicBlock->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(copies[body->second.front().original])));
        }
        queue = std::move(added);
        canceled_.poll();
    }
    directCalls_ = std::move(remaining);
}

void IRGenerator::addJumpToDirectSuccessor(ir::BasicBlock *basicBlock) {
    assert(basicBlock != nullptr);

    if (!basicBlock->getTerminator()) {
        if (basicBlock->successorAddress() && basicBlock->successorAddress() != basicBlock->address()) {
            if (auto directSuccessor = program_->getBasicBlockStartingAt(*basicBlock->successorAddress())) {
                // A call at the very end of a function does not return.
                if (endsWithLastCall(basicBlock)) {
                    basicBlock->pushBack(std::make_unique<ir::Halt>());
                    return;
                }
                basicBlock->pushBack(std::make_unique<ir::Jump>(ir::JumpTarget(directSuccessor)));
            }
        }
    }
}

} // namespace irgen
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

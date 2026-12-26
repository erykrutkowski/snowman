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

#include "DataflowAnalyzer.h"

#include <climits>

#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <nc/common/CancellationToken.h>
#include <nc/common/Foreach.h>
#include <nc/common/Unreachable.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/Instruction.h>
#include <nc/core/arch/Register.h>
#include <nc/core/arch/Registers.h>
#include <nc/core/image/Image.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/CFG.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>

#include "Dataflow.h"
#include "Utils.h"
#include "Value.h"

namespace nc {
namespace core {
namespace ir {
namespace dflow {

namespace {

template<class Map, class Pred>
void remove_if(Map &map, Pred pred) {
    auto i = map.begin();
    auto iend = map.end();

    while (i != iend) {
        if (pred(i->first)) {
            i = map.erase(i);
        } else {
            ++i;
        }
    }
}

} // anonymous namespace

void DataflowAnalyzer::analyze(const CFG &cfg) {
    dataflow().frameObjects().clear();

    // Each pass makes the objects larger. Normally, the second pass
    // confirms the result of the first one.
    for (int npasses = 0; npasses < 8; ++npasses) {
        buffers_.clear();
        interpret(cfg);
        if (!findFrameObjects()) break;

        // Values and definitions depend on the variables that are tracked.
        dataflow().term2value().clear();
        dataflow().term2location().clear();
        dataflow().term2definitions().clear();
        dataflow().escapes().clear();
    }
    if (dataflow().term2value().empty()) interpret(cfg);

    /*
     * Find local variables that are used directly as well.
     */
    dataflow().sharedVariables().clear();
    if (!dataflow().escapes().empty()) {
        std::set<ByteSize> offsets;
        foreach (const auto &termAndEscape, dataflow().escapes()) {
            offsets.insert(termAndEscape.second.offset);
        }
        foreach (const auto &termAndLocation, dataflow().term2location()) {
            const auto &location = termAndLocation.second;
            if (location && location.domain() == MemoryDomain::STACK && location.addr() % CHAR_BIT == 0 &&
                (termAndLocation.first->isRead() || termAndLocation.first->isWrite()) &&
                offsets.count(location.addr() / CHAR_BIT) && !dataflow().isInFrameObject(location)) {
                dataflow().sharedVariables().insert(location.addr() / CHAR_BIT);
            }
        }
    }
}

void DataflowAnalyzer::interpret(const CFG &cfg) {
    /*
     * Returns true if the given term does not cover given memory location.
     */
    auto notCovered = [this](const MemoryLocation &mloc, const Term *term) -> bool {
        return term->accessType() != Term::MAY_WRITE && !dataflow().getMemoryLocation(term).covers(mloc);
    };

    /* Mapping of a basic block to the definitions reaching its end. */
    boost::unordered_map<const BasicBlock *, ReachingDefinitions> outDefinitions;

    /*
     * Mapping of a basic block to the definitions reaching exception handlers
     * from its calls.
     */
    typedef std::vector<std::pair<const BasicBlock *, ReachingDefinitions>> HandlerDefinitions;
    boost::unordered_map<const BasicBlock *, HandlerDefinitions> outHandlerDefinitions;

    /* Mapping of an exception handler to the basic blocks with its calls. */
    boost::unordered_map<const BasicBlock *, std::vector<const BasicBlock *>> handler2callers;

    foreach (auto basicBlock, cfg.basicBlocks()) {
        foreach (auto statement, basicBlock->statements()) {
            const auto *call = statement->asCall();
            if (call && call->handler()) {
                auto &callers = handler2callers[call->handler()];
                if (callers.empty() || callers.back() != basicBlock) callers.push_back(basicBlock);
            }
        }
    }

    /* Values and definitions reach most blocks in one iteration in this order. */
    const auto basicBlocks = cfg.getReversePostorder();

    /* Mapping of a basic block to the registers that can contain the caller's values at its end. */
    boost::unordered_map<const BasicBlock *, std::uint64_t> outEntryValues;

    /*
     * Running abstract interpretation until reaching a fixpoint several times in a row.
     */
    int niterations = 0;
    int nfixpoints = 0;

    while (nfixpoints++ < 3) {
        valuesChanged_ = false;
        // Most values settle at once. A counter in a loop gets one more
        // unknown bit per iteration, unless it is widened.
        widening_ = niterations < 5 ? Widening::NONE : niterations < 20 ? Widening::PARTIAL : Widening::FULL;

        /*
         * Run abstract interpretation on all basic blocks.
         */
        foreach (auto basicBlock, basicBlocks) {
            ReachingDefinitions definitions;

            entryValues_ = basicBlock == entry_ && !entryLocations_.empty() ?
                bitMask<std::uint64_t>(entryLocations_.size()) : 0;

            /* Merge reaching definitions from predecessors. */
            foreach (const BasicBlock *predecessor, cfg.getPredecessors(basicBlock)) {
                definitions.merge(outDefinitions[predecessor]);
                if (!entryLocations_.empty()) entryValues_ |= outEntryValues[predecessor];
            }
            foreach (const BasicBlock *caller, nc::find(handler2callers, basicBlock)) {
                foreach (const auto &handlerAndDefinitions, outHandlerDefinitions[caller]) {
                    if (handlerAndDefinitions.first == basicBlock) definitions.merge(handlerAndDefinitions.second);
                }
            }

            /* Remove definitions that do not cover the memory location that they define. */
            definitions.filterOut(notCovered);

            /* Execute all the statements in the basic block. */
            HandlerDefinitions handlerDefinitions;
            const Call *throwingCall = nullptr;

            // Effects of a call follow it as separate statements.
            auto finishCall = [&]() {
                auto i = std::find_if(handlerDefinitions.begin(), handlerDefinitions.end(),
                    [&](const HandlerDefinitions::value_type &item) { return item.first == throwingCall->handler(); });
                if (i == handlerDefinitions.end()) {
                    handlerDefinitions.push_back(std::make_pair(throwingCall->handler(), definitions));
                } else {
                    i->second.merge(definitions);
                }
                throwingCall = nullptr;
            };

            foreach (auto statement, basicBlock->statements()) {
                if (throwingCall && statement->instruction() && statement->instruction() != throwingCall->instruction()) {
                    finishCall();
                }
                execute(statement, definitions);

                const auto *call = statement->asCall();
                if (call && call->handler()) {
                    if (throwingCall) finishCall();
                    throwingCall = call;
                }
            }
            if (throwingCall) finishCall();

            if (!handlerDefinitions.empty()) {
                auto &oldHandlerDefinitions = outHandlerDefinitions[basicBlock];
                if (oldHandlerDefinitions != handlerDefinitions) {
                    oldHandlerDefinitions = std::move(handlerDefinitions);
                    nfixpoints = 0;
                }
            }

            /* Something has changed? */
            ReachingDefinitions &oldDefinitions(outDefinitions[basicBlock]);
            if (oldDefinitions != definitions) {
                oldDefinitions = std::move(definitions);
                nfixpoints = 0;
            }
            if (!entryLocations_.empty()) {
                auto &oldEntryValues = outEntryValues[basicBlock];
                if (oldEntryValues != entryValues_) {
                    oldEntryValues = entryValues_;
                    nfixpoints = 0;
                }
            }
        }
        entryValues_ = 0;
        if (valuesChanged_) nfixpoints = 0;

        /*
         * Some terms might have changed their addresses. Filter again.
         */
        foreach (auto &termAndDefinitions, dataflow().term2definitions()) {
            termAndDefinitions.second.filterOut(notCovered);
        }

        /*
         * Do we loop infinitely?
         */
        if (++niterations >= 30) {
            log_.warning(tr("%1: Fixpoint was not reached after %2 iterations.").arg(Q_FUNC_INFO).arg(niterations));
            break;
        }

        canceled_.poll();
    }

    /*
     * Remove information about terms that disappeared.
     * Terms can disappear if e.g. a call is deinstrumented during the analysis.
     */
    auto disappeared = [](const Term *term){ return term->statement()->basicBlock() == nullptr; };

    std::vector<const Term *> disappearedTerms;
    foreach (auto &termAndDefinitions, dataflow().term2definitions()) {
        termAndDefinitions.second.filterOut([disappeared](const MemoryLocation &, const Term *term) { return disappeared(term); } );
    }

    remove_if(dataflow().term2value(), disappeared);
    remove_if(dataflow().term2location(), disappeared);
    remove_if(dataflow().term2definitions(), disappeared);
    remove_if(dataflow().escapes(), disappeared);
}

const arch::Register *DataflowAnalyzer::findArmStackPointer() const {
    const auto &name = architecture()->name();
    if (!name.startsWith(QLatin1String("arm")) && name != QLatin1String("aarch64")) return nullptr;

    const auto &registers = architecture()->registers()->registers();
    const auto stackPointer = std::find_if(registers.begin(), registers.end(),
        [](const arch::Register *reg) { return reg->lowercaseName() == QLatin1String("sp"); });
    assert(stackPointer != registers.end());
    return *stackPointer;
}

void DataflowAnalyzer::findBuffers(const Call *call, const ReachingDefinitions &definitions) {
    static const struct {
        const char *name;
        int pointers; ///< The number of pointers to buffers. These are the first arguments.
        int size;     ///< The index of the argument with the size.
        bool isFilled; ///< Whether the function writes the same value everywhere.
    } functions[] = {
        {"memset", 1, 2, true}, {"memcpy", 2, 2, false}, {"memmove", 2, 2, false}, {"memcmp", 2, 2, false}, {"bzero", 1, 1, true},
        {"__memset_chk", 1, 2, true}, {"__memcpy_chk", 2, 2, false}, {"__memmove_chk", 2, 2, false},
        {"__aeabi_memset", 1, 1, true}, {"__aeabi_memset4", 1, 1, true}, {"__aeabi_memset8", 1, 1, true},
        {"__aeabi_memclr", 1, 1, true}, {"__aeabi_memclr4", 1, 1, true}, {"__aeabi_memclr8", 1, 1, true},
        {"__aeabi_memcpy", 2, 2, false}, {"__aeabi_memcpy4", 2, 2, false}, {"__aeabi_memcpy8", 2, 2, false},
        {"__aeabi_memmove", 2, 2, false}, {"__aeabi_memmove4", 2, 2, false}, {"__aeabi_memmove8", 2, 2, false}
    };
    if (!armStackPointer_ || !image_) return;

    // Values are not final before the last iteration.
    buffers_.erase(call);

    const auto &target = dataflow().getValue(call->target())->abstractValue();
    const auto *symbol = target.isConcrete() ? image_->getSymbol(target.asConcrete().value()) : nullptr;
    if (!symbol) return;
    const auto function = std::find_if(std::begin(functions), std::end(functions),
        [&](decltype(functions[0]) &candidate) { return symbol->name() == QLatin1String(candidate.name); });
    if (function == std::end(functions)) return;

    auto getArgument = [&](int index) -> const Value * {
        const QString name = QLatin1String(architecture()->name() == QLatin1String("aarch64") ? "x" : "r") + QString::number(index);
        foreach (const auto *reg, architecture()->registers()->registers()) {
            if (reg->lowercaseName() != name) continue;
            const auto argument = definitions.projected(reg->memoryLocation());
            if (argument.chunks().size() != 1 || argument.chunks().front().location() != reg->memoryLocation() ||
                argument.chunks().front().definitions().size() != 1) return nullptr;
            return dataflow().getValue(argument.chunks().front().definitions().front());
        }
        return nullptr;
    };

    const auto *size = getArgument(function->size);
    if (!size || !size->abstractValue().isConcrete()) return;
    const auto nbytes = size->abstractValue().asConcrete().value();
    for (int i = 0; i < function->pointers; ++i) {
        const auto *pointer = getArgument(i);
        if (!pointer || !pointer->isStackOffset() || pointer->stackOffset() >= 0 || nbytes == 0 ||
            nbytes > static_cast<ConstantValue>(-pointer->stackOffset())) continue;
        buffers_[call].push_back(Buffer{static_cast<ByteSize>(pointer->stackOffset()), static_cast<ByteSize>(nbytes), function->isFilled});
    }
}

bool DataflowAnalyzer::findFrameObjects() {
    const auto *stackPointer = armStackPointer_;
    if (!stackPointer) return false;

    auto isStackPointer = [&](const Term *term) {
        const auto *access = term->asMemoryLocationAccess();
        // On 32-bit ARM, all general registers are parts of one domain.
        return access && access->memoryLocation().overlaps(stackPointer->memoryLocation());
    };

    /*
     * Offset of a local variable that the term points to. Arguments passed
     * on the stack have nonnegative offsets.
     */
    const auto &term2value = dataflow().term2value();
    auto getLocalOffset = [&](const Term *term) -> boost::optional<ByteSize> {
        const auto i = term2value.find(term->source() ? term->source() : term);
        if (i == term2value.end() || !i->second->isStackOffset() || i->second->stackOffset() >= 0) return boost::none;
        return static_cast<ByteSize>(i->second->stackOffset());
    };

    /*
     * Accessed locations in the stack frame and offsets of saved registers.
     */
    std::vector<MemoryLocation> locations;
    std::set<MemoryLocation> written;
    std::set<MemoryLocation> computed; // Written with something else than an argument or a preserved register.
    std::set<ByteSize> savedRegisters;
    std::set<ByteSize> preserved; // Ends of saved registers that belong to the caller.
    std::set<ByteSize> addressed; // Offsets of variables that have a pointer to them.
    std::set<ByteSize> stored; // Those with a pointer in memory that other functions and unknown pointers can access.
    foreach (const auto &termAndLocation, dataflow().term2location()) {
        const auto *term = termAndLocation.first;
        const auto &location = termAndLocation.second;
        if (term->isWrite() && term->source() && !isTracked(location) && term->size() == stackPointer->memoryLocation().size()) {
            if (const auto offset = getLocalOffset(term)) stored.insert(*offset);
        }
        if (!location || location.domain() != MemoryDomain::STACK || location.addr() >= 0 ||
            !(term->isRead() || term->isWrite())) continue;
        locations.push_back(location);

        const auto *source = term->isWrite() ? term->source() : nullptr;
        if (!source) continue;
        written.insert(location);
        if (const auto offset = getLocalOffset(term)) addressed.insert(*offset);
        bool isSaved = dataflow().getValue(source)->isReturnAddress();
        if (const auto *unary = source->asUnaryOperator()) source = unary->operand(); // FLOAT_VALUE of a vector register.
        if (source->asMemoryLocationAccess() && dataflow().getDefinitions(source).empty()) isSaved = true;
        if (!isSaved) computed.insert(location);
        if (isSaved) savedRegisters.insert(location.addr() / CHAR_BIT);
        if (isSaved && (dataflow().getValue(source)->isReturnAddress() || (source->asMemoryLocationAccess() &&
            architecture()->isPreservedRegister(source->asMemoryLocationAccess()->memoryLocation())))) {
            preserved.insert(location.endAddr() / CHAR_BIT);
        }
    }

    // Code optimized for size also pushes registers to allocate memory. These
    // values are not saved if the function writes something else there first.
    foreach (const auto &callAndBuffers, buffers_) {
        foreach (const auto &buffer, callAndBuffers.second) {
            if (!buffer.isFilled) continue;
            savedRegisters.erase(savedRegisters.lower_bound(buffer.begin), savedRegisters.lower_bound(buffer.begin + buffer.size));
            preserved.erase(preserved.upper_bound(buffer.begin), preserved.upper_bound(buffer.begin + buffer.size));
        }
    }

    /*
     * The size of an object is unknown. Like for pointers passed to calls,
     * assume that everything up to the saved registers can be a part of it.
     */
    auto getLimit = [&](ByteSize offset) -> ByteSize {
        auto i = savedRegisters.upper_bound(offset);
        return i == savedRegisters.end() ? 0 : *i;
    };

    std::vector<std::pair<ByteSize, ByteSize>> objects(dataflow().frameObjects().begin(), dataflow().frameObjects().end());
    auto addObject = [&](ByteSize begin, ByteSize end) {
        if (begin < end) objects.push_back(std::make_pair(begin, end));
    };

    /*
     * Finds the base and the index in the computed address of an array's element.
     */
    auto getBase = [&](const BinaryOperator *binary, const Term *&index) -> boost::optional<ByteSize> {
        const bool isOr = binary->operatorKind() == BinaryOperator::OR && architecture()->name() == QLatin1String("aarch64");
        if (binary->operatorKind() != BinaryOperator::ADD && binary->operatorKind() != BinaryOperator::SUB && !isOr) return boost::none;
        const auto address = term2value.find(binary);
        if (binary->size() != stackPointer->memoryLocation().size() || address == term2value.end() ||
            address->second->isStackOffset()) return boost::none;
        const auto left = getLocalOffset(binary->left());
        const auto right = getLocalOffset(binary->right());
        if (isOr) {
            // Addition of a small index to an address with 16-byte alignment.
            if (!left == !right) return boost::none;
            const auto operand = term2value.find(left ? binary->right() : binary->left());
            if (operand == term2value.end() || !operand->second->abstractValue().isComplete()) return boost::none;
            const auto bits = operand->second->abstractValue().oneBits();
            if (bits > 15 || (bits & static_cast<ConstantValue>(left ? *left : *right))) return boost::none;
            index = operand->first;
            return left ? left : right;
        }
        if (left && !right) {
            index = binary->right();
            return left;
        } else if (right && !left && binary->operatorKind() == BinaryOperator::ADD) {
            index = binary->left();
            return right;
        }
        return boost::none;
    };

    std::set<ByteSize> bases; // Offsets that the function itself uses as the start of an object.
    boost::unordered_set<const Term *> elementAddresses;
    foreach (const auto &termAndLocation, dataflow().term2location()) {
        const auto *dereference = termAndLocation.first->asDereference();
        const auto *binary = dereference && !termAndLocation.second ? dereference->address()->asBinaryOperator() : nullptr;
        const Term *index = nullptr;
        const auto base = binary ? getBase(binary, index) : boost::none;
        if (base) bases.insert(*base);
        if (!base || binary->operatorKind() == BinaryOperator::SUB) continue;

        // Often the index is known to be small, e.g. it is a masked value.
        const auto i = term2value.find(index);
        if (i == term2value.end() || !i->second->abstractValue().isComplete()) continue;
        const auto &value = i->second->abstractValue();
        const auto maximum = value.oneBits();
        if (maximum < 0x100000) {
            // The first elements belong to the array even if the index is
            // never that small: the address is relative to them.
            addObject(*base, std::min<ByteSize>(*base + maximum + dereference->size() / CHAR_BIT, getLimit(*base)));
            elementAddresses.insert(binary);
        }
    }

    ByteSize lowest = 0;
    foreach (const auto &location, locations) {
        if (location.addr() < lowest * CHAR_BIT) lowest = (location.addr() - (CHAR_BIT - 1)) / CHAR_BIT;
    }

    // Start of an object with a pointer that also moves down.
    auto getLowest = [&](ByteSize offset) -> ByteSize {
        const auto i = preserved.upper_bound(offset);
        return std::min(offset, i == preserved.begin() ? lowest : std::max(lowest, *std::prev(i)));
    };

    foreach (const auto &termAndValue, term2value) {
        const auto *binary = termAndValue.first->asBinaryOperator();
        if (!binary || nc::contains(elementAddresses, binary)) continue;
        const Term *index = nullptr;
        const auto base = getBase(binary, index);
        if (!base) continue;
        // Allocation of a variable-length array.
        const auto *assignment = binary->statement() ? binary->statement()->asAssignment() : nullptr;
        if (assignment && assignment->right() == binary && isStackPointer(assignment->left())) continue;
        bases.insert(*base);
        addObject(binary->operatorKind() == BinaryOperator::SUB ? getLowest(*base) : *base, getLimit(*base));
    }

    /*
     * Pointers that have different values on different paths, e.g. in a loop
     * over the elements of an array.
     */
    foreach (const auto &termAndDefinitions, dataflow().term2definitions()) {
        const auto *term = termAndDefinitions.first;
        const auto value = term2value.find(term);
        // The arguments of a call are not known yet.
        if (!term->statement() || term->statement()->asTouch() || isStackPointer(term) ||
            value == term2value.end() || !value->second->isNotStackOffset()) continue;

        foreach (const auto &chunk, termAndDefinitions.second.chunks()) {
            if (chunk.definitions().size() < 2 || chunk.location().addr() != dataflow().getMemoryLocation(term).addr()) continue;

            boost::optional<ByteSize> base;
            bool descending = false;
            foreach (const Term *definition, chunk.definitions()) {
                if (!definition->isWrite()) continue;
                if (const auto offset = getLocalOffset(definition)) base = base ? std::min(*base, *offset) : *offset;

                const auto *step = definition->source() ? definition->source()->asBinaryOperator() : nullptr;
                const auto i = step ? term2value.find(step->right()) : term2value.end();
                if (i != term2value.end() && i->second->abstractValue().isConcrete()) {
                    const bool negative = i->second->abstractValue().asConcrete().signedValue() < 0;
                    descending |= step->operatorKind() == (negative ? BinaryOperator::ADD : BinaryOperator::SUB);
                }
            }
            if (base) bases.insert(*base);
            if (base) addObject(descending ? getLowest(*base) : *base, getLimit(*base));
        }
    }

    /*
     * Variables that are larger than what the function itself accesses first.
     */
    foreach (const auto &callAndBuffers, buffers_) {
        foreach (const auto &buffer, callAndBuffers.second) {
            const auto begin = buffer.begin;
            const auto end = std::min(begin + buffer.size, getLimit(begin));
            const bool isScalar = std::any_of(locations.begin(), locations.end(), [&](const MemoryLocation &location) {
                return location.addr() == begin * CHAR_BIT && location.endAddr() >= end * CHAR_BIT;
            });
            if (!isScalar) addObject(begin, end);
        }
    }

    std::set<ByteSize> escaping;
    std::map<ByteSize, int> nescapes;
    foreach (const auto &termAndEscape, dataflow().escapes()) {
        escaping.insert(termAndEscape.second.offset);
        ++nescapes[termAndEscape.second.offset];
    }

    /*
     * A compiler writes the first elements of an array separately and clears
     * only the rest of it. Nothing else uses the address of the rest.
     */
    std::map<ByteSize, std::pair<ByteSize, int>> filled; // The size and the number of calls.
    foreach (const auto &callAndBuffers, buffers_) {
        foreach (const auto &buffer, callAndBuffers.second) {
            if (!buffer.isFilled) continue;
            auto &sizeAndCount = filled[buffer.begin];
            sizeAndCount.first = std::max(sizeAndCount.first, buffer.size);
            ++sizeAndCount.second;
        }
    }
    foreach (const auto &pair, filled) {
        const auto rest = pair.first;
        const auto start = escaping.lower_bound(rest);
        if (start == escaping.begin() || nc::contains(bases, rest) || nescapes[rest] > pair.second.second) continue;
        const auto begin = *std::prev(start);
        BitAddr position = begin * CHAR_BIT;
        foreach (const auto &location, written) {
            if (location.endAddr() <= position) continue;
            if (location.addr() > position) break;
            position = location.endAddr();
        }
        if (position >= rest * CHAR_BIT) addObject(begin, std::min(rest + pair.second.first, getLimit(rest)));
    }
    // The end of a buffer can be the place of a saved register.
    foreach (const auto offset, stored) {
        if (!nc::contains(savedRegisters, offset)) escaping.insert(offset);
    }
    addressed.insert(escaping.begin(), escaping.end());

    // Locations that the function only writes to.
    auto unread = written;
    foreach (const auto &termAndLocation, dataflow().term2location()) {
        const auto &location = termAndLocation.second;
        if (!termAndLocation.first->isRead() || !location || location.domain() != MemoryDomain::STACK) continue;
        for (auto i = unread.begin(); i != unread.end();) {
            i = i->overlaps(location) ? unread.erase(i) : std::next(i);
        }
    }

    /*
     * The function can load the address of its own variable from the memory.
     * The accesses through such pointers show how large the variable can be.
     */
    ByteSize accessedSize = 0;
    if (!stored.empty()) {
        foreach (const auto &termAndLocation, dataflow().term2location()) {
            const auto *dereference = termAndLocation.first->asDereference();
            if (!dereference || termAndLocation.second) continue;
            ByteSize offset = 0;
            const auto *sum = dereference->address()->asBinaryOperator();
            if (sum && sum->operatorKind() == BinaryOperator::ADD) {
                const auto i = term2value.find(sum->right());
                if (i == term2value.end() || !i->second->abstractValue().isConcrete()) continue;
                offset = i->second->abstractValue().asConcrete().signedValue();
            }
            accessedSize = std::max(accessedSize, offset + dereference->size() / CHAR_BIT);
        }
    }

    /*
     * Buffers that only other functions access. They end where something
     * else in the frame starts.
     */
    foreach (const auto begin, escaping) {
        auto end = getLimit(begin);
        const auto next = addressed.upper_bound(begin);
        if (next != addressed.end()) end = std::min(end, *next);

        BitAddr accessed = begin * CHAR_BIT;
        BitAddr nextLocation = end * CHAR_BIT;
        foreach (const auto &location, locations) {
            if (location.endAddr() <= begin * CHAR_BIT) continue;
            if (location.addr() <= begin * CHAR_BIT) accessed = std::max(accessed, location.endAddr());
            nextLocation = std::min(nextLocation, location.addr());
        }
        const bool isInitialized = accessed != begin * CHAR_BIT;
        if (!isInitialized) {
            addObject(begin, (nextLocation - (CHAR_BIT - 1)) / CHAR_BIT);
            // The compiler can also remove the initialization of the first
            // element, when the callee only writes to it.
            if (nextLocation - begin * CHAR_BIT > 64) continue;
            accessed = nextLocation;
        }

        // The function also initializes the object. A compiler removes a
        // store of a value that nobody reads, so the callee reads it. There
        // can be padding between two fields. The function can read some of
        // the fields itself. An unused argument is stored without
        // optimizations, too: it says nothing about the variables before it.
        const auto first = accessed;
        auto last = first;
        bool isRead = false;
        int count = 0;
        for (auto i = written.lower_bound(MemoryLocation(MemoryDomain::STACK, first, 1));
             i != written.end() && i->domain() == MemoryDomain::STACK && i->addr() < end * CHAR_BIT; ++i) {
            const auto &location = *i;
            if (location.addr() < accessed) continue;
            const auto size = std::min<BitSize>(location.size(), 64);
            if (location.addr() - accessed >= size || location.addr() % size) break;
            accessed = location.endAddr();
            if (!nc::contains(unread, location)) {
                isRead = true;
            } else if (!isRead || nc::contains(computed, location)) {
                last = accessed;
                ++count;
            }
        }
        // A single value after the buffer is more likely another variable.
        if (last != first && (isInitialized || count > 1)) addObject(begin, std::min<ByteSize>(end, last / CHAR_BIT));
        // The callees do not get the address itself, therefore nothing else
        // tells that they can change the variable.
        if (isInitialized && nc::contains(stored, begin)) {
            last = first;
            foreach (const auto &location, locations) {
                if (location.addr() >= first && location.endAddr() <= (begin + accessedSize) * CHAR_BIT) last = std::max(last, location.endAddr());
            }
            addObject(begin, std::min<ByteSize>(end, last / CHAR_BIT));
        }
    }
    if (objects.empty()) return false;

    /*
     * Join the objects that overlap or are accessed together.
     */
    foreach (const auto &location, locations) {
        const ByteSize begin = (location.addr() - (CHAR_BIT - 1)) / CHAR_BIT;
        const ByteSize end = (location.endAddr() - (CHAR_BIT - 1)) / CHAR_BIT;
        foreach (const auto &object, objects) {
            if (begin < object.second && object.first < end && (begin < object.first || object.second < end)) {
                addObject(begin, std::min<ByteSize>(end, 0));
                break;
            }
        }
    }
    std::sort(objects.begin(), objects.end());

    std::map<ByteSize, ByteSize> result;
    foreach (const auto &object, objects) {
        if (!result.empty() && object.first < result.rbegin()->second) {
            result.rbegin()->second = std::max(result.rbegin()->second, object.second);
        } else {
            result.insert(object);
        }
    }
    if (result == dataflow().frameObjects()) return false;
    dataflow().frameObjects() = std::move(result);
    return true;
}

void DataflowAnalyzer::execute(const Statement *statement, ReachingDefinitions &definitions) {
    switch (statement->kind()) {
        case Statement::INLINE_ASSEMBLY:
            /*
             * To be completely correct, one should clear reaching definitions.
             * However, not doing this usually leads to better code.
             */
            break;
        case Statement::ASSIGNMENT: {
            auto assignment = statement->asAssignment();
            computeValue(assignment->right(), definitions);
            handleWrite(assignment->left(), computeMemoryLocation(assignment->left(), definitions), definitions);
            break;
        }
        case Statement::JUMP: {
            auto jump = statement->asJump();

            if (jump->condition()) {
                computeValue(jump->condition(), definitions);
            }
            if (jump->thenTarget().address()) {
                computeValue(jump->thenTarget().address(), definitions);
            }
            if (jump->elseTarget().address()) {
                computeValue(jump->elseTarget().address(), definitions);
            }
            break;
        }
        case Statement::CALL: {
            auto call = statement->asCall();
            computeValue(call->target(), definitions);
            findBuffers(call, definitions);
            entryValues_ = 0;
            break;
        }
        case Statement::HALT: {
            break;
        }
        case Statement::TOUCH: {
            auto touch = statement->asTouch();
            switch (touch->accessType()) {
                case Term::READ:
                    computeValue(touch->term(), definitions);
                    break;
                case Term::WRITE:
                    handleWrite(touch->term(), computeMemoryLocation(touch->term(), definitions), definitions);
                    break;
                case Term::MAY_WRITE:
                    handleEscape(touch->term(), computeMemoryLocation(touch->term(), definitions), definitions);
                    break;
                case Term::KILL:
                    handleKill(computeMemoryLocation(touch->term(), definitions), definitions);
                    break;
                default:
                    unreachable();
            }
            break;
        }
        case Statement::CALLBACK: {
            statement->asCallback()->function()();
            break;
        }
        case Statement::REMEMBER_REACHING_DEFINITIONS: {
            dataflow_.getDefinitions(statement) = definitions;
            break;
        }
        default:
            log_.warning(tr("%1: Unknown statement kind: %2.").arg(Q_FUNC_INFO).arg(statement->kind()));
            break;
    }
}

Value *DataflowAnalyzer::computeValue(const Term *term, const ReachingDefinitions &definitions) {
    switch (term->kind()) {
        case Term::INT_CONST: {
            auto constant = term->asConstant();
            Value *value = dataflow().getValue(constant);
            value->setAbstractValue(constant->value());
            value->makeNotStackOffset();
            value->makeNotProduct();
            value->makeNotReturnAddress();
            return value;
        }
        case Term::INTRINSIC: {
            auto intrinsic = term->asIntrinsic();
            Value *value = dataflow().getValue(intrinsic);

            switch (intrinsic->intrinsicKind()) {
                case Intrinsic::ARM_THREAD_ID: /* FALLTHROUGH */
                case Intrinsic::EXCEPTION_OBJECT: /* FALLTHROUGH */
                case Intrinsic::EXCEPTION_SELECTOR: /* FALLTHROUGH */
                case Intrinsic::UNKNOWN: /* FALLTHROUGH */
                case Intrinsic::UNDEFINED: {
                    value->setAbstractValue(AbstractValue(term->size(), -1, -1));
                    value->makeNotStackOffset();
                    value->makeNotProduct();
                    value->makeNotReturnAddress();
                    break;
                }
                case Intrinsic::ARM_EXCLUSIVE_FAILED: {
                    // The status is always zero or one.
                    value->setAbstractValue(AbstractValue(term->size(), -1, 1));
                    value->makeNotStackOffset();
                    value->makeNotProduct();
                    value->makeNotReturnAddress();
                    break;
                }
                case Intrinsic::CLEARED_BITS: {
                    value->setAbstractValue(SizedValue(term->size(), 0));
                    value->makeNotStackOffset();
                    value->makeNotProduct();
                    value->makeNotReturnAddress();
                    break;
                }
                case Intrinsic::ZERO_STACK_OFFSET: {
                    value->setAbstractValue(AbstractValue(term->size(), -1, -1));
                    value->makeStackOffset(0);
                    value->makeNotProduct();
                    value->makeNotReturnAddress();
                    break;
                }
                case Intrinsic::RETURN_ADDRESS: {
                    value->setAbstractValue(AbstractValue(term->size(), -1, -1));
                    value->makeNotStackOffset();
                    value->makeNotProduct();
                    value->makeReturnAddress();
                    break;
                }
                default: {
                    log_.warning(tr("%1: Unknown kind of intrinsic: %2.").arg(Q_FUNC_INFO).arg(intrinsic->intrinsicKind()));
                    break;
                }
            }
            return value;
        }
        case Term::MEMORY_LOCATION_ACCESS: /* FALLTHROUGH */
        case Term::DEREFERENCE: {
            const auto &memoryLocation = computeMemoryLocation(term, definitions);
            const auto &reachingDefinitions = computeReachingDefinitions(term, memoryLocation, definitions);
            return computeValue(term, memoryLocation, reachingDefinitions);
        }
        case Term::UNARY_OPERATOR:
            return computeValue(term->asUnaryOperator(), definitions);
        case Term::BINARY_OPERATOR:
            return computeValue(term->asBinaryOperator(), definitions);
        case Term::HELPER: {
            const auto &operands = term->asHelper()->operands();
            foreach (const auto &operand, operands) {
                computeValue(operand.get(), definitions);
            }
            Value *value = dataflow().getValue(term);
            value->setAbstractValue(AbstractValue(term->size(), -1, -1));
            if (term->asHelper()->name() == "std::rotr") {
                const auto &rotated = dataflow().getValue(operands[0].get())->abstractValue();
                const auto &count = dataflow().getValue(operands[1].get())->abstractValue();
                if (count.isConcrete()) {
                    const auto right = count.asConcrete().value() % term->size();
                    value->setAbstractValue((rotated.asUnsigned() >> SizedValue(term->size(), right)) |
                                            (rotated << SizedValue(term->size(), (term->size() - right) % term->size())));
                }
            }
            value->makeNotStackOffset();
            value->makeNotProduct();
            value->makeNotReturnAddress();
            return value;
        }
        default: {
            log_.warning(tr("%1: Unknown term kind: %2.").arg(Q_FUNC_INFO).arg(term->kind()));
            return dataflow().getValue(term);
        }
    }
}

const MemoryLocation &DataflowAnalyzer::computeMemoryLocation(const Term *term, const ReachingDefinitions &definitions) {
    return dataflow().setMemoryLocation(term, [&]() -> MemoryLocation {
        switch (term->kind()) {
            case Term::MEMORY_LOCATION_ACCESS: {
                return term->asMemoryLocationAccess()->memoryLocation();
            }
            case Term::DEREFERENCE: {
                auto dereference = term->asDereference();
                auto addressValue = computeValue(dereference->address(), definitions);

                if (addressValue->abstractValue().isConcrete()) {
                    if (dereference->domain() == MemoryDomain::MEMORY) {
                        return MemoryLocation(
                            dereference->domain(),
                            addressValue->abstractValue().asConcrete().value() * CHAR_BIT,
                            dereference->size());
                    } else {
                        return MemoryLocation(
                            dereference->domain(),
                            addressValue->abstractValue().asConcrete().value(),
                            dereference->size());
                    }
                } else if (addressValue->isStackOffset()) {
                    return MemoryLocation(MemoryDomain::STACK, addressValue->stackOffset() * CHAR_BIT, dereference->size());
                } else {
                    return MemoryLocation();
                }
                break;
            }
            default: {
                log_.warning(tr("%1: Term kind %2 cannot have a memory location.").arg(Q_FUNC_INFO).arg(term->kind()));
                return MemoryLocation();
            }
        }
    }());
}

const ReachingDefinitions &DataflowAnalyzer::computeReachingDefinitions(const Term *term,
                                                                        const MemoryLocation &memoryLocation,
                                                                        const ReachingDefinitions &definitions) {
    auto &termDefinitions = dataflow().getDefinitions(term);

    if (isTracked(memoryLocation)) {
        definitions.project(memoryLocation, termDefinitions);
    } else {
        termDefinitions.clear();
    }

    return termDefinitions;
}

bool DataflowAnalyzer::isTracked(const MemoryLocation &memoryLocation) const {
    return memoryLocation && !architecture()->isGlobalMemory(memoryLocation) && !dataflow().isInFrameObject(memoryLocation);
}

Value *DataflowAnalyzer::computeValue(const Term *term, const MemoryLocation &memoryLocation,
                                      const ReachingDefinitions &definitions) {
    assert(term);
    assert(term->isRead());
    assert(memoryLocation || definitions.empty());

    auto value = dataflow().getValue(term);

    if (definitions.empty()) {
        if (armStackPointer_ && term->asDereference()) {
            // The next pointer in a list of local variables, for example. On
            // another path the pointer can have the address of a variable.
            value->makeNotStackOffset();
        }
        if (image_ && term->asDereference() && memoryLocation.domain() != MemoryDomain::STACK) {
            // Literal pools, the global offset table and other data that the
            // program cannot change. The address can differ on the next
            // iteration, therefore forget the previous result.
            boost::optional<ConstantValue> constant;
            if (memoryLocation && memoryLocation.domain() == MemoryDomain::MEMORY && memoryLocation.addr() % CHAR_BIT == 0 &&
                memoryLocation.size() % CHAR_BIT == 0 && memoryLocation.size() <= 64) {
                constant = image_->readConstant(memoryLocation.addr() / CHAR_BIT, memoryLocation.size() / CHAR_BIT);
            }
            if (constant) {
                value->setAbstractValue(AbstractValue(SizedValue(term->size(), *constant)));
                value->makeNotStackOffset();
                value->makeNotProduct();
                value->makeNotReturnAddress();
            } else {
                value->setAbstractValue(AbstractValue(term->size(), -1, -1));
            }
        }
        return value;
    }

    auto byteOrder = architecture()->getByteOrder(memoryLocation.domain());

    /*
     * Merge abstract values.
     */
    AbstractValue abstractValue(value->abstractValue().size(), 0, 0);

    foreach (const auto &chunk, definitions.chunks()) {
        assert(memoryLocation.covers(chunk.location()));

        /*
         * Mask of bits inside abstractValue which are covered by chunk's location.
         */
        auto mask = bitMask<ConstantValue>(chunk.location().size());
        if (byteOrder == ByteOrder::LittleEndian) {
            mask = bitShift(mask, chunk.location().addr() - memoryLocation.addr());
        } else {
            mask = bitShift(mask, memoryLocation.endAddr() - chunk.location().endAddr());
        }

        foreach (auto definition, chunk.definitions()) {
            if (definition->accessType() == Term::MAY_WRITE) {
                abstractValue = AbstractValue(abstractValue.size(), abstractValue.zeroBits() | mask, abstractValue.oneBits() | mask);
                continue;
            }
            auto definitionLocation = dataflow().getMemoryLocation(definition);
            assert(definitionLocation.covers(chunk.location()));

            auto definitionValue = dataflow().getValue(definition);
            auto definitionAbstractValue = definitionValue->abstractValue();

            /*
             * Shift definition's abstract value to match term's location.
             */
            if (byteOrder == ByteOrder::LittleEndian) {
                definitionAbstractValue.shift(definitionLocation.addr() - memoryLocation.addr());
            } else {
                definitionAbstractValue.shift(memoryLocation.endAddr() - definitionLocation.endAddr());
            }

            /* Project the value to the defined location. */
            definitionAbstractValue.project(mask);

            /* Update the new abstract value. */
            abstractValue = AbstractValue(abstractValue.size(),
                abstractValue.zeroBits() | definitionAbstractValue.zeroBits(),
                abstractValue.oneBits() | definitionAbstractValue.oneBits());
        }
    }

    // On another path, the register still contains an argument.
    bool isArgument = false;
    if (entryValues_) {
        for (std::size_t i = 0; i < entryLocations_.size(); ++i) {
            isArgument |= (entryValues_ >> i & 1) && entryLocations_[i].overlaps(memoryLocation);
        }
    }
    if (isArgument) {
        abstractValue = AbstractValue(abstractValue.size(), -1, -1);
        value->makeNotStackOffset();
        value->makeNotReturnAddress();
    }

    updateAbstractValue(value, abstractValue);

    /*
     * Merge stack offset and product flags.
     *
     * Heuristic: merge information only from terms that define lower bits of the term's value.
     */
    const std::vector<const Term *> *lowerBitsDefinitions = nullptr;

    if (byteOrder == ByteOrder::LittleEndian) {
        if (definitions.chunks().front().location().addr() == memoryLocation.addr()) {
            lowerBitsDefinitions = &definitions.chunks().front().definitions();
        }
    } else {
        if (definitions.chunks().back().location().endAddr() == memoryLocation.endAddr()) {
            lowerBitsDefinitions = &definitions.chunks().back().definitions();
        }
    }

    if (lowerBitsDefinitions) {
        // A pointer can refer to different local variables, unlike the stack
        // pointer itself.
        const auto *stackPointer = armStackPointer_;
        const bool isPointer = stackPointer && memoryLocation.domain() != stackPointer->memoryLocation().domain();
        boost::optional<SignedConstantValue> offset;

        foreach (auto definition, *lowerBitsDefinitions) {
            if (definition->accessType() == Term::MAY_WRITE) continue;
            auto definitionValue = dataflow().getValue(definition);

            if (definitionValue->isNotStackOffset()) {
                value->makeNotStackOffset();
            } else if (definitionValue->isStackOffset()) {
                if (isPointer && offset && *offset != definitionValue->stackOffset()) value->makeNotStackOffset();
                offset = definitionValue->stackOffset();
                value->makeStackOffset(definitionValue->stackOffset());
            }

            if (definitionValue->isNotProduct()) {
                value->makeNotProduct();
            } else if (definitionValue->isProduct()) {
                value->makeProduct();
            }
        }
    }

    /*
     * Merge return address flag.
     */
    if (definitions.chunks().front().location() == memoryLocation) {
        foreach (auto definition, definitions.chunks().front().definitions()) {
            if (definition->accessType() == Term::MAY_WRITE) continue;
            auto definitionValue = dataflow().getValue(definition);
            if (definitionValue->isNotReturnAddress()) {
                value->makeNotReturnAddress();
            } else if (definitionValue->isReturnAddress()) {
                value->makeReturnAddress();
            }
        }
    }

    return value;
}

void DataflowAnalyzer::updateAbstractValue(Value *value, const AbstractValue &newValue) {
    const auto &oldValue = value->abstractValue();
    auto zeroBits = newValue.zeroBits();
    auto oneBits = newValue.oneBits();

    if (widening_ != Widening::NONE) {
        zeroBits |= oldValue.zeroBits();
        oneBits |= oldValue.oneBits();

        if (auto added = (zeroBits ^ oldValue.zeroBits()) | (oneBits ^ oldValue.oneBits())) {
            // Forget the bits up to the end of a byte, half-word or word that
            // still changes. The extension of a narrow counter stays known.
            SmallBitSize begin = 0;
            while (!(added >> begin & 1)) ++begin;
            SmallBitSize end = CHAR_BIT;
            while (end < newValue.size() && (widening_ == Widening::FULL || bitTruncate(added, end) != added)) end *= 2;

            const auto unknown = bitMask<ConstantValue>(end) & ~bitMask<ConstantValue>(begin);
            zeroBits |= unknown;
            oneBits |= unknown;
        }
    }

    const AbstractValue result(newValue.size(), zeroBits, oneBits);
    if (result.zeroBits() != oldValue.zeroBits() || result.oneBits() != oldValue.oneBits()) {
        valuesChanged_ = true;
        value->setAbstractValue(result);
    }
}

Value *DataflowAnalyzer::computeValue(const UnaryOperator *unary, const ReachingDefinitions &definitions) {
    auto value = dataflow().getValue(unary);
    auto operandValue = computeValue(unary->operand(), definitions);

    value->setAbstractValue(apply(unary, operandValue->abstractValue()));

    switch (unary->operatorKind()) {
        case UnaryOperator::SIGN_EXTEND:
        case UnaryOperator::ZERO_EXTEND:
        case UnaryOperator::TRUNCATE:
            if (operandValue->isNotStackOffset()) {
                value->makeNotStackOffset();
            } else if (operandValue->isStackOffset()) {
                value->makeStackOffset(operandValue->stackOffset());
            }
            if (operandValue->isNotProduct()) {
                value->makeNotProduct();
            } else if (operandValue->isProduct()) {
                value->makeProduct();
            }
            break;
        case UnaryOperator::FLOAT_TO_BITS:
            computeTransferredValue(unary);
            value->makeNotProduct();
            break;
        default:
            value->makeNotStackOffset();
            value->makeNotProduct();
            break;
    }

    value->makeNotReturnAddress();

    return value;
}

void DataflowAnalyzer::computeTransferredValue(const UnaryOperator *unary) {
    auto value = dataflow().getValue(unary);
    const auto &definitions = dataflow().getDefinitions(unary->operand());
    if (definitions.chunks().size() != 1 ||
        definitions.chunks().front().location() != dataflow().getMemoryLocation(unary->operand())) {
        value->makeNotStackOffset();
        return;
    }

    AbstractValue abstractValue(unary->size(), 0, 0);
    boost::optional<SignedConstantValue> stackOffset;
    bool isStackOffset = true;
    foreach (const auto *definition, definitions.chunks().front().definitions()) {
        const auto *source = definition->isWrite() && definition->source() ? definition->source()->asUnaryOperator() : nullptr;
        if (!source || source->operatorKind() != UnaryOperator::BITS_TO_FLOAT || source->size() != unary->size()) {
            value->makeNotStackOffset();
            return;
        }
        const auto *bits = dataflow().getValue(source->operand());
        abstractValue = AbstractValue(unary->size(), abstractValue.zeroBits() | bits->abstractValue().zeroBits(),
                                      abstractValue.oneBits() | bits->abstractValue().oneBits());
        isStackOffset = isStackOffset && bits->isStackOffset() && (!stackOffset || *stackOffset == bits->stackOffset());
        if (isStackOffset) stackOffset = bits->stackOffset();
    }
    value->setAbstractValue(abstractValue);
    if (isStackOffset && stackOffset) value->makeStackOffset(*stackOffset);
    else value->makeNotStackOffset();
}

Value *DataflowAnalyzer::computeValue(const BinaryOperator *binary, const ReachingDefinitions &definitions) {
    auto value = dataflow().getValue(binary);
    auto leftValue = computeValue(binary->left(), definitions);
    auto rightValue = computeValue(binary->right(), definitions);

    value->setAbstractValue(apply(binary, leftValue->abstractValue(), rightValue->abstractValue()));

    /* Compute stack offset. */
    switch (binary->operatorKind()) {
        case BinaryOperator::ADD: {
            if (leftValue->isStackOffset()) {
                if (rightValue->abstractValue().isConcrete()) {
                    value->makeStackOffset(leftValue->stackOffset() + rightValue->abstractValue().asConcrete().signedValue());
                } else if (rightValue->abstractValue().isNondeterministic()) {
                    value->makeNotStackOffset();
                }
            }
            if (rightValue->isStackOffset()) {
                if (leftValue->abstractValue().isConcrete()) {
                    value->makeStackOffset(rightValue->stackOffset() + leftValue->abstractValue().asConcrete().signedValue());
                } else if (leftValue->abstractValue().isNondeterministic()) {
                    value->makeNotStackOffset();
                }
            }
            if (leftValue->isNotStackOffset() && rightValue->isNotStackOffset()) {
                value->makeNotStackOffset();
            }
            break;
        }
        case BinaryOperator::SUB: {
            if (leftValue->isStackOffset() && rightValue->abstractValue().isConcrete()) {
                value->makeStackOffset(leftValue->stackOffset() - rightValue->abstractValue().asConcrete().signedValue());
            } else if (leftValue->isNotStackOffset() || rightValue->abstractValue().isNondeterministic()) {
                value->makeNotStackOffset();
            }
            break;
        }
        case BinaryOperator::AND: {
            /* Sometimes used for getting aligned stack pointer values. */
            if (leftValue->isStackOffset() && rightValue->abstractValue().isConcrete()) {
                value->makeStackOffset(leftValue->stackOffset() & rightValue->abstractValue().asConcrete().value());
            } else if (rightValue->isStackOffset() && leftValue->abstractValue().isConcrete()) {
                value->makeStackOffset(rightValue->stackOffset() & leftValue->abstractValue().asConcrete().value());
            } else if ((leftValue->abstractValue().isNondeterministic() && leftValue->isNotStackOffset()) ||
                       (rightValue->abstractValue().isNondeterministic() && rightValue->isNotStackOffset())) {
                value->makeNotStackOffset();
            }
            break;
        }
        case BinaryOperator::OR: {
            /* Addition of an offset to an aligned address. The stack is always aligned on ARM64. */
            if (leftValue->isStackOffset() && rightValue->abstractValue().isConcrete() &&
                rightValue->abstractValue().asConcrete().value() < 16 &&
                !(leftValue->stackOffset() & rightValue->abstractValue().asConcrete().value()) &&
                architecture()->name() == QLatin1String("aarch64")) {
                value->makeStackOffset(leftValue->stackOffset() + rightValue->abstractValue().asConcrete().value());
            } else if (leftValue->isNotStackOffset() || rightValue->abstractValue().isNondeterministic()) {
                value->makeNotStackOffset();
            }
            break;
        }
        default: {
            value->makeNotStackOffset();
            break;
        }
    }

    /* Compute product flag. */
    switch (binary->operatorKind()) {
        case BinaryOperator::MUL:
        case BinaryOperator::MUL_LOW:
        case BinaryOperator::SHL:
            value->makeProduct();
            break;
        default:
            value->makeNotProduct();
            break;
    }

    value->makeNotReturnAddress();

    return value;
}

AbstractValue DataflowAnalyzer::apply(const UnaryOperator *unary, const AbstractValue &a) {
    switch (unary->operatorKind()) {
        case UnaryOperator::NOT:
            return ~a;
        case UnaryOperator::NEGATION:
            return -a;
        case UnaryOperator::BIT_REVERSE:
        case UnaryOperator::BYTE_SWAP: {
            // Reverse both possibility masks, retaining partially known bits.
            const int step = unary->operatorKind() == UnaryOperator::BYTE_SWAP ? 8 : 1;
            auto reverse = [&](ConstantValue bits) {
                ConstantValue result = 0;
                for (int i = 0; i < unary->size(); i += step) {
                    result = (result << step) | (bits & bitMask<ConstantValue>(step));
                    bits >>= step;
                }
                return result;
            };
            return AbstractValue(unary->size(), reverse(a.zeroBits()), reverse(a.oneBits()));
        }
        // Keep transfers live so even a standalone FMOV constant retains
        // its scalar type during signature recovery.
        case UnaryOperator::FLOAT_VALUE:
        case UnaryOperator::BITS_TO_FLOAT:
        case UnaryOperator::FLOAT_TO_BITS:
        case UnaryOperator::FLOAT_NEGATE:
        case UnaryOperator::FLOAT_ABS:
        case UnaryOperator::FLOAT_SQRT:
        case UnaryOperator::FLOAT_FLOOR:
        case UnaryOperator::FLOAT_CEIL:
        case UnaryOperator::FLOAT_TRUNC:
        case UnaryOperator::FLOAT_ROUND:
        case UnaryOperator::FLOAT_CONVERT:
        case UnaryOperator::FLOAT_FROM_SIGNED:
        case UnaryOperator::FLOAT_FROM_UNSIGNED:
        case UnaryOperator::FLOAT_TO_SIGNED:
        case UnaryOperator::FLOAT_TO_UNSIGNED:
        case UnaryOperator::FLOAT_IS_NAN:
            // Host rounding and NaN handling need not match the target.
            return AbstractValue(unary->size(), -1, -1);
        case UnaryOperator::COUNT_LEADING_ZEROS: {
            if (!a.isConcrete()) return AbstractValue(unary->size(), -1, -1);
            auto bits = a.asConcrete().value();
            auto count = unary->size();
            while (bits) {
                bits >>= 1;
                --count;
            }
            return SizedValue(unary->size(), count);
        }
        case UnaryOperator::SIGN_EXTEND:
            return dflow::AbstractValue(a).signExtend(unary->size());
        case UnaryOperator::ZERO_EXTEND:
            return dflow::AbstractValue(a).zeroExtend(unary->size());
        case UnaryOperator::TRUNCATE:
            return dflow::AbstractValue(a).resize(unary->size());
        default:
            log_.warning(tr("%1: Unknown unary operator kind: %2.").arg(Q_FUNC_INFO).arg(unary->operatorKind()));
            return dflow::AbstractValue();
    }
}

AbstractValue DataflowAnalyzer::apply(const BinaryOperator *binary, const AbstractValue &a, const AbstractValue &b) {
    switch (binary->operatorKind()) {
        case BinaryOperator::SIGNED_MUL_HIGH:
        case BinaryOperator::UNSIGNED_MUL_HIGH:
        case BinaryOperator::FLOAT_ADD:
        case BinaryOperator::FLOAT_SUB:
        case BinaryOperator::FLOAT_MUL:
        case BinaryOperator::FLOAT_DIV:
        case BinaryOperator::FLOAT_FMA:
        case BinaryOperator::FLOAT_EQUAL:
        case BinaryOperator::FLOAT_LESS:
        case BinaryOperator::FLOAT_LESS_OR_EQUAL:
        case BinaryOperator::FLOAT_UNORDERED:
            return AbstractValue(binary->size(), -1, -1);
        case BinaryOperator::AND:
            return a & b;
        case BinaryOperator::OR:
            return a | b;
        case BinaryOperator::XOR:
            return a ^ b;
        case BinaryOperator::SHL:
            return a << b;
        case BinaryOperator::SHR:
            return a.asUnsigned() >> b;
        case BinaryOperator::SAR:
            return a.asSigned() >> b;
        case BinaryOperator::ADD:
            return a + b;
        case BinaryOperator::SUB:
            return a - b;
        case BinaryOperator::MUL:
        case BinaryOperator::MUL_LOW:
            return a * b;
        case BinaryOperator::SIGNED_DIV:
            return a.asSigned() / b.asSigned();
        case BinaryOperator::SIGNED_REM:
            return a.asSigned() % b.asSigned();
        case BinaryOperator::UNSIGNED_DIV:
            return a.asUnsigned() / b.asUnsigned();
        case BinaryOperator::UNSIGNED_REM:
            return a.asUnsigned() % b.asUnsigned();
        case BinaryOperator::EQUAL:
            return a == b;
        case BinaryOperator::SIGNED_LESS:
            return a.asSigned() < b.asSigned();
        case BinaryOperator::SIGNED_LESS_OR_EQUAL:
            return a.asSigned() <= b.asSigned();
        case BinaryOperator::UNSIGNED_LESS:
            return a.asUnsigned() < b.asUnsigned();
        case BinaryOperator::UNSIGNED_LESS_OR_EQUAL:
            return a.asUnsigned() <= b.asUnsigned();
        default:
            log_.warning(tr("%1: Unknown binary operator kind: %2.").arg(Q_FUNC_INFO).arg(binary->operatorKind()));
            return dflow::AbstractValue();
    }
}

void DataflowAnalyzer::handleWrite(const Term *term, const MemoryLocation &memoryLocation, ReachingDefinitions &definitions) {
    definitions.filterOut(
        [term](const MemoryLocation &, const Term *definition) -> bool {
            return definition == term;
        }
    );

    if (isTracked(memoryLocation)) {
        definitions.addDefinition(memoryLocation, term);
    }
    if (entryValues_) {
        for (std::size_t i = 0; i < entryLocations_.size(); ++i) {
            if (entryLocations_[i].overlaps(memoryLocation)) entryValues_ &= ~(std::uint64_t(1) << i);
        }
    }
}

void DataflowAnalyzer::handleEscape(const Term *term, const MemoryLocation &memoryLocation, ReachingDefinitions &definitions) {
    dataflow().escapes().erase(term);
    if (!isTracked(memoryLocation)) return;

    const auto pointer = definitions.projected(memoryLocation);
    if (pointer.chunks().size() != 1 || pointer.chunks().front().location() != memoryLocation) return;

    boost::optional<ByteSize> offset;
    foreach (const Term *definition, pointer.chunks().front().definitions()) {
        if (definition->accessType() == Term::MAY_WRITE) continue;
        const auto *value = dataflow().getValue(definition);
        if (value->isStackOffset()) offset = value->stackOffset();
    }
    if (!offset || *offset >= 0) return;

    // The size of the variable is unknown. Like other decompilers, assume
    // that everything up to the saved registers can be a part of it.
    auto isSaved = [&](const ReachingDefinitions::Chunk &chunk) {
        return std::all_of(chunk.definitions().begin(), chunk.definitions().end(), [&](const Term *definition) {
            if (definition->accessType() == Term::MAY_WRITE) return true;
            if (dataflow().getValue(definition)->isReturnAddress()) return true;
            const auto *source = definition->source();
            if (source && source->asUnaryOperator()) source = source->asUnaryOperator()->operand(); // FLOAT_VALUE of a vector register.
            return source && source->asMemoryLocationAccess() && dataflow().getDefinitions(source).empty();
        });
    };
    const BitAddr begin = *offset * CHAR_BIT;
    BitAddr end = 0;
    foreach (const auto &chunk, definitions.chunks()) {
        if (chunk.location().domain() == MemoryDomain::STACK && chunk.location().addr() > begin &&
            chunk.location().addr() < end && isSaved(chunk)) end = chunk.location().addr();
    }

    auto &escape = dataflow().escapes()[term];
    escape.offset = *offset;
    definitions.addPossibleDefinition(term, [&](const ReachingDefinitions::Chunk &chunk) {
        if (chunk.location().domain() != MemoryDomain::STACK || chunk.location().addr() < begin ||
            chunk.location().addr() >= end) return false;
        foreach (const Term *definition, chunk.definitions()) {
            if (definition->isWrite()) escape.definitions.push_back(std::make_pair(chunk.location(), definition));
        }
        return true;
    });

    // A register pushed only in order to allocate the variable does not
    // initialize it.
    if (const auto *stackPointer = armStackPointer_) {
        auto isAllocation = [&](const MemoryLocation &location, const Term *definition) {
            return location.domain() == MemoryDomain::STACK && location.addr() == begin && definition->isWrite() &&
                   isRegisterSave(definition, stackPointer->memoryLocation(), dataflow());
        };
        definitions.filterOut(isAllocation);
        escape.definitions.erase(std::remove_if(escape.definitions.begin(), escape.definitions.end(),
            [&](const std::pair<MemoryLocation, const Term *> &pair) { return isAllocation(pair.first, pair.second); }),
            escape.definitions.end());
    }
}

void DataflowAnalyzer::handleKill(const MemoryLocation &memoryLocation, ReachingDefinitions &definitions) {
    if (isTracked(memoryLocation)) {
        definitions.killDefinitions(memoryLocation);
    }
}

} // namespace dflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

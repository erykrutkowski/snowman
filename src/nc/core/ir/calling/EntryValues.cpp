/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "EntryValues.h"

#include <algorithm>
#include <cassert>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>

#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/CFG.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/dflow/Dataflow.h>
#include <nc/core/ir/dflow/Utils.h>

#include "Convention.h"

namespace nc {
namespace core {
namespace ir {
namespace calling {

namespace {

/** A condition known to be true or false. */
struct Fact {
    const Term *condition;
    bool value;

    Fact(): condition(nullptr), value(false) {}
    Fact(const Term *condition, bool value): condition(condition), value(value) {}

    bool operator==(const Fact &that) const { return condition == that.condition && value == that.value; }
};

/**
 * What is known about a register. ARM code often uses two moves with
 * opposite predicates. The register is defined after both of them, though
 * no single move is always executed.
 */
struct State {
    enum Kind {
        UNREACHED, ///< No path has been seen yet.
        CLOBBERED, ///< Overwritten by a call on all paths.
        WRITTEN,   ///< Written on all paths, or overwritten by a call on some of them.
        GUARDED,   ///< Written if the fact holds.
        SURVIVING, ///< Like ENTRY, but after a call that happens to leave the register alone.
        ENTRY      ///< Can contain the value from the function entry.
    } kind;
    Fact fact;

    State(Kind kind = UNREACHED, Fact fact = Fact()): kind(kind), fact(fact) {}

    bool operator==(const State &that) const { return kind == that.kind && fact == that.fact; }
};

State merge(const State &a, const State &b) {
    if (a.kind == State::UNREACHED || a == b) return b;
    if (b.kind == State::UNREACHED) return a;
    auto isWritten = [](const State &state) { return state.kind == State::WRITTEN || state.kind == State::CLOBBERED; };
    if (isWritten(a) && isWritten(b)) return State::WRITTEN;
    if (isWritten(a) && b.kind == State::GUARDED) return b;
    if (isWritten(b) && a.kind == State::GUARDED) return a;
    if (a.kind != State::ENTRY && b.kind != State::ENTRY &&
        (a.kind == State::SURVIVING || b.kind == State::SURVIVING)) return State::SURVIVING;
    return State::ENTRY;
}

/** Strips negations and copies from a condition. */
Fact normalize(const Term *condition, bool value, const dflow::Dataflow &dataflow) {
    condition = dflow::getFirstCopy(condition, dataflow);
    for (int i = 0; i < 10; ++i) {
        auto unary = condition->asUnaryOperator();
        if (!unary || unary->operatorKind() != UnaryOperator::NOT || unary->size() != 1) break;
        condition = dflow::getFirstCopy(unary->operand(), dataflow);
        value = !value;
    }
    return Fact(condition, value);
}

} // anonymous namespace

EntryValues::EntryValues(const Function *function, const Convention &convention, const dflow::Dataflow &dataflow,
                         const std::function<bool(const Call *, const MemoryLocation &)> &preserves) {
    assert(function != nullptr);
    if (!function->entry()) return;

    std::vector<MemoryLocation> registers;
    foreach (const auto &group, convention.argumentGroups()) {
        registers.insert(registers.end(), group.begin(), group.end());
    }
    // The first group contains general-purpose registers, the second one
    // floating-point and vector registers.
    const std::size_t general = convention.argumentGroups().empty() ? 0 : convention.argumentGroups().front().size();
    auto indexOf = [&](const MemoryLocation &location) -> int {
        for (std::size_t i = 0; i < registers.size(); ++i) {
            // A write to the low part replaces the argument as well.
            if (location.domain() == registers[i].domain() && location.addr() == registers[i].addr()) return i;
        }
        return -1;
    };

    boost::unordered_map<const Statement *, std::vector<std::pair<int, Read>>> reads;
    foreach (const auto &termAndLocation, dataflow.term2location()) {
        const auto *term = termAndLocation.first;
        const auto &location = termAndLocation.second;
        if (!location || !term->isRead() || !term->statement()) continue;
        const int index = indexOf(location);
        if (index >= 0 && (registers[index].covers(location) || convention.isArgumentPair(location))) {
            reads[term->statement()].push_back(std::make_pair(index, Read(term, location)));
        }
    }
    foreach (auto &statementAndReads, reads) {
        std::sort(statementAndReads.second.begin(), statementAndReads.second.end(),
                  [](const std::pair<int, Read> &a, const std::pair<int, Read> &b) {
                      return TermLess()(a.second.first, b.second.first);
                  });
    }

    typedef std::vector<State> States;
    auto execute = [&](const Statement *statement, States &states) {
        if (auto call = statement->asCall()) {
            // Nothing survives in an argument register, unless the compiler
            // knew the callee. GCC makes use of this for local functions.
            for (std::size_t i = 0; i < registers.size(); ++i) {
                const bool intact = states[i].kind == State::ENTRY || states[i].kind == State::SURVIVING;
                states[i] = intact && preserves(call, registers[i]) ? State::SURVIVING : State::CLOBBERED;
            }
        } else if (statement->kind() == Statement::INLINE_ASSEMBLY) {
            // Most opaque instructions are vector operations with an
            // unknown destination.
            if (statement->as<InlineAssembly>()->role() == InlineAssembly::Role::Opaque) {
                std::fill(states.begin() + general, states.end(), State(State::WRITTEN));
            }
        } else if (auto assignment = statement->asAssignment()) {
            const auto &location = dataflow.getMemoryLocation(assignment->left());
            if (!location) return;
            // A hook writes unknown values to all registers that can hold a result.
            const auto *intrinsic = assignment->right()->asIntrinsic();
            const bool unknown = intrinsic && intrinsic->intrinsicKind() == Intrinsic::UNDEFINED;
            for (std::size_t i = 0; i < registers.size(); ++i) {
                if (unknown && states[i].kind == State::SURVIVING) continue;
                if (registers[i].overlaps(location)) states[i] = State::WRITTEN;
            }
        }
    };

    CFG cfg(function->basicBlocks());
    boost::unordered_map<const BasicBlock *, States> in, out;
    boost::unordered_map<const BasicBlock *, Fact> facts; // Fact that holds in the entire basic block.
    foreach (const auto *basicBlock, function->basicBlocks()) {
        in[basicBlock] = out[basicBlock] = States(registers.size());
    }

    // A fact on the edge between two basic blocks.
    auto edgeFact = [&](const BasicBlock *from, const BasicBlock *to) -> Fact {
        if (auto jump = from->getJump()) {
            if (jump->isConditional()) {
                const bool then = jump->thenTarget().basicBlock() == to;
                if (then == (jump->elseTarget().basicBlock() == to)) return Fact();
                return normalize(jump->condition(), then, dataflow);
            }
        }
        return nc::find(facts, from);
    };

    // States only move towards ENTRY for a fixed set of facts. The limit
    // covers facts that change while loops are being discovered.
    bool changed = true;
    for (int iteration = 0; changed && iteration < 50; ++iteration) {
        changed = false;
        foreach (const auto *basicBlock, function->basicBlocks()) {
            const auto &predecessors = cfg.getPredecessors(basicBlock);
            States states(registers.size(), basicBlock == function->entry() ? State::ENTRY : State::UNREACHED);
            const bool joins = predecessors.size() + (basicBlock == function->entry()) > 1;
            foreach (const auto *predecessor, predecessors) {
                const auto fact = edgeFact(predecessor, basicBlock);
                const auto &incoming = out[predecessor];
                for (std::size_t i = 0; i < registers.size(); ++i) {
                    State state = incoming[i];
                    if (state.kind == State::GUARDED && fact.condition == state.fact.condition) {
                        state = fact.value == state.fact.value ? State::WRITTEN : State::ENTRY;
                    }
                    if (joins && state.kind == State::ENTRY && fact.condition) {
                        state = State(State::GUARDED, Fact(fact.condition, !fact.value));
                    }
                    states[i] = merge(states[i], state);
                }
            }
            if (!joins && !predecessors.empty()) {
                facts[basicBlock] = edgeFact(predecessors.front(), basicBlock);
            }
            // A new execution of the defining block changes the condition.
            foreach (auto &state, states) {
                if (state.kind == State::GUARDED && state.fact.condition->statement() &&
                    state.fact.condition->statement()->basicBlock() == basicBlock) state = State::ENTRY;
            }
            if (states == in[basicBlock] && iteration) continue;
            in[basicBlock] = states;
            foreach (const auto *statement, basicBlock->statements()) execute(statement, states);
            if (states != out[basicBlock]) {
                out[basicBlock] = std::move(states);
                changed = true;
            }
        }
    }
    if (changed) {
        // Use the reads without any definition only.
        foreach (const auto &statementReads, reads) {
            foreach (const auto &read, statementReads.second) {
                if (dataflow.getDefinitions(read.second.first).empty()) reads_.push_back(read.second);
            }
        }
        return;
    }

    foreach (const auto *basicBlock, function->basicBlocks()) {
        auto states = in[basicBlock];
        foreach (const auto *statement, basicBlock->statements()) {
            foreach (const auto &read, nc::find(reads, statement)) {
                // A pair must contain an argument in both of its registers.
                bool intact = true;
                for (std::size_t i = read.first; i < registers.size() && registers[i].overlaps(read.second.second); ++i) {
                    intact = intact && (states[i].kind == State::ENTRY || states[i].kind == State::GUARDED ||
                                        states[i].kind == State::SURVIVING);
                }
                if (intact) reads_.push_back(read.second);
            }
            if (auto call = statement->asCall()) {
                for (std::size_t i = 0; i < registers.size(); ++i) {
                    if (states[i].kind == State::ENTRY) intact_[call].push_back(registers[i]);
                    // Only an instruction that reads a surviving register shows that it matters.
                    if (states[i].kind == State::CLOBBERED || states[i].kind == State::SURVIVING) {
                        clobbered_[call].push_back(registers[i]);
                    }
                }
            }
            execute(statement, states);
        }
    }
}

bool EntryValues::isAvailable(const Call *call, const MemoryLocation &location) const {
    foreach (const auto &reg, nc::find(clobbered_, call)) {
        if (reg.overlaps(location)) return false;
    }
    return true;
}

bool EntryValues::isIntact(const Call *call, const MemoryLocation &location) const {
    // Two adjacent registers can pass a single argument.
    BitSize size = 0;
    foreach (const auto &reg, nc::find(intact_, call)) {
        if (reg.covers(location)) return true;
        if (location.covers(reg)) size += reg.size();
    }
    return size == location.size();
}

}}}} // namespace nc::core::ir::calling

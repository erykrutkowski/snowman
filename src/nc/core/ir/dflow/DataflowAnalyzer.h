/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

/* * SmartDec decompiler - SmartDec is a native code to C/C++ decompiler
 * Copyright (C) 2015 Alexander Chernov, Katerina Troshina, Yegor Derevenets,
 * Alexander Fokin, Sergey Levin, Leonid Tsvetkov
 *
 * This file is part of SmartDec decompiler.
 *
 * SmartDec decompiler is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * SmartDec decompiler is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with SmartDec decompiler.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <nc/config.h>

#include <QCoreApplication>

#include <nc/common/CancellationToken.h>
#include <nc/common/LogToken.h>

#include <cassert>
#include <cstdint>
#include <utility>
#include <vector>

#include <boost/unordered_map.hpp>

#include <nc/core/ir/MemoryLocation.h>

namespace nc {

namespace core {

namespace arch {
    class Architecture;
    class Register;
}

namespace image {
    class Image;
}

namespace ir {

class BasicBlock;
class CFG;
class Call;
class Statement;
class Term;
class UnaryOperator;
class BinaryOperator;

namespace dflow {

class AbstractValue;
class Dataflow;
class ReachingDefinitions;
class Value;

/**
 * Implements a dataflow analysis based on abstract interpretation loop.
 */
class DataflowAnalyzer {
    Q_DECLARE_TR_FUNCTIONS(DataflowAnalyzer)

    Dataflow &dataflow_; ///< Dataflow information.
    const arch::Architecture *architecture_; ///< Valid pointer to architecture description.
    const CancellationToken &canceled_;
    const LogToken &log_;
    const image::Image *image_; ///< Image to read constant memory from. Can be nullptr.

    /** Basic block where the caller's values are available. Can be nullptr. */
    const BasicBlock *entry_;
    std::vector<MemoryLocation> entryLocations_; ///< Registers that can contain a value given by the caller.
    std::uint64_t entryValues_; ///< Bit mask of the registers that can still contain this value.

    /** How to change an abstract value that keeps getting new unknown bits. */
    enum class Widening {
        NONE,    ///< Add only the new bits.
        PARTIAL, ///< Forget the changing part.
        FULL     ///< Forget everything above the first new bit.
    };

    Widening widening_; ///< Current widening mode.
    const arch::Register *armStackPointer_; ///< Stack pointer if the architecture is ARM or AArch64. Can be nullptr.
    bool valuesChanged_; ///< Whether an abstract value changed in the current iteration.

    struct Buffer {
        ByteSize begin; ///< Offset in the stack frame.
        ByteSize size; ///< Number of bytes.
        bool isFilled; ///< Whether the function writes the same value everywhere.
    };

    /**
     * Local variables that calls of functions like memset() fill or copy.
     */
    boost::unordered_map<const Call *, std::vector<Buffer>> buffers_;

public:
    /**
     * Constructor.
     *
     * \param dataflow      An object where to store results of analyses.
     * \param architecture  Valid pointer to architecture description.
     * \param canceled      Cancellation token.
     * \param log           Log token.
     * \param image         Image to read constant memory from. Can be nullptr.
     */
    DataflowAnalyzer(Dataflow &dataflow, const arch::Architecture *architecture,
        const CancellationToken &canceled, const LogToken &log, const image::Image *image = nullptr):
        dataflow_(dataflow), architecture_(architecture), canceled_(canceled), log_(log), image_(image),
        entry_(nullptr), entryValues_(0), widening_(Widening::NONE), armStackPointer_(findArmStackPointer()),
        valuesChanged_(false)
    {
        assert(architecture != nullptr);
    }

    /**
     * An object where the results of analyses are stored.
     */
    Dataflow &dataflow() const { return dataflow_; }

    /**
     * \return Valid pointer to architecture description.
     */
    const arch::Architecture *architecture() const { return architecture_; }

    /**
     * Sets the registers that can contain arguments, as long as the signature
     * of the function is not known. Such a register does not have a constant
     * value, even if all the definitions found in the function are constant.
     *
     * \param entry     Valid pointer to the entry basic block of the function.
     * \param locations Memory locations of the registers.
     */
    void setEntryLocations(const BasicBlock *entry, std::vector<MemoryLocation> locations) {
        entry_ = entry;
        entryLocations_ = std::move(locations);
        if (entryLocations_.size() > 64) entryLocations_.resize(64);
    }

    /**
     * Performs joint reaching definitions and constant propagation/folding
     * analysis on the given control flow graph.
     *
     * \param[in] cfg Control flow graph to run dataflow analysis on.
     */
    void analyze(const CFG &cfg);

private:
    /**
     * Runs the abstract interpretation loop on the given control flow graph
     * until reaching a fixpoint.
     *
     * \param[in] cfg Control flow graph to run dataflow analysis on.
     */
    void interpret(const CFG &cfg);

    /**
     * Finds the parts of the stack frame that are accessed through an address
     * computed at run time, e.g. arrays indexed by a variable.
     *
     * \return True if new parts have been found. The dataflow must be recomputed then.
     */
    bool findFrameObjects();

    /**
     * If the call fills or copies a known number of bytes of a local variable,
     * remembers the size of the variable.
     *
     * \param call          Valid pointer to a call.
     * \param definitions   Definitions reaching the call.
     */
    void findBuffers(const Call *call, const ReachingDefinitions &definitions);

    /**
     * \return Pointer to the stack pointer register, if the architecture is a flavor
     *         of ARM, nullptr otherwise.
     */
    const arch::Register *findArmStackPointer() const;

public:

    /**
     * Executes a statement.
     *
     * \param statement     Valid pointer to a statement.
     * \param definitions   Reaching definitions.
     */
    void execute(const Statement *statement, ReachingDefinitions &definitions);

private:
    /**
     * Computes the value of the given term.
     *
     * \param term          Valid pointer to a term.
     * \param definitions   Reaching definitions.
     *
     * \return Valid pointer to the computed value, owned by dataflow().
     */
    Value *computeValue(const Term *term, const ReachingDefinitions &definitions);

    /**
     * Computes the memory location of the given term.
     *
     * \param term          Valid pointer to a term.
     * \param definitions   Reaching definitions.
     *
     * \return Reference to the computed memory location, owned by dataflow().
     */
    const MemoryLocation &computeMemoryLocation(const Term *term, const ReachingDefinitions &definitions);

    /**
     * Computes reaching definitions of the given term.
     *
     * \param term              Valid pointer to a term.
     * \param memoryLocation    Memory location of this term.
     * \param definitions       Reaching definitions.
     *
     * \return Reference to the computed reaching definitions, owned by dataflow().
     */
    const ReachingDefinitions &computeReachingDefinitions(const Term *term, const MemoryLocation &memoryLocation,
                                                          const ReachingDefinitions &definitions);

    /**
     * \param memoryLocation Memory location.
     *
     * \return True if reaching definitions for this memory location must be tracked,
     *         false otherwise.
     */
    bool isTracked(const MemoryLocation &memoryLocation) const;

    /**
     * Computes the value of a term by merging the values of its reaching definitions.
     *
     * \param term              Valid pointer to a read term.
     * \param memoryLocation    Memory location of this term.
     * \param definitions       Reaching definitions of this memory location.
     *
     * \return Valid pointer to the computed value, owned by dataflow().
     */
    Value *computeValue(const Term *term, const MemoryLocation &memoryLocation, const ReachingDefinitions &definitions);

    /**
     * Executes a unary operator.
     *
     * \param[in] unary     Valid pointer to a UnaryOperator instance.
     * \param definitions   Reaching definitions.
     */
    Value *computeValue(const UnaryOperator *unary, const ReachingDefinitions &definitions);

    /**
     * Computes the value of the bits of a floating-point register that a
     * program copied from an integer register. Compilers keep integers and
     * addresses in the preserved vector registers of ARM during calls.
     *
     * \param[in] unary Valid pointer to a FLOAT_TO_BITS operator with a computed operand.
     */
    void computeTransferredValue(const UnaryOperator *unary);

    /**
     * Executes a binary operator.
     *
     * \param[in] binary    Valid pointer to a BinaryOperator instance.
     * \param definitions   Reaching definitions.
     */
    Value *computeValue(const BinaryOperator *binary, const ReachingDefinitions &definitions);

    /**
     * Applies a unary operator to an abstract value.
     *
     * \param unary Valid pointer to the unary operand.
     * \param a Operand value.
     *
     * \return Resulting abstract value. Its size is equal to unary->size().
     */
    AbstractValue apply(const UnaryOperator *unary, const AbstractValue &a);

    /**
     * Applies a binary operator to abstract values.
     *
     * \param binary Valid pointer to the binary operand.
     * \param a Left operand's value.
     * \param b Right operand's value.
     *
     * \return Resulting abstract value. Its size is equal to unary->size().
     */
    AbstractValue apply(const BinaryOperator *binary, const AbstractValue &a, const AbstractValue &b);

    /**
     * Remembers in the reaching definitions that the given term
     * now defines the given memory location.
     *
     * \param term              Valid pointer to a term.
     * \param memoryLocation    Memory location.
     * \param definitions       Reaching definitions.
     */
    void handleWrite(const Term *term, const MemoryLocation &memoryLocation, ReachingDefinitions &definitions);

    /**
     * Handles a call that can change a local variable through a pointer.
     *
     * \param[in] term         Valid pointer to a term containing the pointer.
     * \param memoryLocation    Memory location of the term.
     * \param definitions       Reaching definitions.
     */
    void handleEscape(const Term *term, const MemoryLocation &memoryLocation, ReachingDefinitions &definitions);

    /**
     * Removes all definitions of the given memory location from the
     * reaching definitions.
     *
     * \param memoryLocation    Memory location.
     * \param definitions       Reaching definitions.
     */
    void handleKill(const MemoryLocation &memoryLocation, ReachingDefinitions &definitions);

    /**
     * Sets the abstract value of a term that reads a memory location.
     * Makes sure that the values converge in a loop.
     *
     * \param value    Valid pointer to the dataflow value of the term.
     * \param newValue Abstract value merged from the current definitions.
     */
    void updateAbstractValue(Value *value, const AbstractValue &newValue);
};

} // namespace dflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

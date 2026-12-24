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

#include <cassert>
#include <vector>

#include <boost/unordered_map.hpp>

#include <nc/common/CancellationToken.h>
#include <nc/common/LogToken.h>
#include <nc/common/Types.h>

#include <nc/core/ir/MemoryLocation.h>

namespace nc {
namespace core {

namespace image {
    class Image;
}

namespace ir {
    class Assignment;
    class BasicBlock;
    class Call;
    class Jump;
    class JumpTarget;
    class Program;
    class Term;

    namespace dflow {
        class Dataflow;
    }
}

namespace arch {
    class Disassembler;
    class Instruction;
    class Instructions;
}

namespace irgen {

/**
 * Class for translating assembler programs into intermediate representation.
 */
class IRGenerator {
    Q_DECLARE_TR_FUNCTIONS(IRGenerator)

    const image::Image *image_; ///< Executable image.
    const arch::Instructions *instructions_; ///< Instructions.
    ir::Program *program_; ///< Program.
    const CancellationToken &canceled_; ///< Cancellation token.
    const LogToken &log_; ///< Log token.
    std::unique_ptr<arch::Disassembler> disassembler_; ///< Disassembler.
    std::vector<ir::Jump *> relativeJumps_; ///< Jumps that seem to use a table of offsets.

    /** Mapping from a basic block to its known predecessors. */
    typedef boost::unordered_map<const ir::BasicBlock *, std::vector<ir::BasicBlock *>> Predecessors;
    std::vector<ir::MemoryLocation> returnRegisters_; ///< Registers that can contain a return address.
    std::vector<std::pair<ir::Call *, ByteAddr>> directCalls_; ///< Calls of known functions.

    /** Calls with an exception handler. */
    std::vector<ir::Call *> throwingCalls_;
    boost::unordered_map<ByteAddr, ByteAddr> thunks_; ///< Thunks of the linker and the functions that they jump to.
    boost::unordered_map<const arch::Instruction *, ByteAddr> instruction2callee_; ///< Functions called by instructions.

public:
    /**
     * Constructor.
     *
     * \param[in] image Valid pointer to the executable image.
     * \param[in] instructions Valid pointer to the set of instructions.
     * \param[out] program Valid pointer to the program.
     * \param[in] canceled Cancellation token.
     * \param[in] log Log token.
     */
    IRGenerator(const image::Image *image, const arch::Instructions *instructions, ir::Program *program,
        const CancellationToken &canceled, const LogToken &log);

    /**
     * Destructor.
     */
    ~IRGenerator();

    /**
     * Builds a program control flow graph from the instructions
     * given to the constructor.
     */
    void generate();

private:
    /**
     * Computes jump targets in the basic block.
     *
     * \param basicBlock Valid pointer to a basic block.
     */
    void computeJumpTargets(ir::BasicBlock *basicBlock);

    /**
     * Sets the basic block or jump table fields in the jump target,
     * based on the address expression and some guessing.
     *
     * \param[in,out] target   Jump target.
     * \param[in]     dataflow Dataflow information collected up to the point where jump has been met.
     */
    void computeJumpTarget(ir::JumpTarget &target, const ir::dflow::Dataflow &dataflow);

    /**
     * Determines jump table address and recovers its entries in a form of a vector of addresses.
     *
     * \param[in] target Valid pointer to a term representing the jump target.
     * \param[in] dataflow Dataflow information collected up to the point where jump has been met.
     *
     * \returns The entries of the jump table.
     */
    std::vector<ByteAddr> getJumpTableEntries(const ir::Term *target, const ir::dflow::Dataflow &dataflow);

    /**
     * Finds the code that a linker adds when a function is too far away or
     * uses another instruction set.
     */
    void computeThunks();

    /**
     * \param address Address of a callee.
     *
     * \return Address of the function that is called in the end.
     */
    ByteAddr skipThunks(ByteAddr address);

    /**
     * Replaces import stubs by the functions they stand for and ends the
     * paths after calls of functions that do not return.
     */
    void resolveCalls();

    /**
     * Turns jumps to other functions into calls followed by a return.
     * Otherwise, the code of the callee would become a part of the caller.
     */
    void makeTailCalls();

    /**
     * \param basicBlock Valid pointer to a basic block that ends with an
     *                   unconditional jump to an unknown address.
     *
     * \return True if the jump goes to another function through a pointer,
     *         i.e. it is neither a return nor a jump through a table.
     */
    bool isIndirectTailCall(const ir::BasicBlock *basicBlock) const;

    /**
     * Copies code that a compiler moved out of several functions back to the
     * places it came from. LLVM does this for AArch64 at -Oz. Such code uses
     * the registers and the stack frame of its callers directly, so a call
     * following the usual convention would lose its effects.
     */
    void inlineOutlinedCode();

    /**
     * \param basicBlock Valid pointer to the entry of a called function.
     *
     * \return True if the function is a part of its callers: its name says so,
     *         or the code does something that no other function can do.
     */
    bool isOutlinedCode(const ir::BasicBlock *basicBlock) const;

    /**
     * Finds registers that can contain a return address on ARM32: those that
     * the program sets from LR or from the stack.
     */
    void computeReturnRegisters();

    /**
     * Connects calls with the handlers of exceptions that they can throw.
     */
    void addExceptionHandlers();

    /**
     * Ends the path after each call whose return address is still in the link
     * register at a return. The function would return into itself, so the
     * callee never returns, and the code belongs to the next function.
     */
    void findEndlessCalls();

    /**
     * Gives each register that is the base of a store a position in the stack
     * frame, so that the stored value is known when the code loads it again.
     *
     * \param[in]     path     Basic blocks in the order of their execution.
     * \param[in]     dataflow Dataflow information of the path.
     * \param[in,out] bases    Assignments of the positions.
     *
     * \return True if there are such registers.
     */
    bool addStackBases(const std::vector<ir::BasicBlock *> &path, const ir::dflow::Dataflow &dataflow,
                       std::vector<std::unique_ptr<ir::Assignment>> &bases) const;

    /**
     * Finds functions that never return, because each path through them ends
     * with a call of another such function, and ends the paths after their
     * calls. The following instructions often belong to something else.
     */
    void propagateNoReturn();

    /**
     * Ends the path after a call that never returns.
     *
     * \param call Valid pointer to the call.
     */
    void endPath(ir::Call *call);

    /**
     * \param basicBlock Valid pointer to a basic block.
     *
     * \return True if a call is the last instruction of the basic block and
     *         another function directly follows it.
     */
    bool endsWithLastCall(const ir::BasicBlock *basicBlock) const;

    /**
     * Resolves jumps through tables of offsets. Such an entry can have as
     * few as eight bits, and any value of it seems valid. Therefore, use a
     * table only if a preceding bounds check determines its size, or if all
     * the branches fit into the code that nothing else leads to.
     */
    void computeRelativeJumpTables();

    /**
     * Resolves those jumps through tables of offsets that can be resolved
     * with the known predecessors of basic blocks.
     *
     * \param unchecked  Whether to resolve jumps without a bounds check.
     */
    void computeReachableJumpTables(bool unchecked);

    /**
     * Prepends the basic blocks that are always executed before the first one.
     *
     * \param     path         Nonempty list of basic blocks executed one after another.
     * \param[in] predecessors Mapping from a basic block to its known predecessors.
     */
    void extendPath(std::vector<ir::BasicBlock *> &path, const Predecessors &predecessors) const;

    /**
     * Reads a table of offsets for a jump.
     *
     * \param[in] path          Basic blocks always executed one after another. The jump terminates the last one.
     * \param[in] predecessors  Mapping from a basic block to its known predecessors.
     *
     * \param[in] unchecked     Whether to guess the size of a table without a bounds check.
     *
     * \returns The addresses of all branches, or nothing if the size of the table is not known.
     */
    std::vector<ByteAddr> getRelativeJumpTableEntries(const std::vector<ir::BasicBlock *> &path,
                                                      const Predecessors &predecessors, bool unchecked);

    /**
     * Finds the assignment that gives a register a constant value before a
     * basic block. Compilers load the address of a table before a loop, if
     * the jump is inside the loop.
     *
     * \param[in] location     Memory location of the register.
     * \param[in] basicBlock   Valid pointer to the basic block.
     * \param[in] predecessors Mapping from a basic block to its known predecessors.
     * \param     dataflow     Dataflow where the value must be stored.
     *
     * \return Pointer to the left hand side of the assignment. Can be nullptr.
     */
    const ir::Term *findConstantDefinition(const ir::MemoryLocation &location, const ir::BasicBlock *basicBlock,
                                           const Predecessors &predecessors, ir::dflow::Dataflow &dataflow);

    /**
     * Guesses which entries belong to a jump table.
     *
     * \param entries      Addresses of branches that follow each other in the table.
     * \param jump         Jump that uses the table.
     * \param predecessors Mapping from a basic block to its known predecessors.
     *
     * \return Number of valid entries.
     */
    std::size_t getJumpTableSize(const std::vector<ByteAddr> &entries, const ir::Jump *jump,
                                 const Predecessors &predecessors) const;

    /**
     * Marks the code after calls that do not return, unless a jump with an
     * unknown target can lead there.
     */
    void findDeadCode();

    /**
     * \param address A virtual address.
     *
     * \return True if the address seems to be an instruction address, false otherwise.
     */
    bool isInstructionAddress(ByteAddr address);

    /**
     * Adds a jump to direct successor to given basic block if the latter
     * does not have a terminator yet.
     *
     * \param basicBlock Valid pointer to a basic block.
     */
    void addJumpToDirectSuccessor(ir::BasicBlock *basicBlock);
};

} // namespace irgen
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

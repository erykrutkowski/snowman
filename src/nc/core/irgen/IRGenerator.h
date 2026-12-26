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
#include <set>
#include <vector>

#include <boost/optional.hpp>
#include <boost/unordered_map.hpp>

#include <nc/common/CancellationToken.h>
#include <nc/common/LogToken.h>
#include <nc/common/SizedValue.h>
#include <nc/common/Types.h>

#include <nc/core/ir/MemoryLocation.h>

namespace nc {
namespace core {

namespace image {
    class Image;
}

namespace ir {
    class Assignment;
    class Statement;
    class BasicBlock;
    class Call;
    class Jump;
    class JumpTarget;
    class Program;
    class Term;

    namespace dflow {
        class Dataflow;
        class DataflowAnalyzer;
        class ReachingDefinitions;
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
    std::set<ByteAddr> dataAddresses_; ///< Addresses outside of the code that the program computes.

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
     * \param from  Valid pointer to a basic block.
     * \param to    Valid pointer to a basic block.
     *
     * \return False if there is certainly no path between the basic blocks.
     */
    bool isReachable(const ir::BasicBlock *from, const ir::BasicBlock *to) const;

    /**
     * Turns jumps to other functions into calls followed by a return.
     * Otherwise, the code of the callee would become a part of the caller.
     */
    void makeTailCalls();

    /**
     * \param basicBlock   Valid pointer to a basic block that ends with an
     *                     unconditional jump to an unknown address.
     * \param predecessors Predecessors of all basic blocks.
     *
     * \return True if the jump goes to another function through a pointer,
     *         i.e. it is neither a return nor a jump through a table.
     */
    bool isIndirectTailCall(const ir::BasicBlock *basicBlock, const Predecessors &predecessors);

    /**
     * Copies code that a compiler moved out of several functions back to the
     * places it came from. LLVM does this for AArch64 at -Oz. Such code uses
     * the registers and the stack frame of its callers directly, so a call
     * following the usual convention would lose its effects.
     */
    void inlineOutlinedCode();

    /**
     * \param entry Valid pointer to the entry of a called function.
     *
     * \return The basic blocks of the function, starting with the entry, if it
     *         is small and returns to its caller. Otherwise, an empty vector.
     */
    std::vector<const ir::BasicBlock *> getCalledCode(const ir::BasicBlock *entry) const;

    /**
     * \param call      Valid pointer to a call.
     * \param registers Memory locations of registers.
     *
     * \return True if the code after the call in the same basic block uses
     *         one of the registers before it writes to it.
     */
    bool isUsedAfterCall(const ir::Call *call, std::vector<ir::MemoryLocation> registers) const;

    /**
     * \param basicBlock Valid pointer to the entry of a called function.
     *
     * \return True if the function is a part of its callers: its name says so,
     *         or the code does something that no other function can do.
     */
    bool isOutlinedCode(const ir::BasicBlock *basicBlock) const;

    /**
     * \param basicBlock Valid pointer to a basic block where a function could start.
     * \param returns    Whether the basic block ends with a return.
     *
     * \return True if the code certainly uses registers or the stack frame of
     *         another function.
     */
    bool usesCallerState(const ir::BasicBlock *basicBlock, bool returns) const;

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
     * A call that is the last instruction of a function does not return. If
     * there is no other kind of calls, the callee never returns.
     *
     * \param callee2calls Calls by the address of the callee. The function
     *                     removes the callees that never return.
     */
    void findLastCalls(std::map<ByteAddr, std::vector<ir::Call *>> &callee2calls);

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
     * \return Known predecessors of all basic blocks.
     */
    Predecessors getPredecessors() const;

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

    /** Source of the size of a table of jump targets. */
    enum class TableSize {
        CHECK, ///< Bounds check on the path to the jump.
        MASK,  ///< Known bits of the index.
        GUESS  ///< Contents of the table.
    };

    /**
     * Reads a table of offsets for a jump. The computation of the target must
     * be on each path to the jump, and so must be the bounds check, if there
     * is one. The function makes the path longer until it finds them.
     *
     * \param[in]     path         End of the path. The jump terminates the last basic block.
     * \param[in]     predecessors Mapping from a basic block to its known predecessors.
     * \param[in]     source       Where the size of the table comes from.
     * \param[in,out] npaths       Number of examined paths.
     * \param[in,out] entries      The addresses of all branches.
     *
     * \return False if there is a path without them.
     */
    bool findJumpTableEntries(const std::vector<ir::BasicBlock *> &path, const Predecessors &predecessors,
                              TableSize source, std::size_t &npaths, std::vector<ByteAddr> &entries);

    /**
     * Reads a table of offsets for a jump.
     *
     * \param[in] path          Basic blocks always executed one after another. The jump terminates the last one.
     * \param[in] predecessors  Mapping from a basic block to its known predecessors.
     * \param[in] source        Where the size of the table comes from.
     * \param[out] isPossible   False if a condition on the path always leads to another basic block.
     *
     * \returns The addresses of all branches, or nothing if the size of the table is not known.
     */
    std::vector<ByteAddr> getRelativeJumpTableEntries(const std::vector<ir::BasicBlock *> &path,
                                                      const Predecessors &predecessors, TableSize source,
                                                      bool &isPossible);

    /** A variable in the stack frame of an ARM function. */
    struct StackSlot {
        ir::MemoryLocation base; ///< The stack or frame pointer.
        ConstantValue offset = 0; ///< Offset from the base, in bytes.
        SmallBitSize size = 0; ///< Size in bits, zero if there is no slot.

        explicit operator bool() const { return size != 0; }
    };

    /**
     * \param term Valid pointer to a term.
     *
     * \return The stack slot that the term accesses, or an empty one.
     */
    StackSlot getStackSlot(const ir::Term *term) const;

    /**
     * Compilers keep addresses in the stack frame when all the registers are
     * in use. Adds an assignment of the address after each such load.
     *
     * \param path          Basic blocks that load the address of a jump table.
     * \param predecessors  Predecessors of all basic blocks.
     */
    void recordReloadedAddresses(const std::vector<ir::BasicBlock *> &path, const Predecessors &predecessors);

    /**
     * Adds assignments of the addresses that the registers have when a basic
     * block with a jump table starts.
     *
     * \param basicBlock    Valid pointer to the basic block.
     * \param predecessors  Predecessors of all basic blocks.
     */
    void recordAddresses(ir::BasicBlock *basicBlock, const Predecessors &predecessors);

    /**
     * Finds the assignments that give a register its value before a basic
     * block, also through copies in other registers.
     *
     * \param[in]  location     Memory location of the register.
     * \param[in]  basicBlock   Valid pointer to the basic block.
     * \param[in]  predecessors Mapping from a basic block to its known predecessors.
     * \param[out] direct       Left hand sides of the assignments to this register.
     * \param[out] results      Left hand sides of the assignments that compute the value.
     * \param[in]  lowPart      Whether the location can be the low part of what an assignment writes.
     * \param[in]  before       A statement of the basic block, if the value is needed before this one.
     * \param[out] arguments    Registers whose value at the entry of the function is a possible one, or
     *                          nullptr if there must be no such register.
     *
     * \return False if the value can come from somewhere else.
     */
    bool findDefinitions(const ir::MemoryLocation &location, const ir::BasicBlock *basicBlock,
                         const Predecessors &predecessors, std::vector<const ir::Term *> &direct,
                         std::vector<const ir::Term *> &results, bool lowPart,
                         const ir::Statement *before = nullptr,
                         std::vector<ir::MemoryLocation> *arguments = nullptr);

    /**
     * Computes the values in a basic block, up to the given statement.
     *
     * \param[in] last     Valid pointer to the statement.
     * \param     dataflow Dataflow where the values must be stored.
     */
    void executeUntil(const ir::Statement *last, ir::dflow::Dataflow &dataflow) const;

    /**
     * Computes the values in several basic blocks. After a call, only those of
     * the preserved registers and the definitions known before are kept.
     *
     * \param[in] path             Basic blocks in the order of their execution.
     * \param[in] knownDefinitions Definitions reaching the first basic block.
     * \param     analyzer         Analyzer that stores the values.
     */
    void executePath(const std::vector<ir::BasicBlock *> &path, const ir::dflow::ReachingDefinitions &knownDefinitions,
                     ir::dflow::DataflowAnalyzer &analyzer) const;

    /**
     * Finds the targets of the remaining jumps through tables whose index has a
     * known value.
     *
     * \return True if there were such jumps.
     */
    bool computeConstantJumps();

    /**
     * \param[in] index     Valid pointer to a term.
     * \param[in] dataflow  Dataflow information.
     *
     * \return The largest value of the term if only its low bits are not known to be zero.
     */
    static boost::optional<ConstantValue> getIndexMask(const ir::Term *index, const ir::dflow::Dataflow &dataflow);

    /**
     * Like the previous function, but for an index computed before the given
     * basic block.
     *
     * \param[in] index        Valid pointer to a term.
     * \param[in] basicBlock   Valid pointer to the basic block.
     * \param[in] predecessors Mapping from a basic block to its known predecessors.
     * \param[in] dataflow     Dataflow information.
     */
    boost::optional<ConstantValue> findIndexMask(const ir::Term *index, const ir::BasicBlock *basicBlock,
                                                 const Predecessors &predecessors, const ir::dflow::Dataflow &dataflow);

    /**
     * Compilers copy an index to another register before a loop, and check
     * the original in the loop.
     *
     * \param first         Term with the first value.
     * \param second        Term with the second value.
     * \param basicBlock    The basic block where the analyzed path starts.
     * \param predecessors  Mapping from a basic block to its known predecessors.
     * \param dataflow      Dataflow information about the path.
     *
     * \return True if the low halves of two registers come from the same
     *         assignments before the basic block.
     */
    bool haveSameValue(const ir::Term *first, const ir::Term *second, const ir::BasicBlock *basicBlock,
                       const Predecessors &predecessors, const ir::dflow::Dataflow &dataflow);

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
     * Finds the constant value that a register has before a basic block.
     *
     * \param[in]  location     Memory location of the register.
     * \param[in]  basicBlock   Valid pointer to the basic block.
     * \param[in]  predecessors Mapping from a basic block to its known predecessors.
     * \param[out] direct       Left hand sides of the assignments that define the register itself.
     * \param[in]  depth        Number of sums that the value is a part of.
     * \param[in]  before       A statement of the basic block, if the value is needed before this one.
     *
     * \return The value. boost::none if it is not known.
     */
    boost::optional<SizedValue> findConstant(const ir::MemoryLocation &location, const ir::BasicBlock *basicBlock,
                                             const Predecessors &predecessors, std::vector<const ir::Term *> &direct, int depth,
                                             const ir::Statement *before = nullptr);

    /**
     * LLVM lets the entries for impossible values of the index lead to the end
     * of the function.
     *
     * \param address Address in a table of jump targets.
     * \param jump    Valid pointer to the jump that uses the table.
     *
     * \return True if this is the address after the last instruction of the function with the jump.
     */
    bool isFunctionEnd(ByteAddr address, const ir::Jump *jump);

    /**
     * \param address Address in the image.
     *
     * \return True if an instruction ends at this address.
     */
    bool isCodeEnd(ByteAddr address) const;

    /**
     * Guesses which entries belong to a jump table.
     *
     * \param entries      Addresses of branches that follow each other in the table.
     * \param maxSize      Number of entries that fit before the next object in the memory.
     * \param jump         Jump that uses the table.
     * \param predecessors Mapping from a basic block to its known predecessors.
     *
     * \return Number of valid entries.
     */
    std::size_t getJumpTableSize(const std::vector<ByteAddr> &entries, std::size_t maxSize, const ir::Jump *jump,
                                 const Predecessors &predecessors);

    /**
     * \param address       Address of code that nothing leads to.
     * \param predecessors  Predecessors of all basic blocks.
     *
     * \return True if this code goes on with code that has other predecessors.
     *         A separate function does not do this.
     */
    bool joinsOtherCode(ByteAddr address, const Predecessors &predecessors) const;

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

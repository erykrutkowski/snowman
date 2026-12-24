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

#include <QString>

#include <boost/optional.hpp>
#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include "DeclarationGenerator.h"

namespace nc {

class SizedValue;

namespace core {

namespace likec {
    class ArrayType;
    class CallOperator;
    class Block;
    class Expression;
    class LabelDeclaration;
    class Statement;
    class StructType;
    class Type;
}

namespace ir {

class Assignment;
class BinaryOperator;
class BasicBlock;
class CFG;
class Dominators;
class Dereference;
class Helper;
class Intrinsic;
class Jump;
class JumpTarget;
class Statement;
class UnaryOperator;

namespace cflow {
    class Graph;
    class Node;
    class Switch;
}

namespace dflow {
    class Dataflow;
    class Uses;
}

namespace vars {
    class Variable;
}

namespace liveness {
    class Liveness;
}

namespace cgen {

class SwitchContext;

/**
 * Generator of function definitions.
 */
class DefinitionGenerator: public DeclarationGenerator {
    const Function *function_;
    const dflow::Dataflow &dataflow_;
    const cflow::Graph &graph_;
    const liveness::Liveness &liveness_;
    std::unique_ptr<dflow::Uses> uses_;
    std::unique_ptr<CFG> cfg_;
    std::unique_ptr<Dominators> dominators_;
    boost::unordered_set<const Statement *> hookStatements_;

    likec::FunctionDefinition *definition_;

    boost::unordered_map<const ir::vars::Variable *, likec::VariableDeclaration *> variableDeclarations_;

    /** Local variables that only hold floating-point numbers, although their type says something else. */
    boost::unordered_set<const ir::vars::Variable *> floatVariables_;
    /** Local variable that other functions access as a structure. */
    struct StructObject {
        ByteSize begin; ///< Offset of the first byte in the stack frame.
        ByteSize end; ///< Offset after the last byte.
        const likec::StructType *type;
        likec::VariableDeclaration *declaration; ///< Can be nullptr.
    };
    std::vector<StructObject> structObjects_; ///< Structures ordered by their offsets.
    bool hasStructObjects_; ///< Whether the previous vector is valid.
    typedef std::pair<const Term *, likec::VariableDeclaration *> SavedIndex;
    /** Variables for the indexes that change before the jump of their switch. */
    boost::unordered_map<const Jump *, likec::VariableDeclaration *> indexes_;
    boost::unordered_map<const Statement *, std::vector<SavedIndex>> savedIndexes_; ///< The same variables by the statement they are set before.
    boost::unordered_map<BitAddr, const vars::Variable *> sharedVariables_; ///< Local variables with a pointer to them, by their address.
    boost::unordered_map<const BasicBlock *, likec::LabelDeclaration *> labels_;
    boost::unordered_map<const BasicBlock *, bool> catchingHandlers_; ///< Exception handlers; false if they only destroy objects.
    boost::unordered_map<const Term *, boost::optional<bool>> isSubstituted_;

public:
    /**
     * \param[in] parent Parent code generator.
     * \param[in] function Valid pointer to the function being translated.
     * \param[in] canceled Cancellation token.
     */
    DefinitionGenerator(CodeGenerator &parent, const Function *function, const CancellationToken &canceled);

    /**
     * Destructor.
     */
    ~DefinitionGenerator();

    /**
     * \return Generated function's definition.
     */
    likec::FunctionDefinition *definition() const { return definition_; }

    /**
     * Sets function's definition without taking ownership on it.
     *
     * \param[in] definition Function's definition.
     *
     * \return Valid pointer to the created definition.
     */
    void setDefinition(likec::FunctionDefinition *definition);

    /**
     * Creates function's declaration and sets function's declaration to it.
     */
    std::unique_ptr<likec::FunctionDefinition> createDefinition();

private:
    /**
     * \param[in] variable Valid pointer to a local variable.
     *
     * \return Valid pointer to the local variable declaration.
     */
    likec::VariableDeclaration *makeLocalVariableDeclaration(const vars::Variable *variable);

    /**
     * \param[in] variable Valid pointer to a variable.
     *
     * \return Valid pointer to the declaration of this variable.
     */
    likec::VariableDeclaration *makeVariableDeclaration(const vars::Variable *variable);

    /**
     * \param[in] basicBlock Valid pointer to a basic block.
     *
     * \return Declaration of a label for given basic block.
     * If necessary, the declaration is created and added to the current function definition.
     */
    likec::LabelDeclaration *makeLabel(const BasicBlock *basicBlock);

    /**
     * Adds usual and case labels corresponding to the basic block to the given block.
     *
     * \param[in] basicBlock    Valid pointer to a basic block.
     * \param     block         Valid pointer to the block where the labels must be added.
     * \param     switchContext Switch context.
     */
    void addLabels(const BasicBlock *basicBlock, likec::Block *block, SwitchContext &switchContext);

    /**
     * Generates code for the given node and adds it to the given block.
     *
     * \param node          Valid pointer to the node to generate code for.
     * \param block         Valid pointer to the block where the code will be added.
     * \param nextBB        Pointer to the basic block getting control after the generated code. Can be nullptr.
     * \param breakBB       Pointer to the basic block getting control by 'break' statement. Can be nullptr.
     * \param continueBB    Pointer to the basic block getting control by 'continue' statement. Can be nullptr.
     * \param switchContext Switch context.
     */
    void makeStatements(const cflow::Node *node, likec::Block *block, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB, SwitchContext &switchContext);

    /**
     * Generates code for the given sequence of nodes.
     *
     * \param nodes         Valid pointers to the node to generate code for.
     * \param block         Valid pointer to the block where the code will be added.
     * \param nextBB        Pointer to the basic block getting control after the generated code. Can be nullptr.
     * \param breakBB       Pointer to the basic block getting control by 'break' statement. Can be nullptr.
     * \param continueBB    Pointer to the basic block getting control by 'continue' statement. Can be nullptr.
     * \param switchContext Switch context.
     */
    void makeStatements(const std::vector<cflow::Node *> &nodes, likec::Block *block, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB, SwitchContext &switchContext);

    /**
     * \param basicBlock Valid pointer to a basic block.
     *
     * \return True iff the code of the basic block has statements besides its terminator.
     */
    bool hasStatements(const BasicBlock *basicBlock);

    /**
     * \param basicBlock Valid pointer to a basic block.
     * \param other      Valid pointer to another basic block.
     *
     * \return True if the code of the first basic block matters when the program goes on with the other one.
     */
    bool hasEffect(const BasicBlock *basicBlock, const BasicBlock *other);

    /**
     * \param witch Valid pointer to a switch.
     *
     * \return True if the code between the bounds check and the jump must not run when the check fails.
     */
    bool hasEffectOutOfBounds(const cflow::Switch *witch);

    /**
     * Finds the switches whose index has another value when the program
     * jumps, and creates variables for the original values.
     */
    void findUnstableIndexes();

    /**
     * \param index Index of a switch and the variable for it.
     *
     * \return Expression that sets the variable.
     */
    std::unique_ptr<likec::Expression> makeIndexAssignment(const SavedIndex &index);

    /**
     * Sets the variables for the indexes that a statement computes.
     *
     * \param statement Valid pointer to a statement whose code follows.
     * \param block     Valid pointer to the block that gets the code.
     */
    void saveIndexes(const Statement *statement, likec::Block *block);

    /**
     * \param jump Valid pointer to a jump with a jump table.
     * \param term Valid pointer to a term with the value of the index.
     * \param type Valid pointer to the type of the index.
     *
     * \return Expression for the index.
     */
    std::unique_ptr<likec::Expression> makeIndex(const Jump *jump, const Term *term, const likec::Type *type);

    /**
     * Creates an expression from a condition node.
     *
     * \param node Valid pointer to the node.
     * \param block Pointer to the block. Can be nullptr.
     * \param thenBB Valid pointer to the basic block that will get control if the generated expression is true.
     * \param elseBB Valid pointer to the basic block that will get control if the generated expression is false.
     * \param switchContext Switch context.
     *
     * \return Valid pointer to the generated expression.
     */
    std::unique_ptr<likec::Expression> makeExpression(const cflow::Node *node, likec::Block *block, const BasicBlock *thenBB, const BasicBlock *elseBB, SwitchContext &switchContext);

    /**
     * Creates a LikeC statement for given IR statement and sets the pointer to source
     * IR statement in created statement.
     *
     * \param[in] statement     Valid pointer to an IR Statement.
     * \param[in] nextBB        Pointer to the basic block, whose code will textually
     *                          follow the basic block of the statement. Can be nullptr.
     * \param[in] breakBB       Pointer to the basic block getting control by break statement. Can be nullptr.
     * \param[in] continueBB    Pointer to the basic block getting control by continue statement. Can be nullptr.
     *
     * \return Valid pointer to created LikeC statement.
     */
    std::unique_ptr<likec::Statement> makeStatement(const Statement *statement, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB);

    /**
     * Actually creates a LikeC statement for given IR statement.
     *
     * \param[in] statement             Valid pointer to the IR Statement.
     * \param[in] nextBB                Pointer to a basic block, whose code will textually
     *                                  follow the basic block given statement is in. Can be null.
     * \param[in] breakBB               Pointer to a basic block, where control will be transferred
     *                                  by break statement.
     * \param[in] continueBB               Pointer to a basic block, where control will be transferred
     *                                  by continue statement.
     *
     * \return Valid pointer to created LikeC statement.
     */
    std::unique_ptr<likec::Statement> doMakeStatement(const Statement *statement, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB);

    /**
     * Creates a goto statement to the given target.
     *
     * \param[in] target        Valid pointer to the target basic block.
     * \param[in] nextBB        Pointer to the basic block, whose code will textually
     *                          follow the basic block of the created statement. Can be nullptr.
     * \param[in] breakBB       Pointer to the basic block getting control by break statement. Can be nullptr.
     * \param[in] continueBB    Pointer to the basic block getting control by continue statement. Can be nullptr.
     *
     * \return Pointer to the created goto, break, or continue statement, or nullptr if the target is equal to nextBB.
     */
    std::unique_ptr<likec::Statement> makeJump(const BasicBlock *target, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB);

    /**
     * Many functions have a single block with the return instruction.
     *
     * \param[in] basicBlock    Valid pointer to the target of a jump.
     *
     * \return Pointer to a return statement that can replace a goto to the
     *         basic block, or nullptr if the basic block does more than that.
     */
    std::unique_ptr<likec::Statement> makeSharedReturn(const BasicBlock *basicBlock);

    /**
     * Creates an appropriate LikeC statement for a jump to the given target.
     *
     * \param[in] jump          Valid pointer to a jump statement.
     * \param[in] target        Target of that jump to generate LikeC statement for.
     * \param[in] nextBB        Pointer to the basic block, whose code will textually
     *                          follow the basic block of the created statement. Can be nullptr.
     * \param[in] breakBB       Pointer to the basic block getting control by break statement. Can be nullptr.
     * \param[in] continueBB    Pointer to the basic block getting control by continue statement. Can be nullptr.
     *
     * \return Pointer to the created return, goto, break, or continue statement, or nullptr if the target is equal to nextBB.
     */
    std::unique_ptr<likec::Statement> makeJump(const Jump *jump, const JumpTarget &target, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB);

    /**
     * \param dereference Valid pointer to a dereference.
     *
     * \return Pointer to an expression reading an element of a constant table.
     *         Can be nullptr, if the address does not belong to one.
     */
    std::unique_ptr<likec::Expression> makeTableElement(const Dereference *dereference);

    /**
     * \param term Valid pointer to a term representing an argument or a return value.
     *
     * \return Valid pointer to an expression having the type used in the prototype.
     */
    std::unique_ptr<likec::Expression> makePrototypeValue(const Term *term);

    /**
     * Finds variables that the function only copies and calculates with. All
     * the fields of some structures have the same type. If one of them is a
     * pointer, the variables for the other ones would become pointers, too.
     */
    void findFloatVariables();

    /**
     * \param[in] term Valid pointer to a term.
     *
     * \return Valid pointer to the type of a variable or of the memory which the term accesses.
     */
    const likec::Type *makeAccessType(const Term *term);

    /**
     * \param[in] expression Valid pointer to an expression.
     *
     * \return True if the expression is a floating-point number.
     */
    bool isFloat(const likec::Expression *expression);

    /**
     * \param[in] term Valid pointer to a read term.
     * \param[in] value Valid pointer to the term whose value the read term has.
     *
     * \return Valid pointer to an expression for the value. If it is a
     *         floating-point number, but the term is not, these are its bits.
     */
    std::unique_ptr<likec::Expression> makeSubstitute(const Term *term, const Term *value);

    /**
     * Creates a switch statement consisting of jumps only for a jump via a
     * table that is not a part of a switch region.
     *
     * \param[in] jump          Valid pointer to the jump.
     * \param[in] target        Target of the jump having a jump table.
     * \param[in] nextBB        Pointer to the basic block, whose code will textually
     *                          follow the basic block of the created statement. Can be nullptr.
     * \param[in] continueBB    Pointer to the basic block getting control by continue statement. Can be nullptr.
     *
     * \return Pointer to the created statement. Can be nullptr, if the index in the table is not known.
     */
    std::unique_ptr<likec::Statement> makeSwitch(const Jump *jump, const JumpTarget &target, const BasicBlock *nextBB, const BasicBlock *continueBB);

    /**
     * Creates a LikeC expression for given term and sets the pointer to source IR term
     * in created IR expression.
     *
     * \param[in] term Term to create expression from.
     *
     * \return Valid pointer to the created LikeC expression.
     */
    std::unique_ptr<likec::Expression> makeExpression(const Term *term);

    /**
     * Actually creates a LikeC expression for given term.
     *
     * \param[in] term Term to create expression from.
     *
     * \return Valid pointer to the created LikeC expression.
     */
    std::unique_ptr<likec::Expression> doMakeExpression(const Term *term);

    /**
     * Actually creates a LikeC expression for a given UnaryOperator.
     *
     * \param[in] unary Term to create expression from.
     *
     * \return Valid pointer to the created LikeC expression.
     */
    std::unique_ptr<likec::Expression> doMakeExpression(const UnaryOperator *unary);

    /**
     * Actually creates a LikeC expression for a given BinaryOperator.
     *
     * \param[in] binary Term to create expression from.
     *
     * \return Valid pointer to the created LikeC expression.
     */
    std::unique_ptr<likec::Expression> doMakeExpression(const BinaryOperator *binary);

    /**
     * Actually creates a LikeC expression for a given Intrinsic.
     *
     * \param[in] intrinsic Term to create expression from.
     *
     * \return Valid pointer to the created LikeC expression.
     */
    std::unique_ptr<likec::Expression> doMakeExpression(const Intrinsic *intrinsic);

    /**
     * Creates high-level expression from the given term.
     *
     * \param[in] helper Valid pointer to the term.
     *
     * \return Valid pointer to the created high-level expression.
     */
    std::unique_ptr<likec::Expression> doMakeExpression(const Helper *helper);

    /**
     * \param[in] name Name of an intrinsic function.
     * \param[in] returnType Valid pointer to a LikeC type.
     *
     * \return Valid pointer to a LikeC call expression calling an intrinsic
     *         with the given name and return type without arguments.
     */
    std::unique_ptr<likec::CallOperator> makeIntrinsicCall(QString name, const likec::Type *returnType);

    /**
     * \param term Valid pointer to a term whose bits represent a floating-point number.
     *
     * \return Valid pointer to an expression of a floating-point type.
     */
    std::unique_ptr<likec::Expression> makeFloatExpression(const Term *term);

    /**
     * \param term          Valid pointer to a term.
     * \param expression    Valid pointer to a floating-point expression with the value of the term.
     *
     * \return Valid pointer to an expression of the type that the term has.
     */
    std::unique_ptr<likec::Expression> makeFloatResult(const Term *term, std::unique_ptr<likec::Expression> expression);

    /**
     * Creates an integer constant with given value from given term.
     *
     * \param[in] term Valid pointer to a term.
     * \param[in] value Value of the constant.
     */
    std::unique_ptr<likec::Expression> makeConstant(const Term *term, const SizedValue &value);

    /**
     * \param[in] variable Valid pointer to an array or a structure in the stack frame.
     *
     * \return Valid pointer to the type for declaring the variable.
     */
    const likec::ArrayType *makeFrameObjectType(const vars::Variable *variable);

    /**
     * Creates the address of a part of an array or a structure in the stack frame.
     *
     * \param[in] variable  Valid pointer to the variable.
     * \param[in] offset    Offset of the part in bytes.
     * \param[in] type      Valid pointer to the type of the address.
     *
     * \return Valid pointer to the expression.
     */
    std::unique_ptr<likec::Expression> makeFrameObjectAddress(const vars::Variable *variable, ByteSize offset,
                                                              const likec::Type *type);

    /**
     * Creates an access to a part of an array or a structure in the stack frame.
     *
     * \param[in] variable Valid pointer to the variable.
     * \param[in] term     Valid pointer to the term.
     *
     * \return Valid pointer to the expression.
     */
    std::unique_ptr<likec::Expression> makeFrameObjectAccess(const vars::Variable *variable, const Term *term);

    /**
     * Creates the address of a local variable that a pointer refers to.
     *
     * \param[in] term Valid pointer to a term having this address as its value.
     *
     * \return Valid pointer to the expression.
     */
    std::unique_ptr<likec::Expression> makeSharedVariableAddress(const Term *term);

    /**
     * Finds local variables whose addresses are passed to other functions as
     * pointers to structures.
     */
    void findStructObjects();

    /**
     * \param[in] begin Offset in the stack frame.
     * \param[in] end   Offset after the last byte.
     *
     * \return Pointer to the structure that covers all these bytes. Can be nullptr.
     */
    StructObject *getStructObject(ByteSize begin, ByteSize end);

    /**
     * \param[in] term Valid pointer to a term.
     *
     * \return True if the value of the term is an address of a local variable.
     */
    bool isLocalAddress(const Term *term);

    /**
     * \return Number of structures that have a declaration.
     */
    std::size_t getNumberOfStructObjects() const;

    /**
     * \param[in] object Structure in the stack frame.
     *
     * \return Expression for the entire structure.
     */
    std::unique_ptr<likec::Expression> makeStructObject(StructObject &object);

    /**
     * \param[in] object Structure in the stack frame.
     * \param[in] offset Offset in the structure.
     * \param[in] type   Type of the address.
     *
     * \return Expression for the address of a part of the structure.
     */
    std::unique_ptr<likec::Expression> makeStructObjectAddress(StructObject &object, ByteSize offset, const likec::Type *type);

    /**
     * \param[in] object Structure in the stack frame.
     * \param[in] term   Valid pointer to a term that accesses the structure.
     *
     * \return Expression for the accessed part of the structure.
     */
    std::unique_ptr<likec::Expression> makeStructObjectAccess(StructObject &object, const Term *term);

    /**
     * Creates an access to a variable associated with a term.
     *
     * \param term Valid pointer to the term.
     */
    std::unique_ptr<likec::Expression> makeVariableAccess(const Term *term);

    /** Return the low write of an adjacent pair implementing a zero-extending register write. */
    const Assignment *zeroExtendingWrite(const Assignment *assignment);

    /**
     * \param[in] read Valid pointer to a read term.
     *
     * \return Pointer to the term, code for which should be generated
     *         instead of the code for this term, or nullptr if the
     *         code for the argument term must be generated.
     */
    const Term *getSubstitute(const Term *read);

    /**
     * Like the previous function, but the given term can also read only the
     * low part of the value.
     */
    const Term *getSubstitutedDefinition(const Term *read);

    /**
     * \param[in] read  Valid pointer to a term being read.
     * \param[in] write Valid pointer to its definition.
     *
     * \return True if both are integers, and the term reads the low part of the register.
     */
    bool isLowPart(const Term *read, const Term *write);

    /**
     * \param[in] write Valid pointer to a write term.
     *
     * \return True iff the write->source() can be safely put
     *         in all the places where the value written by
     *         the write term is used.
     */
    bool isSubstituted(const Term *write);

    /**
     * Actually computes what isSubstituted returns.
     */
    bool computeIsSubstituted(const Term *write);

    /**
     * \param[in] source Valid pointer to a read term.
     * \param[in] destination Valid pointer to a statement in the same function.
     *
     * \return True iff the code generated for the source term
     *         can be put in place of the code for the destination
     *         statement without changing the semantics of the program.
     */
    bool canBeMoved(const Term *term, const Statement *destination);
};

} // namespace cgen
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

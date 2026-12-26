/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <memory>
#include <vector>

#include "TypeCalculator.h"

namespace nc {
namespace core {
namespace likec {

class BinaryOperator;
class Block;
class CallOperator;
class CompilationUnit;
class Declaration;
class DoWhile;
class Expression;
class ExpressionStatement;
class FunctionDefinition;
class Goto;
class If;
class LabelDeclaration;
class LabelStatement;
class MemberAccessOperator;
class Return;
class Statement;
class Switch;
class Tree;
class Typecast;
class UnaryOperator;
class VariableDeclaration;
class While;

/**
 * This class can simplify LikeC code.
 */
class Simplifier {
    TypeCalculator typeCalculator_;
    const Type *returnType_; ///< Return type of the current function.

public:
    /**
     * \param tree Tree whose nodes will be simplified.
     */
    explicit Simplifier(Tree &tree);

    /**
     * \param node Valid pointer to a node.
     *
     * \return Pointer to the simplified node. Can be NULL, meaning
     *         that node simplifies no nothing.
     */
    std::unique_ptr<CompilationUnit> simplify(std::unique_ptr<CompilationUnit> node);

private:
    std::unique_ptr<Declaration> simplify(std::unique_ptr<Declaration> node);
    std::unique_ptr<FunctionDefinition> simplify(std::unique_ptr<FunctionDefinition> node);
    std::unique_ptr<LabelDeclaration> simplify(std::unique_ptr<LabelDeclaration> node);
    std::unique_ptr<VariableDeclaration> simplify(std::unique_ptr<VariableDeclaration> node);

    std::unique_ptr<Expression> simplify(std::unique_ptr<Expression> node);
    std::unique_ptr<Expression> simplify(std::unique_ptr<BinaryOperator> node);
    std::unique_ptr<Expression> simplify(std::unique_ptr<CallOperator> node);

    /**
     * \param type Valid pointer to an integer or floating-point type.
     * \param operand Valid pointer to an expression of another kind of type having the same size.
     *
     * \return Valid pointer to an expression of the given type with the same bits.
     */
    std::unique_ptr<Expression> makeBitCast(const Type *type, std::unique_ptr<Expression> operand);

    /**
     * \param type Valid pointer to a type.
     * \param node Expression. The function takes its parts if it succeeds.
     *
     * \return Access to the same memory as an object of the given type, or nullptr
     *         if the expression is not an access through a converted pointer.
     */
    std::unique_ptr<Expression> convertAccess(const Type *type, std::unique_ptr<Expression> &node);
    std::unique_ptr<MemberAccessOperator> simplify(std::unique_ptr<MemberAccessOperator> node);
    std::unique_ptr<Expression> simplify(std::unique_ptr<Typecast> node);
    std::unique_ptr<Expression> simplify(std::unique_ptr<UnaryOperator> node);

    std::unique_ptr<Statement> simplify(std::unique_ptr<Statement> node);
    std::unique_ptr<Block> simplify(std::unique_ptr<Block> node);
    std::unique_ptr<DoWhile> simplify(std::unique_ptr<DoWhile> node);
    std::unique_ptr<ExpressionStatement> simplify(std::unique_ptr<ExpressionStatement> node);
    std::unique_ptr<Goto> simplify(std::unique_ptr<Goto> node);
    std::unique_ptr<Statement> simplify(std::unique_ptr<If> node);
    std::unique_ptr<LabelStatement> simplify(std::unique_ptr<LabelStatement> node);
    std::unique_ptr<Return> simplify(std::unique_ptr<Return> node);
    std::unique_ptr<While> simplify(std::unique_ptr<While> node);
    std::unique_ptr<Switch> simplify(std::unique_ptr<Switch> node);
    std::unique_ptr<Expression> simplifyBooleanExpression(std::unique_ptr<Expression> node);

    /**
     * Removes code that nothing can reach, jumps to the statement that follows
     * anyway, and the nesting after branches that always leave.
     *
     * \param node Valid pointer to a statement.
     *
     * \return True if something has changed.
     */
    bool simplifyFlow(Statement *node);
    bool simplifyFlow(Block *node);

    /**
     * Replaces jumps over the following statements by conditions.
     *
     * \param statements Statements of a block.
     *
     * \return True if something has changed.
     */
    bool simplifyJumps(std::vector<std::unique_ptr<Statement>> &statements);

    /**
     * \param condition Valid pointer to a condition.
     *
     * \return Valid pointer to the opposite condition.
     */
    std::unique_ptr<Expression> negate(std::unique_ptr<Expression> condition);

    /**
     * Removes a cast that an implicit conversion to the same type repeats.
     *
     * \param type Valid pointer to the type which the expression is converted to.
     * \param node Valid pointer to the expression.
     *
     * \return Valid pointer to the expression.
     */
    std::unique_ptr<Expression> removeConversion(const Type *type, std::unique_ptr<Expression> node);

    /**
     * Simplifies all the nodes in the given range.
     * Removes nodes that simplify to nothing.
     *
     * \param range A range of nodes.
     */
    template<class T>
    std::vector<T> simplify(std::vector<T> range);
};

} // namespace likec
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

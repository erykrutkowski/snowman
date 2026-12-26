#include "Simplifier.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include <boost/optional.hpp>
#include <boost/unordered_map.hpp>

#include <nc/common/Foreach.h>
#include <nc/common/Unreachable.h>
#include <nc/common/make_unique.h>

#include "BinaryOperator.h"
#include "CallOperator.h"
#include "CaseLabel.h"
#include "CompilationUnit.h"
#include "Declaration.h"
#include "DefaultLabel.h"
#include "DoWhile.h"
#include "Expression.h"
#include "ExpressionStatement.h"
#include "FloatingConstant.h"
#include "FunctionDefinition.h"
#include "FunctionPointerType.h"
#include "Goto.h"
#include "If.h"
#include "InitializerList.h"
#include "IntegerConstant.h"
#include "LabelDeclaration.h"
#include "LabelIdentifier.h"
#include "LabelStatement.h"
#include "MemberAccessOperator.h"
#include "Return.h"
#include "Statement.h"
#include "StructType.h"
#include "Switch.h"
#include "Tree.h"
#include "Typecast.h"
#include "Types.h"
#include "UnaryOperator.h"
#include "UndeclaredIdentifier.h"
#include "Utils.h"
#include "While.h"

namespace nc {
namespace core {
namespace likec {

namespace {

struct IsNull {
    template<class T>
    bool operator()(const T& item) const {
        return !item;
    }
};

template<class T, class U>
std::unique_ptr<T> as(std::unique_ptr<U> ptr) {
    assert(ptr);
    auto result = std::unique_ptr<T>(ptr.release()->template as<T>());
    assert(result);
    return result;
}

} // anonymous namespace

Simplifier::Simplifier(Tree &tree) : typeCalculator_(tree), returnType_(nullptr) {
}

std::unique_ptr<CompilationUnit> Simplifier::simplify(std::unique_ptr<CompilationUnit> node) {
    node->declarations() = simplify(std::move(node->declarations()));
    return node;
}

std::unique_ptr<Declaration> Simplifier::simplify(std::unique_ptr<Declaration> node) {
    switch (node->declarationKind()) {
        case Declaration::FUNCTION_DECLARATION:
            return node;
        case Declaration::FUNCTION_DEFINITION:
            return simplify(as<FunctionDefinition>(std::move(node)));
        case Declaration::LABEL_DECLARATION:
            return simplify(as<LabelDeclaration>(std::move(node)));
        case Declaration::MEMBER_DECLARATION:
            return node;
        case Declaration::STRUCT_TYPE_DECLARATION:
            return node;
        case Declaration::VARIABLE_DECLARATION:
            return simplify(as<VariableDeclaration>(std::move(node)));
    }
    unreachable();
}

namespace {

/**
 * \return True if the code after the statement does not run after it.
 */
bool leaves(const Statement *node) {
    switch (node->statementKind()) {
        case Statement::BREAK:
        case Statement::CONTINUE:
        case Statement::GOTO:
        case Statement::RETURN:
            return true;
        case Statement::BLOCK: {
            const auto &statements = node->as<Block>()->statements();
            return !statements.empty() && leaves(statements.back());
        }
        case Statement::IF: {
            const auto *branch = node->as<If>();
            return branch->elseStatement() && leaves(branch->thenStatement()) && leaves(branch->elseStatement());
        }
        default:
            return false;
    }
}

/**
 * Forgets the jumps in code that is about to be removed.
 */
void releaseLabels(TreeNode *node) {
    if (auto *expression = node->as<Expression>()) {
        if (auto *label = expression->as<LabelIdentifier>()) label->declaration()->incReferenceCount(-1);
    }
    node->callOnChildren([](TreeNode *child) { releaseLabels(child); });
}

/**
 * \return The label to which a goto jumps, or nullptr.
 */
const LabelDeclaration *getJumpLabel(const Statement *node) {
    const auto *jump = node->as<Goto>();
    const auto *label = jump ? jump->destination()->as<LabelIdentifier>() : nullptr;
    return label ? label->declaration() : nullptr;
}

/**
 * Moves code that only one goto leads to, and that leads nowhere else, to the
 * place of the goto.
 */
class TailMover {
    enum {
        MAX_DEPTH = 12 ///< The nesting must not get deeper than that.
    };

    /**
     * The loop or switch that a break and a continue refer to.
     */
    struct Context {
        const Statement *breakTarget;
        const Statement *continueTarget;
        int depth;

        Context(): breakTarget(nullptr), continueTarget(nullptr), depth(0) {}

        bool operator==(const Context &that) const {
            return breakTarget == that.breakTarget && continueTarget == that.continueTarget;
        }
    };

    /**
     * Code after a label.
     */
    struct Tail {
        Block *place; ///< An empty block at the old place.
        std::vector<std::unique_ptr<Statement>> statements;
    };

    bool sameContext_; ///< Whether to move code only within the same loop.
    const Block *function_; ///< The body of the function.
    boost::unordered_map<const LabelDeclaration *, Context> jumps_;
    boost::unordered_map<const LabelDeclaration *, Tail> tails_;

public:
    explicit TailMover(bool sameContext): sameContext_(sameContext), function_(nullptr) {}

    bool move(Block *function) {
        function_ = function;
        findJumps(function, Context());
        findTails(function, Context());
        if (tails_.empty()) return false;
        const bool result = replaceJumps(function, 0);
        foreach (auto &labelAndTail, tails_) {
            labelAndTail.second.place->statements() = std::move(labelAndTail.second.statements);
        }
        return result;
    }

private:
    /**
     * Calls a function for all direct substatements.
     */
    template<class Function>
    static void forEachChild(Statement *node, Context context, Function function) {
        if (auto *block = node->as<Block>()) {
            foreach (auto &statement, block->statements()) function(statement, context);
            return;
        }
        ++context.depth;
        if (auto *branch = node->as<If>()) {
            function(branch->thenStatement(), context);
            if (branch->elseStatement()) function(branch->elseStatement(), context);
        } else if (auto *loop = node->as<While>()) {
            context.breakTarget = context.continueTarget = node;
            function(loop->body(), context);
        } else if (auto *loop = node->as<DoWhile>()) {
            context.breakTarget = context.continueTarget = node;
            function(loop->body(), context);
        } else if (auto *witch = node->as<Switch>()) {
            context.breakTarget = node;
            function(witch->body(), context);
        }
    }

    void findJumps(Statement *node, const Context &context) {
        if (const auto *label = getJumpLabel(node)) jumps_[label] = context;
        forEachChild(node, context, [this](std::unique_ptr<Statement> &child, const Context &childContext) {
            findJumps(child.get(), childContext);
        });
    }

    /**
     * \return Whether the statement has the same meaning at another place.
     *
     * \param context The innermost loop or switch inside of the code to move.
     * \param depth   The nesting depth of the code.
     */
    static bool isMovable(Statement *node, const Context &context, int &depth) {
        depth = std::max(depth, context.depth);
        switch (node->statementKind()) {
            case Statement::LABEL_STATEMENT:
                return false;
            case Statement::CASE_LABEL:
            case Statement::DEFAULT_LABEL:
                return context.breakTarget && context.breakTarget->is<Switch>();
            case Statement::BREAK:
                return context.breakTarget != nullptr;
            case Statement::CONTINUE:
                return context.continueTarget != nullptr;
            default:
                break;
        }
        bool result = true;
        forEachChild(node, context, [&](std::unique_ptr<Statement> &child, const Context &childContext) {
            result = result && isMovable(child.get(), childContext, depth);
        });
        return result;
    }

    void findTails(Statement *node, const Context &context) {
        forEachChild(node, context, [this](std::unique_ptr<Statement> &child, const Context &childContext) {
            findTails(child.get(), childContext);
        });

        auto *block = node->as<Block>();
        // The variables of the function are visible everywhere.
        if (!block || (!block->declarations().empty() && block != function_)) return;
        auto &statements = block->statements();
        for (std::size_t i = 1; i + 1 < statements.size(); ++i) {
            const auto *label = statements[i]->as<LabelStatement>();
            if (!label || label->identifier()->declaration()->referenceCount() != 1 || !leaves(statements[i - 1].get())) continue;
            const auto jump = jumps_.find(label->identifier()->declaration());
            if (jump == jumps_.end() || (sameContext_ && !(jump->second == context))) continue;

            // Within the same loop, every break and continue is all right.
            Context inner;
            if (sameContext_) inner.breakTarget = inner.continueTarget = block;
            std::size_t end = i + 1;
            int depth = 0;
            while (end < statements.size() && !statements[end]->is<CaseLabel>() && !statements[end]->is<DefaultLabel>() &&
                   isMovable(statements[end].get(), inner, depth)) {
                if (leaves(statements[end++].get())) break;
            }
            if (end == i + 1 || !leaves(statements[end - 1].get()) || jump->second.depth + depth > MAX_DEPTH) continue;

            auto &tail = tails_[label->identifier()->declaration()];
            std::move(statements.begin() + i + 1, statements.begin() + end, std::back_inserter(tail.statements));
            statements.erase(statements.begin() + i + 2, statements.begin() + end);
            auto place = std::make_unique<Block>();
            tail.place = place.get();
            statements[i + 1] = std::move(place);
        }
    }

    bool replaceJumps(Statement *node, int nesting) {
        bool result = false;
        Context context;
        context.depth = nesting;
        forEachChild(node, context, [&](std::unique_ptr<Statement> &child, const Context &childContext) {
            const auto tail = childContext.depth < MAX_DEPTH ? tails_.find(getJumpLabel(child.get())) : tails_.end();
            if (tail != tails_.end()) {
                releaseLabels(child.get());
                auto block = std::make_unique<Block>();
                block->statements() = std::move(tail->second.statements);
                tails_.erase(tail);
                child = std::move(block);
                result = true;
            }
            result |= replaceJumps(child.get(), childContext.depth);
        });
        return result;
    }
};

/**
 * Replaces "else { if }" by "else if".
 */
void removeElseBlocks(TreeNode *node) {
    if (auto *statement = node->as<Statement>()) {
        if (auto *branch = statement->as<If>()) {
            auto *block = branch->elseStatement() ? branch->elseStatement()->as<Block>() : nullptr;
            if (block && block->declarations().empty() && block->statements().size() == 1 &&
                block->statements().front()->is<If>()) {
                auto next = std::move(block->statements().front());
                branch->elseStatement() = std::move(next);
            }
        }
        node->callOnChildren([](TreeNode *child) { removeElseBlocks(child); });
    }
}

} // anonymous namespace

std::unique_ptr<FunctionDefinition> Simplifier::simplify(std::unique_ptr<FunctionDefinition> node) {
    returnType_ = node->type()->returnType();
    node->block() = simplify(std::move(node->block()));
    do {
        while (simplifyFlow(node->block().get())) {}
    } while (TailMover(true).move(node->block().get()) || TailMover(false).move(node->block().get()));
    removeElseBlocks(node->block().get());
    node->labels() = simplify(std::move(node->labels()));
    return node;
}

std::unique_ptr<LabelDeclaration> Simplifier::simplify(std::unique_ptr<LabelDeclaration> node) {
    return node;
}

std::unique_ptr<VariableDeclaration> Simplifier::simplify(std::unique_ptr<VariableDeclaration> node) {
    if (node->initialValue()) {
        node->initialValue() = simplify(std::move(node->initialValue()));
    }
    return node;
}

std::unique_ptr<Expression> Simplifier::simplify(std::unique_ptr<Expression> node) {
    switch (node->expressionKind()) {
        case Expression::BINARY_OPERATOR:
            return simplify(as<BinaryOperator>(std::move(node)));
        case Expression::CALL_OPERATOR:
            return simplify(as<CallOperator>(std::move(node)));
        case Expression::FUNCTION_IDENTIFIER:
            return node;
        case Expression::INTEGER_CONSTANT:
        case Expression::FLOATING_CONSTANT:
            return node;
        case Expression::LABEL_IDENTIFIER:
            return node;
        case Expression::MEMBER_ACCESS_OPERATOR:
            return simplify(as<MemberAccessOperator>(std::move(node)));
        case Expression::STRING:
            return node;
        case Expression::TYPECAST:
            return simplify(as<Typecast>(std::move(node)));
        case Expression::UNARY_OPERATOR:
            return simplify(as<UnaryOperator>(std::move(node)));
        case Expression::VARIABLE_IDENTIFIER:
            return node;
        case Expression::UNDECLARED_IDENTIFIER:
            return node;
        case Expression::INITIALIZER_LIST:
            foreach (auto &element, node->as<InitializerList>()->elements()) {
                element = simplify(std::move(element));
            }
            return node;
    }
    unreachable();
}

std::unique_ptr<Expression> Simplifier::simplify(std::unique_ptr<BinaryOperator> node) {
    node->left() = simplify(std::move(node->left()));
    node->right() = simplify(std::move(node->right()));

    /* Remove typecasts of operands if this won't change anything. */
    switch (node->operatorKind()) {
        case BinaryOperator::ADD:
        case BinaryOperator::SUB:
        case BinaryOperator::MUL:
        case BinaryOperator::DIV:
        case BinaryOperator::REM: {
            // The usual conversion to a wider type extends the operand
            // according to its own sign, not to the sign of the cast.
            auto keepsValue = [&](const Typecast *typecast) {
                const auto *from = typeCalculator_.getType(typecast->operand())->as<IntegerType>();
                const auto *to = typecast->type()->as<IntegerType>();
                return !from || !to || to->size() >= typeCalculator_.getType(node.get())->size() ||
                       from->isSigned() == to->isSigned() || (from->isUnsigned() && from->size() < to->size());
            };
            auto rewrite = [&](std::unique_ptr<Expression> &left, std::unique_ptr<Expression> &right) {
                if (auto typecast = left->as<Typecast>()) {
                    if (typecast->type()->size() >= typeCalculator_.getType(typecast->operand().get())->size() &&
                        keepsValue(typecast)) {
                        if (typeCalculator_.getType(node.get()) ==
                            typeCalculator_.getBinaryOperatorType(node->operatorKind(), typecast->operand().get(),
                                                                  right.get())) {
                            left = std::move(typecast->operand());
                        }
                    }
                }
            };
            rewrite(node->right(), node->left());
            rewrite(node->left(), node->right());
            break;
        }
        case BinaryOperator::BITWISE_AND: case BinaryOperator::BITWISE_OR: case BinaryOperator::BITWISE_XOR:
        case BinaryOperator::EQ: case BinaryOperator::NEQ: case BinaryOperator::LT: case BinaryOperator::LEQ:
        case BinaryOperator::GT: case BinaryOperator::GEQ: {
            // A constant needs no cast if the other operand converts it.
            auto rewrite = [&](std::unique_ptr<Expression> &constant, const std::unique_ptr<Expression> &other) {
                auto typecast = constant->as<Typecast>();
                if (!typecast || !typecast->type()->isInteger() || !typecast->operand()->is<IntegerConstant>()) return;
                auto type = typeCalculator_.getType(other.get());
                if (type->isInteger() && typeCalculator_.tree().usualArithmeticConversion(type, typecast->type()) ==
                    typeCalculator_.tree().usualArithmeticConversion(type, typeCalculator_.getType(typecast->operand().get()))) {
                    constant = std::move(typecast->operand());
                }
            };
            rewrite(node->right(), node->left());
            rewrite(node->left(), node->right());
            break;
        }
        case BinaryOperator::SHL: case BinaryOperator::SHR: {
            // Only the left operand selects the type of a shift.
            auto typecast = node->right()->as<Typecast>();
            if (typecast && typecast->type()->isInteger() && typecast->operand()->is<IntegerConstant>()) {
                node->right() = std::move(typecast->operand());
            }
            break;
        }
        default:
            break;
    }

    /* Rewrite computing of member address. */
    if (node->operatorKind() == BinaryOperator::ADD) {
        auto rewrite = [&](Expression *left, Expression *right) -> std::unique_ptr<Expression> {
            if (auto typecast = left->as<Typecast>()) {
                if (typecast->type()->isInteger() &&
                    typecast->type()->size() == typeCalculator_.getType(typecast->operand().get())->size()) {
                    if (auto pointerType = typeCalculator_.getType(typecast->operand().get())->as<PointerType>()) {
                        if (auto structType = pointerType->pointeeType()->as<StructType>()) {
                            if (auto constant = right->as<IntegerConstant>()) {
                                if (const MemberDeclaration *member =
                                        structType->getMember(constant->value().value() * CHAR_BIT)) {
                                    return simplify(std::make_unique<UnaryOperator>(
                                        UnaryOperator::REFERENCE,
                                        std::make_unique<MemberAccessOperator>(
                                            MemberAccessOperator::ARROW, std::move(typecast->operand()), member)));
                                }
                            }
                        }
                    }
                }
            }
            return nullptr;
        };
        if (auto result = rewrite(node->left().get(), node->right().get())) {
            return result;
        }
        if (auto result = rewrite(node->right().get(), node->left().get())) {
            return result;
        }
    }

    /*
     * Handling pointer arithmetic:
     *
     * rdi2 = (int32_t*)((int64_t)rdi2 + 4); -> rdi2 = (int32_t*)(int64_t)(rdi2 + 1);
     */

    auto rewritePointerArithmetic = [&](Expression *left, Expression *right) -> std::unique_ptr<BinaryOperator> {
        if (auto typecast = left->as<Typecast>()) {
            if (typecast->type()->isInteger() &&
                typecast->type()->size() == typeCalculator_.getType(typecast->operand().get())->size()) {
                if (auto pointerType = typeCalculator_.getType(typecast->operand().get())->as<PointerType>()) {
                    // A scaled register offset is already in bytes. Recover
                    // the index only if scaling was done at pointer width
                    // and matches exactly one element of the inferred type.
                    auto offset = right;
                    if (auto cast = offset->as<Typecast>()) {
                        if (cast->type()->isInteger() && cast->type()->size() == pointerType->size() &&
                            typeCalculator_.getType(cast->operand().get())->size() == pointerType->size()) {
                            offset = cast->operand().get();
                        }
                    }
                    auto shift = offset->as<BinaryOperator>();
                    if (shift && shift->operatorKind() == BinaryOperator::SHL &&
                        pointerType->pointeeType()->isArithmetic() &&
                        typeCalculator_.getType(shift->left().get())->size() == pointerType->size()) {
                        auto bits = shift->right()->as<IntegerConstant>();
                        if (bits && bits->value().value() > 0 && bits->value().value() <= 3 &&
                            pointerType->pointeeType()->size() == (CHAR_BIT << bits->value().value())) {
                            auto index = std::move(shift->left());
                            if (auto cast = index->as<Typecast>()) {
                                auto original = typeCalculator_.getType(cast->operand().get());
                                if (original->isInteger() && original->size() == pointerType->size()) {
                                    index = std::move(cast->operand());
                                }
                            }
                            return std::make_unique<BinaryOperator>(
                                node->operatorKind(), std::move(typecast->operand()), std::move(index));
                        }
                    }
                    if (pointerType->pointeeType()->size() != 0 && pointerType->pointeeType()->size() % CHAR_BIT == 0) {
                        if (auto quotient = divide(right, pointerType->pointeeType()->size() / CHAR_BIT)) {
                            return std::make_unique<BinaryOperator>(
                                node->operatorKind(), std::move(typecast->operand()), std::move(quotient));
                        }
                    }
                }
            }
        }
        return nullptr;
    };

    switch (node->operatorKind()) {
        case BinaryOperator::ADD:
            if (auto result = rewritePointerArithmetic(node->left().get(), node->right().get())) {
                return simplify(std::move(result));
            }
            if (auto result = rewritePointerArithmetic(node->right().get(), node->left().get())) {
                return simplify(std::move(result));
            }
            break;
        case BinaryOperator::SUB:
            if (auto result = rewritePointerArithmetic(node->left().get(), node->right().get())) {
                return simplify(std::move(result));
            }
            break;
        default:
            break;
    }

    /*
     * Handle mathematical identities.
     */
    switch (node->operatorKind()) {
        case BinaryOperator::ADD: {
            if (isZero(node->left().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->right())));
            }
            if (isZero(node->right().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->left())));
            }
            break;
        }
        case BinaryOperator::SUB: {
            if (isZero(node->right().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->left())));
            }
            if (isZero(node->left().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<UnaryOperator>(
                    UnaryOperator::NEGATION,
                    std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->right()))));
            }
            break;
        }
        case BinaryOperator::MUL: {
            if (isOne(node->left().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->right())));
            }
            if (isOne(node->right().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->left())));
            }
            break;
        }
        case BinaryOperator::SHL:
        case BinaryOperator::SHR: {
            // Thumb compilers often lower x == y to (clz(x - y) >> 5).
            // Only a zero argument can have as many leading zeros as bits.
            if (node->operatorKind() == BinaryOperator::SHR) {
                auto amount = node->right()->as<IntegerConstant>();
                // High-half extracts must multiply at full width. A 64-bit
                // IR constant can print as a plain 32-bit literal, which
                // otherwise makes (word * literal) >> 32 undefined in C++.
                auto product = node->left()->as<BinaryOperator>();
                if (amount && product && product->operatorKind() == BinaryOperator::MUL) {
                    auto wide = typeCalculator_.getType(product)->as<IntegerType>();
                    auto widen = [&](std::unique_ptr<Expression> &factor, const Expression *other) {
                        auto input = typeCalculator_.getType(factor.get())->as<IntegerType>();
                        if (wide && input && other->is<IntegerConstant>() && input->size() < wide->size() &&
                            amount->value().value() >= static_cast<ConstantValue>(input->size())) {
                            factor = std::make_unique<Typecast>(Typecast::STATIC_CAST, wide, std::move(factor));
                        }
                    };
                    widen(product->left(), product->right().get());
                    widen(product->right(), product->left().get());
                }
                auto cast = node->left()->as<Typecast>();
                auto call = cast ? cast->operand()->as<CallOperator>() : nullptr;
                auto name = call ? call->callee()->as<UndeclaredIdentifier>() : nullptr;
                if (amount && name && name->name() == QLatin1String("std::countl_zero") &&
                    call->arguments().size() == 1) {
                    auto &argument = call->arguments()[0];
                    auto word = typeCalculator_.getType(argument.get())->as<IntegerType>();
                    if (word && word->isUnsigned() &&
                        ((word->size() == 32 && amount->value().value() == 5) ||
                         (word->size() == 64 && amount->value().value() == 6))) {
                        auto value = argument.get();
                        if (auto conversion = value->as<Typecast>()) {
                            auto source = typeCalculator_.getType(conversion->operand().get());
                            if (source->isInteger() && source->size() == word->size()) value = conversion->operand().get();
                        }
                        auto difference = value->as<BinaryOperator>();
                        if (difference && difference->operatorKind() == BinaryOperator::SUB &&
                            typeCalculator_.getType(difference->left().get())->size() == word->size() &&
                            typeCalculator_.getType(difference->right().get())->size() == word->size()) {
                            return std::make_unique<BinaryOperator>(BinaryOperator::EQ,
                                std::move(difference->left()), std::move(difference->right()));
                        }
                        return std::make_unique<BinaryOperator>(BinaryOperator::EQ,
                            std::move(argument), std::make_unique<IntegerConstant>(0, word));
                    }
                }
            }
            if (isZero(node->right().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->left())));
            }
            break;
        }
        case BinaryOperator::BITWISE_AND: {
            auto mask = node->right()->as<IntegerConstant>();
            auto result = typeCalculator_.getType(node.get())->as<IntegerType>();
            if (mask && result && result->isUnsigned() && result == typeCalculator_.getType(node->left().get()) &&
                mask->value().size() == result->size() && mask->value().signedValue() == -1) {
                return std::move(node->left());
            }
            // A compiler mask and a hardware shift-count mask can coincide.
            // Only drop an identical constant of the same type.
            auto inner = node->left()->as<BinaryOperator>();
            if (inner && mask && inner->operatorKind() == BinaryOperator::BITWISE_AND) {
                auto previous = inner->right()->as<IntegerConstant>();
                if (previous && previous->type() == mask->type() &&
                    previous->value().value() == mask->value().value() &&
                    typeCalculator_.getType(inner) == typeCalculator_.getType(node.get())) {
                    return std::move(node->left());
                }
            }
            break;
        }
        case BinaryOperator::BITWISE_OR:
        case BinaryOperator::BITWISE_XOR:
        case BinaryOperator::LOGICAL_OR: {
            if (isZero(node->left().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->right())));
            }
            if (isZero(node->right().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->left())));
            }
            break;
        }
        case BinaryOperator::LOGICAL_AND: {
            if (isOne(node->right().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->left())));
            }
            if (isOne(node->left().get())) {
                auto type = typeCalculator_.getType(node.get());
                return simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, type, std::move(node->right())));
            }
            break;
        }
    }

    /* Simplifying boolean subexpressions. */
    switch (node->operatorKind()) {
        case BinaryOperator::LOGICAL_OR:
        case BinaryOperator::LOGICAL_AND: {
            node->left() = simplifyBooleanExpression(std::move(node->left()));
            node->right() = simplifyBooleanExpression(std::move(node->right()));
            break;
        }
    }

    // Both (-n) + x and x + (-n) simplify to x - n. Only addition
    // commutes. The most negative signed value has no positive counterpart.
    const bool add = node->operatorKind() == BinaryOperator::ADD;
    if (add || node->operatorKind() == BinaryOperator::SUB) {
        auto canNegate = [](const IntegerConstant *value) {
            return value && value->type()->isSigned() && value->value().size() > 1 &&
                   value->value().signedValue() < 0 && value->value().absoluteValue() != value->value().value();
        };
        if (add && canNegate(node->left()->as<IntegerConstant>())) {
            std::swap(node->left(), node->right());
        }
        auto constant = node->right()->as<IntegerConstant>();
        if (canNegate(constant)) {
            // A shorter literal can have a narrower type: with an int x,
            // x + 0xffffffff00000001 has 64 bits, but x - 0xffffffff has 32.
            const auto *otherType = typeCalculator_.getType(node->left().get());
            auto getSize = [&]() {
                return typeCalculator_.tree().usualArithmeticConversion(otherType, typeCalculator_.getType(constant))->size();
            };
            const auto original = constant->value();
            const auto size = otherType->isInteger() ? getSize() : 0;
            constant->setValue(SizedValue(original.size(), constant->value().absoluteValue()));
            if (otherType->isInteger() && getSize() != size) {
                constant->setValue(original);
            } else {
                node->setOperatorKind(add ? BinaryOperator::SUB : BinaryOperator::ADD);
            }
        }
    }

    /*
     * Handling increments and decrements.
     *
     * x = x + 1; -> ++x;
     * x = x - 1; -> --x;
     */
    if (node->operatorKind() == BinaryOperator::ASSIGN) {
        /*
         * if the right hand side is a cast to the type of
         * the left hand side, check to see if the right hand side expression
         * will automatically be upgraded to the type of the left hand side
         * only works for integer types.
         */
        node->right() = removeConversion(typeCalculator_.getType(node->left().get()), std::move(node->right()));

        // Write a number with its own type instead of converting it.
        auto *value = node->right().get();
        if (auto *typecast = value->as<Typecast>()) {
            if (typecast->type()->isPointer()) value = typecast->operand().get();
        }
        if (auto *conversion = value->as<CallOperator>()) {
            const auto *name = conversion->callee()->as<UndeclaredIdentifier>();
            if (name && conversion->arguments().size() == 1 && name->name().startsWith(QLatin1String("std::bit_cast<"))) {
                const auto *type = typeCalculator_.getType(conversion->arguments()[0].get());
                if (type->isFloat() && type->size() == typeCalculator_.getType(node->left().get())->size()) {
                    if (auto left = convertAccess(type, node->left())) {
                        node->left() = std::move(left);
                        auto argument = std::move(conversion->arguments()[0]);
                        node->right() = std::move(argument);
                    }
                }
            }
        }
        if (VariableIdentifier *leftIdent = node->left()->as<VariableIdentifier>()) {
            if (BinaryOperator *binary = node->right()->as<BinaryOperator>()) {

                auto rewrite = [&](const Expression *left, const Expression *right) -> std::unique_ptr<Expression> {
                    if (auto rightIdent = left->as<VariableIdentifier>()) {
                        if (leftIdent->declaration() == rightIdent->declaration()) {
                            if (auto constant = right->as<IntegerConstant>()) {
                                if (constant->value().value() == 1) {
                                    return std::make_unique<UnaryOperator>(binary->operatorKind() == BinaryOperator::ADD
                                                                               ? UnaryOperator::PREFIX_INCREMENT
                                                                               : UnaryOperator::PREFIX_DECREMENT,
                                                                           std::move(node->left()));
                                } else if (constant->value().signedValue() == -1) {
                                    return std::make_unique<UnaryOperator>(binary->operatorKind() == BinaryOperator::ADD
                                                                               ? UnaryOperator::PREFIX_DECREMENT
                                                                               : UnaryOperator::PREFIX_INCREMENT,
                                                                           std::move(node->left()));
                                }
                            }
                        }
                    }
                    return nullptr;
                };
                if (binary->operatorKind() == BinaryOperator::ADD) {
                    if (auto result = rewrite(binary->left().get(), binary->right().get())) {
                        return result;
                    }
                    if (auto result = rewrite(binary->right().get(), binary->left().get())) {
                        return result;
                    }
                } else if (binary->operatorKind() == BinaryOperator::SUB) {
                    if (auto result = rewrite(binary->left().get(), binary->right().get())) {
                        return result;
                    }
                }
            }
        }
    }

    return node;
}

std::unique_ptr<Expression> Simplifier::simplify(std::unique_ptr<CallOperator> node) {
    node->callee() = simplify(std::move(node->callee()));
    node->arguments() = simplify(std::move(node->arguments()));
    // RBIT followed by CLZ counts trailing zeroes, including a zero input.
    // Fold only a direct composition, preserving the width selected by RBIT.
    auto outer = node->callee()->as<UndeclaredIdentifier>();
    // Cancel an exact round trip through a stack slot. The original and
    // final types must agree, including the precision and signedness.
    if (outer && node->arguments().size() == 1 && QString(outer->name()).startsWith(QLatin1String("std::bit_cast<"))) {
        const auto *type = typeCalculator_.getType(node.get());
        auto *converted = node->arguments()[0]->as<Typecast>();
        if (converted && converted->type()->isInteger() && converted->type()->size() == type->size()) {
            const auto *constant = converted->operand()->as<IntegerConstant>();
            if (constant && type->isFloat() && constant->value().size() == type->size()) {
                return std::make_unique<FloatingConstant>(constant->value(), type->as<FloatType>());
            }
        }
        if (auto literal = node->arguments()[0]->as<FloatingConstant>()) {
            if (type->isInteger() && type->size() == literal->bits().size()) {
                return std::make_unique<IntegerConstant>(literal->bits(), type->as<IntegerType>());
            }
        } else if (auto constant = node->arguments()[0]->as<IntegerConstant>()) {
            if (type->isFloat() && type->size() == constant->value().size()) {
                return std::make_unique<FloatingConstant>(constant->value(), type->as<FloatType>());
            }
        }
        // Read the memory with the right type instead of converting the value.
        auto *access = node->arguments()[0]->as<Typecast>();
        if (type->isFloat() && access && typeCalculator_.getType(access->operand().get())->size() == type->size()) {
            if (auto result = convertAccess(type, access->operand())) return result;
        }
        if (auto result = convertAccess(type, node->arguments()[0])) return result;
        auto nested = node->arguments()[0]->as<CallOperator>();
        auto inner = nested ? nested->callee()->as<UndeclaredIdentifier>() : nullptr;
        if (inner && nested->arguments().size() == 1 && QString(inner->name()).startsWith(QLatin1String("std::bit_cast<")) &&
            typeCalculator_.getType(node.get()) == typeCalculator_.getType(nested->arguments()[0].get())) {
            return std::move(nested->arguments()[0]);
        }
    }
    if (outer && outer->name() == QLatin1String("std::countl_zero") && node->arguments().size() == 1) {
        auto reverse = node->arguments()[0]->as<CallOperator>();
        auto inner = reverse ? reverse->callee()->as<UndeclaredIdentifier>() : nullptr;
        if (inner && reverse->arguments().size() == 1 &&
            (inner->name() == QLatin1String("__builtin_bitreverse32") ||
             inner->name() == QLatin1String("__builtin_bitreverse64"))) {
            auto word = typeCalculator_.getType(reverse);
            auto argument = std::make_unique<Typecast>(Typecast::STATIC_CAST, word, std::move(reverse->arguments()[0]));
            node->callee() = std::make_unique<UndeclaredIdentifier>(QLatin1String("std::countr_zero"),
                std::make_unique<FunctionPointerType>(typeCalculator_.tree().pointerSize(), typeCalculator_.getType(node.get())));
            node->arguments()[0] = simplify(std::move(argument));
        }
    }
    return node;
}

std::unique_ptr<MemberAccessOperator> Simplifier::simplify(std::unique_ptr<MemberAccessOperator> node) {
    node->compound() = simplify(std::move(node->compound()));
    // (&x)->y is x.y.
    auto *reference = node->compound()->as<UnaryOperator>();
    if (reference && node->accessKind() == MemberAccessOperator::ARROW && reference->operatorKind() == UnaryOperator::REFERENCE) {
        return std::make_unique<MemberAccessOperator>(MemberAccessOperator::DOT, std::move(reference->operand()), node->member());
    }
    return node;
}

std::unique_ptr<Expression> Simplifier::simplify(std::unique_ptr<Typecast> node) {
    node->operand() = simplify(std::move(node->operand()));

    // Narrow a wider register to an unsigned word before doing word
    // arithmetic. This also keeps negation of the sign bit well defined.
    auto target = node->type()->as<IntegerType>();
    if (target && target->isUnsigned() && target->size() >= typeCalculator_.tree().intSize()) {
        auto narrowUnsigned = [&](std::unique_ptr<Expression> &operand) {
            auto narrow = operand->as<Typecast>();
            if (!narrow || !narrow->type()->isInteger() || narrow->type()->size() != target->size()) return;
            auto original = typeCalculator_.getType(narrow->operand().get());
            if (original->isInteger() && original->size() > target->size()) {
                operand = std::make_unique<Typecast>(Typecast::STATIC_CAST, target, std::move(narrow->operand()));
            }
        };
        if (auto binary = node->operand()->as<BinaryOperator>()) {
            auto source = typeCalculator_.getType(binary)->as<IntegerType>();
            auto right = typeCalculator_.getType(binary->right().get());
            if (source && source->isSigned() && source->size() == target->size() &&
                right->isInteger() && right->size() <= target->size() &&
                (binary->operatorKind() == BinaryOperator::ADD || binary->operatorKind() == BinaryOperator::SUB ||
                 binary->operatorKind() == BinaryOperator::MUL)) {
                narrowUnsigned(binary->left());
                if (binary->operatorKind() == BinaryOperator::SUB) {
                    // A multiply-subtract following a word divide also
                    // needs modular arithmetic inside the product.
                    auto product = binary->right()->as<BinaryOperator>();
                    if (product && product->operatorKind() == BinaryOperator::MUL && right == source) {
                        narrowUnsigned(product->left());
                        narrowUnsigned(product->right());
                    }
                }
                // Registers wrap around, but signed arithmetic must not
                // overflow. Convert the operands instead of the result.
                if (typeCalculator_.getType(binary->left().get())->isInteger()) {
                    auto convert = [&](std::unique_ptr<Expression> &operand) {
                        operand = simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, target, std::move(operand)));
                    };
                    const bool constant = binary->left()->is<IntegerConstant>();
                    if (!constant) convert(binary->left());
                    if (constant || binary->right()->is<BinaryOperator>()) convert(binary->right());
                    return std::move(node->operand());
                }
            }
        } else if (auto unary = node->operand()->as<UnaryOperator>()) {
            const auto *source = typeCalculator_.getType(unary)->as<IntegerType>();
            if (unary->operatorKind() == UnaryOperator::NEGATION && source && source->isSigned() &&
                source->size() == target->size()) {
                // The smallest signed number has no negative counterpart.
                unary->operand() = simplify(std::make_unique<Typecast>(Typecast::STATIC_CAST, target, std::move(unary->operand())));
                return std::move(node->operand());
            }
        }
    }

    /*
     * reinterpret_cast<int16_t>(*reinterpret_cast<uint16_t*>(&edi2))
     * will become *reinterpret_cast<int16_t*>(&edi2)
     */
    if (node->operand()->is<UnaryOperator>() &&
        node->operand()->as<UnaryOperator>()->operatorKind() == UnaryOperator::DEREFERENCE &&
        node->type()->isInteger()) {
        auto deref = node->operand()->as<UnaryOperator>();
        if (auto innerCast = deref->operand()->as<Typecast>()) {
            if (innerCast->type()->isPointer() && !node->type()->isPointer()) {
                auto ptrType = innerCast->type()->as<PointerType>();
                assert(ptrType);
                if (ptrType->pointeeType()->size() == node->type()->size() && ptrType->pointeeType()->isInteger()) {
                    deref->operand() = std::make_unique<Typecast>(
                        Typecast::REINTERPRET_CAST,
                        typeCalculator_.tree().makePointerType(innerCast->type()->size(), node->type()),
                        std::move(innerCast->operand()));
                    return simplify(std::move(node->operand()));
                }
            }
        }
    }
    /* An array is converted to a pointer to its first element implicitly. */
    if (auto pointerType = node->type()->as<PointerType>()) {
        auto operandType = typeCalculator_.getType(node->operand().get())->as<PointerType>();
        if (operandType && operandType->is<ArrayType>() && operandType->pointeeType() == pointerType->pointeeType()) {
            return std::move(node->operand());
        }
    }
    /* Convert cast of pointer to a structure to a cast of pointer to its first field. */
    if (node->type()->isPointer() && !node->type()->isStructurePointer()) {
        if (auto pointerType = typeCalculator_.getType(node->operand().get())->as<PointerType>()) {
            if (const StructType *structType = pointerType->pointeeType()->as<StructType>()) {
                const auto *member = structType->getMember(0);
                const auto *reference = node->operand()->as<UnaryOperator>();
                const auto *target = node->type()->as<PointerType>()->pointeeType();
                if (member && reference && reference->operatorKind() == UnaryOperator::REFERENCE) {
                    // The address of the first member of a variable is no better
                    // than the address of the variable, unless it has the right type.
                    if (member->type() == target) {
                        return std::make_unique<UnaryOperator>(UnaryOperator::REFERENCE,
                            std::make_unique<MemberAccessOperator>(MemberAccessOperator::DOT,
                                std::move(node->operand()->as<UnaryOperator>()->operand()), member));
                    }
                } else if (member) {
                    node->operand() = std::make_unique<UnaryOperator>(
                        UnaryOperator::REFERENCE,
                        std::make_unique<MemberAccessOperator>(MemberAccessOperator::ARROW,
                                                               std::move(node->operand()), member));
                }
            }
        }
    }

    /*
     * (int32_t*)(int64_t)expr -> (int32_t*)expr
     */
    if (node->type()->isScalar()) {
        if (auto typecast = node->operand()->as<Typecast>()) {
            auto operandType = typeCalculator_.getType(typecast->operand().get());

            // Same-size integer conversions still select the sign of a
            // subsequent conversion to floating point (SCVTF vs UCVTF).
            if (!node->type()->isFloat() && !typecast->type()->isFloat() && !operandType->isFloat() &&
                typecast->type()->isScalar() &&
                operandType->isScalar() &&
                node->type()->size() == typecast->type()->size() &&
                typecast->type()->size() == operandType->size())
            {
                node->operand() = std::move(typecast->operand());
            }
        }
    }

    // Bits that the first of two conversions adds or keeps for nothing.
    if (target && target->size() > 1) {
        while (auto inner = node->operand()->as<Typecast>()) {
            const auto *middle = inner->type()->as<IntegerType>();
            const auto *source = typeCalculator_.getType(inner->operand().get())->as<IntegerType>();
            if (!middle || !source || middle->size() == 1) break;
            const bool sameExtension = source->size() <= middle->size() &&
                (source->isUnsigned() ? source->size() < middle->size() || middle->isUnsigned() : middle->isSigned());
            if (middle->size() < target->size() && !sameExtension) break;
            node->operand() = std::move(inner->operand());
        }
    }

    // Select the sign of a constant in its spelling.
    if (target && target->size() > 1) {
        auto constant = node->operand()->as<IntegerConstant>();
        if (constant && constant->type()->size() == target->size()) {
            auto result = std::make_unique<IntegerConstant>(constant->value(), target);
            if (constant->term()) result->setTerm(constant->term());
            if (target->isSigned()) result->spellSign();
            // Narrow operands are promoted to int, like the literal itself.
            if (target->size() < typeCalculator_.tree().intSize() || typeCalculator_.getType(result.get()) == target) {
                return result;
            }
            node->operand() = std::move(result);
        }
    }

    const auto *operandType = typeCalculator_.getType(node->operand().get());
    // Comparisons already produce zero or one in C++. A zero extension
    // should not introduce an intermediate, nonstandard uint1_t cast.
    if (node->type() == operandType ||
        (node->type() == typeCalculator_.tree().makeIntegerType(1, true) &&
         operandType->isInteger() && operandType->size() == 1 && node->operand()->is<BinaryOperator>())) {
        return std::move(node->operand());
    }
    if (node->castKind() == Typecast::REINTERPRET_CAST && node->type()->isInteger() && operandType->isInteger()) {
        node->setCastKind(Typecast::STATIC_CAST);
    } else if (node->castKind() == Typecast::STATIC_CAST && (node->type()->isPointer() || operandType->isPointer())) {
        // Removing an inner cast can expose a pointer.
        node->setCastKind(Typecast::REINTERPRET_CAST);
    } else if (node->castKind() == Typecast::REINTERPRET_CAST && node->type()->isScalar() && operandType->isScalar() &&
               node->type()->isFloat() != operandType->isFloat()) {
        // C++ has no such cast. Registers and memory just hold the bits.
        auto &tree = typeCalculator_.tree();
        const auto size = node->type()->isFloat() ? node->type()->size() : operandType->size();
        if (size != 32 && size != 64) return node;
        const auto *bits = tree.makeIntegerType(size, true);
        if (node->type()->isFloat()) {
            return makeBitCast(node->type(), simplify(std::make_unique<Typecast>(
                operandType->isPointer() ? Typecast::REINTERPRET_CAST : Typecast::STATIC_CAST, bits, std::move(node->operand()))));
        }
        auto value = makeBitCast(bits, std::move(node->operand()));
        if (node->type() == bits) return value;
        return simplify(std::make_unique<Typecast>(Typecast::REINTERPRET_CAST, node->type(), std::move(value)));
    }

    return node;
}

std::unique_ptr<Expression> Simplifier::convertAccess(const Type *type, std::unique_ptr<Expression> &node) {
    auto *access = node->as<UnaryOperator>();
    if (!access || access->operatorKind() != UnaryOperator::DEREFERENCE) return nullptr;
    auto *address = access->operand()->as<Typecast>();
    if (!address || !address->type()->isPointer()) return nullptr;
    const auto *pointee = address->type()->as<PointerType>()->pointeeType();
    if (!pointee->isScalar() || pointee->size() != type->size()) return nullptr;

    return simplify(std::make_unique<UnaryOperator>(UnaryOperator::DEREFERENCE,
        std::make_unique<Typecast>(Typecast::REINTERPRET_CAST,
            typeCalculator_.tree().makePointerType(address->type()->size(), type), std::move(address->operand()))));
}

std::unique_ptr<Expression> Simplifier::makeBitCast(const Type *type, std::unique_ptr<Expression> operand) {
    assert(type->size() == 32 || type->size() == 64);

    const char *name = type->isFloat() ? (type->size() == 32 ? "std::bit_cast<float>" : "std::bit_cast<double>")
                                       : (type->size() == 32 ? "std::bit_cast<uint32_t>" : "std::bit_cast<uint64_t>");
    auto result = std::make_unique<CallOperator>(std::make_unique<UndeclaredIdentifier>(
        QLatin1String(name), std::make_unique<FunctionPointerType>(typeCalculator_.tree().pointerSize(), type)));
    result->addArgument(std::move(operand));
    return simplify(std::move(result));
}

std::unique_ptr<Expression> Simplifier::simplify(std::unique_ptr<UnaryOperator> node) {
    node->operand() = simplify(std::move(node->operand()));

    if (node->operatorKind() == UnaryOperator::BITWISE_NOT &&
        typeCalculator_.getType(node->operand().get())->size() == 1) {
        node->setOperatorKind(UnaryOperator::LOGICAL_NOT);
    }

    switch (node->operatorKind()) {
        case UnaryOperator::DEREFERENCE: {
            if (auto unary = node->operand()->as<UnaryOperator>()) {
                if (unary->operatorKind() == UnaryOperator::REFERENCE) {
                    return std::move(unary->operand());
                }
            }
            if (auto binary = node->operand()->as<BinaryOperator>()) {
                if (binary->operatorKind() == BinaryOperator::ADD) {
                    if (typeCalculator_.getType(binary->left().get())->isPointer()) {
                        return std::make_unique<BinaryOperator>(BinaryOperator::ARRAY_SUBSCRIPT,
                                                                std::move(binary->left()), std::move(binary->right()));
                    } else if (typeCalculator_.getType(binary->right().get())->isPointer()) {
                        return std::make_unique<BinaryOperator>(BinaryOperator::ARRAY_SUBSCRIPT,
                                                                std::move(binary->right()), std::move(binary->left()));
                    }
                }
            }
            break;
        }
        case UnaryOperator::LOGICAL_NOT: {
            node->operand() = simplifyBooleanExpression(std::move(node->operand()));

            if (auto binary = node->operand()->as<BinaryOperator>()) {
                switch (binary->operatorKind()) {
                    case BinaryOperator::LOGICAL_AND:
                        binary->setOperatorKind(BinaryOperator::LOGICAL_OR);
                        binary->left() = negate(std::move(binary->left()));
                        binary->right() = negate(std::move(binary->right()));
                        return std::move(node->operand());
                    case BinaryOperator::LOGICAL_OR:
                        binary->setOperatorKind(BinaryOperator::LOGICAL_AND);
                        binary->left() = negate(std::move(binary->left()));
                        binary->right() = negate(std::move(binary->right()));
                        return std::move(node->operand());
                    case BinaryOperator::COMMA:
                        binary->right() = negate(std::move(binary->right()));
                        return std::move(node->operand());
                    default:
                        break;
                }
                // With NaNs, !(a < b) and a >= b have different truth tables.
                if (typeCalculator_.getType(binary->left().get())->isFloat() ||
                    typeCalculator_.getType(binary->right().get())->isFloat()) break;
                switch (binary->operatorKind()) {
                    case BinaryOperator::EQ:
                        binary->setOperatorKind(BinaryOperator::NEQ);
                        return std::move(node->operand());
                    case BinaryOperator::NEQ:
                        binary->setOperatorKind(BinaryOperator::EQ);
                        return std::move(node->operand());
                    case BinaryOperator::LT:
                        binary->setOperatorKind(BinaryOperator::GEQ);
                        return std::move(node->operand());
                    case BinaryOperator::LEQ:
                        binary->setOperatorKind(BinaryOperator::GT);
                        return std::move(node->operand());
                    case BinaryOperator::GT:
                        binary->setOperatorKind(BinaryOperator::LEQ);
                        return std::move(node->operand());
                    case BinaryOperator::GEQ:
                        binary->setOperatorKind(BinaryOperator::LT);
                        return std::move(node->operand());
                    default:
                        break;
                }
            }
            if (auto unary = node->operand()->as<UnaryOperator>()) {
                if (unary->operatorKind() == UnaryOperator::LOGICAL_NOT) {
                    if (typeCalculator_.getType(unary->operand().get())->size() == 1) {
                        return std::move(unary->operand());
                    }
                }
            }
            break;
        }
        default:
            break;
    }

    return node;
}

std::unique_ptr<Expression> Simplifier::simplifyBooleanExpression(std::unique_ptr<Expression> node) {
    while (auto typecast = node->as<Typecast>()) {
        auto operandType = typeCalculator_.getType(typecast->operand().get());
        if (typecast->type()->isScalar() && operandType->isScalar() &&
            typecast->type()->size() >= operandType->size()) {
            node = std::move(typecast->operand());
        } else {
            break;
        }
    }

    if (auto unary1 = node->as<UnaryOperator>()) {
        if (unary1->operatorKind() == UnaryOperator::LOGICAL_NOT) {
            if (auto unary2 = unary1->operand()->as<UnaryOperator>()) {
                if (unary2->operatorKind() == UnaryOperator::LOGICAL_NOT) {
                    return simplifyBooleanExpression(std::move(unary2->operand()));
                }
            }
        }
    } else if (auto binary = node->as<BinaryOperator>()) {
        if (binary->operatorKind() == BinaryOperator::LOGICAL_AND || binary->operatorKind() == BinaryOperator::LOGICAL_OR) {
            binary->left() = simplifyBooleanExpression(std::move(binary->left()));
            binary->right() = simplifyBooleanExpression(std::move(binary->right()));
        } else if (binary->operatorKind() == BinaryOperator::COMMA) {
            binary->right() = simplifyBooleanExpression(std::move(binary->right()));
        } else if (binary->operatorKind() == BinaryOperator::NEQ) {
            if (isZero(binary->right().get())) {
                return simplifyBooleanExpression(std::move(binary->left()));
            }
            if (isZero(binary->left().get())) {
                return simplifyBooleanExpression(std::move(binary->right()));
            }
        } else if (binary->operatorKind() == BinaryOperator::EQ) {
            if (isZero(binary->right().get())) {
                return simplify(std::make_unique<UnaryOperator>(UnaryOperator::LOGICAL_NOT, std::move(binary->left())));
            }
            if (isZero(binary->left().get())) {
                return simplify(
                    std::make_unique<UnaryOperator>(UnaryOperator::LOGICAL_NOT, std::move(binary->right())));
            }
        }
    }

    return node;
}

std::unique_ptr<Statement> Simplifier::simplify(std::unique_ptr<Statement> node) {
    switch (node->statementKind()) {
        case Statement::BLOCK:
            return simplify(as<Block>(std::move(node)));
        case Statement::BREAK:
            return node;
        case Statement::CONTINUE:
            return node;
        case Statement::DO_WHILE:
            return simplify(as<DoWhile>(std::move(node)));
        case Statement::EXPRESSION_STATEMENT:
            return simplify(as<ExpressionStatement>(std::move(node)));
        case Statement::GOTO:
            return simplify(as<Goto>(std::move(node)));
        case Statement::IF:
            return simplify(as<If>(std::move(node)));
        case Statement::LABEL_STATEMENT:
            return simplify(as<LabelStatement>(std::move(node)));
        case Statement::RETURN:
            return simplify(as<Return>(std::move(node)));
        case Statement::WHILE:
            return simplify(as<While>(std::move(node)));
        case Statement::INLINE_ASSEMBLY:
            return node;
        case Statement::SWITCH:
            return simplify(as<Switch>(std::move(node)));
        case Statement::CASE_LABEL:
            return node;
        case Statement::DEFAULT_LABEL:
            return node;
    }
    unreachable();
}

std::unique_ptr<Block> Simplifier::simplify(std::unique_ptr<Block> node) {
    node->declarations() = simplify(std::move(node->declarations()));
    node->statements() = simplify(std::move(node->statements()));

    // Simplified statements can leave blocks that nothing needs.
    std::vector<std::unique_ptr<Statement>> statements;
    foreach (auto &statement, node->statements()) {
        auto *block = statement->as<Block>();
        if (block && block->declarations().empty()) {
            std::move(block->statements().begin(), block->statements().end(), std::back_inserter(statements));
        } else {
            statements.push_back(std::move(statement));
        }
    }
    node->statements() = std::move(statements);
    return node;
}

std::unique_ptr<DoWhile> Simplifier::simplify(std::unique_ptr<DoWhile> node) {
    node->condition() = simplifyBooleanExpression(simplify(std::move(node->condition())));
    node->body() = simplify(std::move(node->body()));
    return node;
}

std::unique_ptr<ExpressionStatement> Simplifier::simplify(std::unique_ptr<ExpressionStatement> node) {
    node->expression() = simplify(std::move(node->expression()));

    // Two parts of a variable can be a copy of each other in the program.
    if (auto binary = node->expression()->as<BinaryOperator>()) {
        const auto *left = binary->left()->as<VariableIdentifier>();
        const auto *right = binary->right()->as<VariableIdentifier>();
        if (binary->operatorKind() == BinaryOperator::ASSIGN && left && right &&
            left->declaration() == right->declaration()) return nullptr;
    }
    return node;
}

std::unique_ptr<Goto> Simplifier::simplify(std::unique_ptr<Goto> node) {
    node->destination() = simplify(std::move(node->destination()));
    return node;
}

std::unique_ptr<Expression> Simplifier::removeConversion(const Type *type, std::unique_ptr<Expression> node) {
    while (auto typecast = node->as<Typecast>()) {
        const auto *from = typeCalculator_.getType(typecast->operand().get())->as<IntegerType>();
        const auto *to = type->as<IntegerType>();
        if (!from || !to || typecast->type() != type || to->size() < from->size() || to->size() == 1) break;
        // Keep a cast that shows an extension according to another sign.
        const auto *constant = typecast->operand()->as<IntegerConstant>();
        if (from->isSigned() != to->isSigned() && !(constant && constant->value().signedValue() >= 0)) break;
        node = std::move(typecast->operand());
    }
    return node;
}

namespace {

/** \return True if a goto or a switch can lead into the statement. */
bool hasLabels(const TreeNode *node) {
    if (const auto *statement = node->as<Statement>()) {
        if (statement->is<LabelStatement>() || statement->is<CaseLabel>() || statement->is<DefaultLabel>()) return true;
    }
    bool result = false;
    const_cast<TreeNode *>(node)->callOnChildren([&](TreeNode *child) { result = result || hasLabels(child); });
    return result;
}

} // anonymous namespace

std::unique_ptr<Statement> Simplifier::simplify(std::unique_ptr<If> node) {
    node->thenStatement() = simplify(std::move(node->thenStatement()));

    if (node->elseStatement()) {
        node->elseStatement() = simplify(std::move(node->elseStatement()));

        if (auto block = node->elseStatement()->as<Block>()) {
            if (block->statements().empty()) {
                node->elseStatement() = nullptr;
            }
        }

        if (node->elseStatement()) {
            if (auto block = node->thenStatement()->as<Block>()) {
                if (block->statements().empty()) {
                    node->thenStatement() = std::move(node->elseStatement());
                    node->condition() = simplify(
                        std::make_unique<UnaryOperator>(UnaryOperator::LOGICAL_NOT, std::move(node->condition())));
                }
            }
        }
    }

    node->condition() = simplifyBooleanExpression(simplify(std::move(node->condition())));

    // The analysis can prove that the compiler has checked a special case
    // for nothing, for example the overflow of a division.
    boost::optional<bool> value;
    if (const auto *constant = node->condition()->as<IntegerConstant>()) {
        value = constant->value().value() != 0;
    } else if (const auto *unary = node->condition()->as<UnaryOperator>()) {
        const auto *operand = unary->operand()->as<IntegerConstant>();
        if (unary->operatorKind() == UnaryOperator::LOGICAL_NOT && operand) value = operand->value().value() == 0;
    }
    if (value) {
        auto &taken = *value ? node->thenStatement() : node->elseStatement();
        const auto &dead = *value ? node->elseStatement() : node->thenStatement();
        if (!dead || !hasLabels(dead.get())) {
            if (dead) releaseLabels(dead.get());
            return taken ? std::move(taken) : std::make_unique<Block>();
        }
    }

    return node;
}

namespace {

/**
 * \return True if the statement is only a jump.
 */
bool isJump(const Statement *node) {
    if (const auto *block = node->as<Block>()) {
        return block->declarations().empty() && block->statements().size() == 1 && isJump(block->statements().front());
    }
    return leaves(node) && !node->is<If>();
}

bool isEmpty(const Statement *node) {
    const auto *block = node->as<Block>();
    return block && block->declarations().empty() && block->statements().empty();
}

bool hasSideEffects(const TreeNode *node) {
    if (const auto *expression = node->as<Expression>()) {
        if (expression->is<CallOperator>()) return true;
        if (const auto *binary = expression->as<BinaryOperator>()) {
            if (binary->operatorKind() == BinaryOperator::ASSIGN) return true;
        }
        if (const auto *unary = expression->as<UnaryOperator>()) {
            if (unary->operatorKind() == UnaryOperator::PREFIX_INCREMENT ||
                unary->operatorKind() == UnaryOperator::PREFIX_DECREMENT) return true;
        }
    }
    bool result = false;
    const_cast<TreeNode *>(node)->callOnChildren([&](TreeNode *child) { result = result || hasSideEffects(child); });
    return result;
}

/**
 * Removes the jumps to the given labels at the end of a statement which they follow.
 */
bool removeLastJumps(std::unique_ptr<Statement> &node, const std::vector<const LabelDeclaration *> &labels) {
    if (const auto *label = getJumpLabel(node.get())) {
        if (std::find(labels.begin(), labels.end(), label) == labels.end()) return false;
        releaseLabels(node.get());
        node = std::make_unique<Block>();
        return true;
    }
    if (auto *block = node->as<Block>()) {
        if (block->statements().empty() || !removeLastJumps(block->statements().back(), labels)) return false;
        if (isEmpty(block->statements().back().get())) block->statements().pop_back();
        return true;
    }
    if (auto *branch = node->as<If>()) {
        const bool changed = removeLastJumps(branch->thenStatement(), labels);
        return (branch->elseStatement() && removeLastJumps(branch->elseStatement(), labels)) || changed;
    }
    return false;
}

typedef std::vector<const LabelDeclaration *> Labels;

/**
 * \return True if a statement ends with a jump to one of the labels, at least on one path.
 */
bool hasLastJump(const Statement *node, const Labels &labels) {
    if (const auto *label = getJumpLabel(node)) return std::find(labels.begin(), labels.end(), label) != labels.end();
    if (const auto *block = node->as<Block>()) {
        return !block->statements().empty() && hasLastJump(block->statements().back(), labels);
    }
    if (const auto *branch = node->as<If>()) {
        return hasLastJump(branch->thenStatement(), labels) ||
               (branch->elseStatement() && hasLastJump(branch->elseStatement(), labels));
    }
    return false;
}

/**
 * \return The labels at the beginning of a statement.
 */
Labels getFirstLabels(const Statement *node) {
    Labels result;
    if (const auto *block = node ? node->as<Block>() : nullptr) {
        foreach (const auto *statement, block->statements()) {
            const auto *label = statement->as<LabelStatement>();
            if (!label) break;
            result.push_back(label->identifier()->declaration());
        }
    }
    return result;
}

/**
 * \return The label to which a statement that is only a goto jumps, or nullptr.
 */
const LabelDeclaration *getOnlyJumpLabel(const Statement *node) {
    if (const auto *block = node->as<Block>()) {
        return block->statements().size() == 1 ? getOnlyJumpLabel(block->statements().front()) : nullptr;
    }
    return getJumpLabel(node);
}

} // anonymous namespace

std::unique_ptr<Expression> Simplifier::negate(std::unique_ptr<Expression> condition) {
    return simplifyBooleanExpression(simplify(
        std::make_unique<UnaryOperator>(UnaryOperator::LOGICAL_NOT, std::move(condition))));
}

bool Simplifier::simplifyJumps(std::vector<std::unique_ptr<Statement>> &statements) {
    enum {
        MAX_REFERENCES = 3 ///< Every goto to the same label adds a level of nesting.
    };
    const auto isCase = [](const Statement *node) { return node->is<CaseLabel>() || node->is<DefaultLabel>(); };

    bool changed = false;
    for (std::size_t i = statements.size(); i-- > 0;) {
        auto *branch = statements[i]->as<If>();
        if (!branch || branch->elseStatement() || i + 1 == statements.size()) continue;

        const auto take = [&](std::size_t end) -> std::unique_ptr<Statement> {
            auto block = std::make_unique<Block>();
            std::move(statements.begin() + i + 1, statements.begin() + end, std::back_inserter(block->statements()));
            statements.erase(statements.begin() + i + 1, statements.begin() + end);
            return block;
        };

        if (const auto *label = getOnlyJumpLabel(branch->thenStatement().get())) {
            const auto isTarget = [&](const Statement *node) {
                const auto labels = getFirstLabels(node);
                return std::find(labels.begin(), labels.end(), label) != labels.end();
            };
            // if (a) goto L; if (b) { L: ... }
            auto *next = statements[i + 1]->as<If>();
            const bool isThen = next && isTarget(next->thenStatement().get());
            if (isThen || (next && isTarget(next->elseStatement().get()))) {
                releaseLabels(branch->thenStatement().get());
                next->condition() = std::make_unique<BinaryOperator>(
                    isThen ? BinaryOperator::LOGICAL_OR : BinaryOperator::LOGICAL_AND,
                    isThen ? std::move(branch->condition()) : negate(std::move(branch->condition())),
                    std::move(next->condition()));
                statements.erase(statements.begin() + i);
                changed = true;
                continue;
            }
            // if (a) goto L; ... L:
            if (label->referenceCount() > MAX_REFERENCES) continue;
            for (std::size_t j = i + 1; j < statements.size() && !isCase(statements[j].get()); ++j) {
                const auto *target = statements[j]->as<LabelStatement>();
                if (!target || target->identifier()->declaration() != label) continue;
                if (j > i + 1 && !leaves(statements[j - 1].get())) {
                    releaseLabels(branch->thenStatement().get());
                    branch->condition() = negate(std::move(branch->condition()));
                    branch->thenStatement() = take(j);
                    changed = true;
                }
                break;
            }
            continue;
        }

        // if (a) { L: ... return; } ... goto L;
        const auto labels = getFirstLabels(branch->thenStatement().get());
        if (labels.empty() || !leaves(branch->thenStatement().get())) continue;
        for (std::size_t j = i + 1; j < statements.size() && !isCase(statements[j].get()); ++j) {
            if (!leaves(statements[j].get())) continue;
            if (hasLastJump(statements[j].get(), labels)) {
                auto target = std::move(branch->thenStatement());
                branch->condition() = negate(std::move(branch->condition()));
                branch->thenStatement() = take(j + 1);
                auto &moved = target->as<Block>()->statements();
                statements.insert(statements.begin() + i + 1,
                    std::make_move_iterator(moved.begin()), std::make_move_iterator(moved.end()));
                changed = true;
            }
            break;
        }
    }
    return changed;
}

bool Simplifier::simplifyFlow(Statement *node) {
    if (auto *block = node->as<Block>()) {
        return simplifyFlow(block);
    } else if (auto *branch = node->as<If>()) {
        const bool changed = simplifyFlow(branch->thenStatement().get());
        return (branch->elseStatement() && simplifyFlow(branch->elseStatement().get())) || changed;
    } else if (auto *loop = node->as<While>()) {
        return simplifyFlow(loop->body().get());
    } else if (auto *loop = node->as<DoWhile>()) {
        return simplifyFlow(loop->body().get());
    } else if (auto *witch = node->as<Switch>()) {
        return simplifyFlow(witch->body().get());
    }
    return false;
}

bool Simplifier::simplifyFlow(Block *node) {
    bool changed = false;

    std::vector<std::unique_ptr<Statement>> result;
    auto add = [&](std::unique_ptr<Statement> statement) {
        auto *block = statement->as<Block>();
        if (block && block->declarations().empty()) {
            std::move(block->statements().begin(), block->statements().end(), std::back_inserter(result));
        } else {
            result.push_back(std::move(statement));
        }
    };

    foreach (auto &statement, node->statements()) {
        if (auto *label = statement->as<LabelStatement>()) {
            if (label->identifier()->declaration()->referenceCount() == 0) {
                changed = true;
                continue;
            }
        }
        if (!result.empty() && leaves(result.back().get()) && !hasLabels(statement.get())) {
            releaseLabels(statement.get());
            changed = true;
            continue;
        }
        changed |= simplifyFlow(statement.get());

        auto *branch = statement->as<If>();
        if (branch && branch->elseStatement()) {
            // if (a) { L: ... } else { ... goto L; }
            if (leaves(branch->elseStatement().get()) &&
                (hasLastJump(branch->elseStatement().get(), getFirstLabels(branch->thenStatement().get())) ||
                 (!leaves(branch->thenStatement().get()) && isJump(branch->elseStatement().get())))) {
                std::swap(branch->thenStatement(), branch->elseStatement());
                branch->condition() = negate(std::move(branch->condition()));
            }
            if (leaves(branch->thenStatement().get())) {
                auto rest = std::move(branch->elseStatement());
                result.push_back(std::move(statement));
                add(std::move(rest));
                changed = true;
                continue;
            }
        }
        add(std::move(statement));
    }

    changed |= simplifyJumps(result);

    Labels labels; // The labels that directly follow the current statement.
    for (std::size_t i = result.size(); i-- > 0;) {
        if (auto *label = result[i]->as<LabelStatement>()) {
            labels.push_back(label->identifier()->declaration());
            continue;
        }
        if (!labels.empty() && removeLastJumps(result[i], labels)) changed = true;
        labels.clear();

        auto *branch = result[i]->as<If>();
        if (branch && branch->elseStatement() && isEmpty(branch->elseStatement().get())) branch->elseStatement() = nullptr;
        if (branch && isEmpty(branch->thenStatement().get())) {
            if (branch->elseStatement()) {
                branch->thenStatement() = std::move(branch->elseStatement());
                branch->condition() = negate(std::move(branch->condition()));
            } else if (hasSideEffects(branch->condition().get())) {
                result[i] = std::make_unique<ExpressionStatement>(std::move(branch->condition()));
            } else {
                result[i] = std::make_unique<Block>();
            }
            changed = true;
        }
    }
    result.erase(std::remove_if(result.begin(), result.end(),
        [](const std::unique_ptr<Statement> &statement) { return isEmpty(statement.get()); }), result.end());

    node->statements() = std::move(result);
    return changed;
}

std::unique_ptr<LabelStatement> Simplifier::simplify(std::unique_ptr<LabelStatement> node) {
    if (node->identifier()->declaration()->referenceCount() == 0) {
        return nullptr;
    }
    return node;
}

std::unique_ptr<Return> Simplifier::simplify(std::unique_ptr<Return> node) {
    if (node->returnValue()) {
        node->returnValue() = simplify(std::move(node->returnValue()));
        if (returnType_) node->returnValue() = removeConversion(returnType_, std::move(node->returnValue()));
    }
    return node;
}

std::unique_ptr<While> Simplifier::simplify(std::unique_ptr<While> node) {
    node->condition() = simplifyBooleanExpression(simplify(std::move(node->condition())));
    node->body() = simplify(std::move(node->body()));
    return node;
}

std::unique_ptr<Switch> Simplifier::simplify(std::unique_ptr<Switch> node) {
    // Unlike in a condition, the value itself matters here.
    node->expression() = simplify(std::move(node->expression()));
    node->body() = simplify(std::move(node->body()));
    return node;
}

template<class T>
std::vector<T> Simplifier::simplify(std::vector<T> range) {
    foreach (auto &item, range) {
        item = simplify(std::move(item));
    }
    range.erase(std::remove_if(range.begin(), range.end(), IsNull()), range.end());
    return range;
}

} // namespace likec
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

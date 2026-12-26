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

#include "DefinitionGenerator.h"

#include <functional>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/Unreachable.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/Instruction.h>
#include <nc/core/image/Image.h>
#ifdef NC_PREFER_CSTRINGS_TO_CONSTANTS
#include <nc/core/image/Reader.h>
#include <nc/core/image/Section.h>
#endif
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/CFG.h>
#include <nc/core/ir/Dominators.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/calling/CallHook.h>
#include <nc/core/ir/calling/Hooks.h>
#include <nc/core/ir/calling/EntryHook.h>
#include <nc/core/ir/calling/Signatures.h>
#include <nc/core/ir/calling/ReturnHook.h>
#include <nc/core/ir/cflow/BasicNode.h>
#include <nc/core/ir/cflow/Dfs.h>
#include <nc/core/ir/cflow/Graphs.h>
#include <nc/core/ir/cflow/Switch.h>
#include <nc/core/ir/dflow/Dataflows.h>
#include <nc/core/ir/dflow/Uses.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/dflow/Value.h>
#include <nc/core/ir/liveness/Livenesses.h>
#include <nc/core/ir/misc/ArrayAccess.h>
#include <nc/core/ir/misc/PatternRecognition.h>
#include <nc/core/ir/types/Type.h>
#include <nc/core/ir/types/Types.h>
#include <nc/core/ir/vars/Variables.h>
#include <nc/core/likec/BinaryOperator.h>
#include <nc/core/likec/Block.h>
#include <nc/core/likec/Break.h>
#include <nc/core/likec/CallOperator.h>
#include <nc/core/likec/CaseLabel.h>
#include <nc/core/likec/Continue.h>
#include <nc/core/likec/DefaultLabel.h>
#include <nc/core/likec/DoWhile.h>
#include <nc/core/likec/ExpressionStatement.h>
#include <nc/core/likec/FunctionDefinition.h>
#include <nc/core/likec/FunctionIdentifier.h>
#include <nc/core/likec/Goto.h>
#include <nc/core/likec/If.h>
#include <nc/core/likec/InlineAssembly.h>
#include <nc/core/likec/IntegerConstant.h>
#include <nc/core/likec/FloatingConstant.h>
#include <nc/core/likec/LabelIdentifier.h>
#include <nc/core/likec/LabelStatement.h>
#include <nc/core/likec/MemberAccessOperator.h>
#include <nc/core/likec/Return.h>
#include <nc/core/likec/String.h>
#include <nc/core/likec/StructType.h>
#include <nc/core/likec/Switch.h>
#include <nc/core/likec/Tree.h>
#include <nc/core/likec/Typecast.h>
#include <nc/core/likec/Types.h>
#include <nc/core/likec/UnaryOperator.h>
#include <nc/core/likec/UndeclaredIdentifier.h>
#include <nc/core/likec/TypeCalculator.h>
#include <nc/core/likec/VariableIdentifier.h>
#include <nc/core/likec/While.h>

#include "SwitchContext.h"
#include "Utils.h"

namespace nc {
namespace core {
namespace ir {
namespace cgen {

DefinitionGenerator::DefinitionGenerator(CodeGenerator &parent, const Function *function, const CancellationToken &canceled):
    DeclarationGenerator(parent, calling::CalleeId(function), parent.signatures().getSignature(function).get()),
    function_(function),
    dataflow_(*parent.dataflows().at(function)),
    graph_(*parent.graphs().at(function)),
    liveness_(*parent.livenesses().at(function)),
    uses_(std::make_unique<dflow::Uses>(dataflow_)),
    cfg_(std::make_unique<CFG>(function->basicBlocks(), CFG::JUMPS_AND_HANDLERS)),
    dominators_(std::make_unique<Dominators>(*cfg_, canceled)),
    hookStatements_(getHookStatements(function, dataflow_, parent.hooks())),
    definition_(nullptr),
    hasStructObjects_(false)
{
    assert(function != nullptr);

    foreach (const auto *basicBlock, function->basicBlocks()) {
        foreach (const auto *statement, basicBlock->statements()) {
            const auto *call = statement->asCall();
            if (!call || !call->handler() || !call->instruction()) continue;
            const auto *handler = parent.image().getExceptionHandler(call->instruction()->addr());
            catchingHandlers_[call->handler()] |= handler && handler->isCatching;
        }
    }
}

DefinitionGenerator::~DefinitionGenerator() {}

void DefinitionGenerator::setDefinition(likec::FunctionDefinition *definition) {
    assert(!definition_);
    definition_ = definition;
    setDeclaration(definition);
}

std::unique_ptr<likec::FunctionDefinition> DefinitionGenerator::createDefinition() {
    auto nameAndComment = parent().nameGenerator().getFunctionName(function_);

    auto functionDefinition = std::make_unique<likec::FunctionDefinition>(tree(),
        std::move(nameAndComment.name()), makeReturnType(), signature()->variadic());

    functionDefinition->setComment(std::move(nameAndComment.comment()));

    setDefinition(functionDefinition.get());
    findFloatVariables();

    if (auto entryHook = parent().hooks().getEntryHook(function_)) {
        foreach (const auto &argument, signature()->arguments()) {
            auto term = entryHook->getArgumentTerm(argument.get());
            assert(term != nullptr && "Entry hook must have clones of all arguments in the signature.");
            assert(dataflow_.getMemoryLocation(term) && "Argument must have a memory location.");

            auto variable = parent().variables().getVariable(term);
            assert(variable != nullptr && "Each term with a memory location must belong to a variable.");

            const auto *type = makeAccessType(term);
            if (variable->memoryLocation() == dataflow_.getMemoryLocation(term) && type == parent().makePrototypeType(term)) {
                auto &variableDeclaration = variableDeclarations_[variable];
                assert(!variableDeclaration);
                variableDeclaration = makeArgumentDeclaration(term);
            } else {
                auto variableDeclaration = makeArgumentDeclaration(term);
                definition()->block()->addStatement(std::make_unique<likec::ExpressionStatement>(
                    std::make_unique<likec::BinaryOperator>(
                        likec::BinaryOperator::ASSIGN,
                        makeVariableAccess(term),
                        std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type,
                            std::make_unique<likec::VariableIdentifier>(variableDeclaration)))));
            }
        }
    }

    findUnstableIndexes();

    SwitchContext switchContext;
    makeStatements(graph_.root(), definition()->block().get(), nullptr, nullptr, nullptr, switchContext);

    return functionDefinition;
}

likec::VariableDeclaration *DefinitionGenerator::makeLocalVariableDeclaration(const vars::Variable *variable) {
    assert(variable != nullptr);
    assert(variable->isLocal());

    likec::VariableDeclaration *&result = variableDeclarations_[variable];
    if (!result) {
        auto nameAndComment = parent().nameGenerator().getLocalVariableName(variable->memoryLocation(),
            variableDeclarations_.size() + getNumberOfStructObjects());

        auto variableDeclaration = std::make_unique<likec::VariableDeclaration>(
            std::move(nameAndComment.name()),
            variable->isFrameObject() ? makeFrameObjectType(variable) :
            nc::contains(floatVariables_, variable) ? tree().makeFloatType(variable->memoryLocation().size()) :
            parent().makeVariableType(variable));
        variableDeclaration->setComment(std::move(nameAndComment.comment()));

        result = variableDeclaration.get();
        definition()->block()->addDeclaration(std::move(variableDeclaration));
    }
    return result;
}

likec::VariableDeclaration *DefinitionGenerator::makeVariableDeclaration(const vars::Variable *variable) {
    assert(variable != nullptr);

    if (variable->isGlobal()) {
        return parent().makeGlobalVariableDeclaration(variable);
    } else {
        return makeLocalVariableDeclaration(variable);
    }
}

likec::LabelDeclaration *DefinitionGenerator::makeLabel(const BasicBlock *basicBlock) {
    likec::LabelDeclaration *&result = labels_[basicBlock];
    if (!result) {
        // A handler starts with a block that only sets its parameters.
        const auto handler = catchingHandlers_.find(basicBlock);
        const auto *jump = handler != catchingHandlers_.end() ? basicBlock->getJump() : nullptr;
        const auto *target = jump ? jump->thenTarget().basicBlock() : nullptr;

        auto label = std::make_unique<likec::LabelDeclaration>(
            target && target->address() ?
                QString(QLatin1String(handler->second ? "catch_%1_%2" : "cleanup_%1_%2"))
                    .arg(target->address().get(), 0, 16).arg(labels_.size()) :
            basicBlock->address() ?
                QString("addr_%1_%2").arg(basicBlock->address().get(), 0, 16).arg(labels_.size()) :
                QString("label_%1").arg(labels_.size())
            );
        result = label.get();
        definition()->addLabel(std::move(label));
    }
    return result;
}

void DefinitionGenerator::addLabels(const BasicBlock *basicBlock, likec::Block *block, SwitchContext &switchContext) {
    assert(basicBlock != nullptr);
    assert(block != nullptr);

    /* Nothing in the code refers to an exception handler. */
    if (nc::contains(catchingHandlers_, basicBlock)) {
        makeLabel(basicBlock)->incReferenceCount();
    }

    /* Add usual label. */
    block->addStatement(
        std::make_unique<likec::LabelStatement>(std::make_unique<likec::LabelIdentifier>(makeLabel(basicBlock))));

    /* Add case labels. */
    const bool isDefault = basicBlock == switchContext.defaultBasicBlock();
    if (isDefault) {
        // The body of a conditional ARM branch has no address of its own.
        block->addStatement(std::make_unique<likec::DefaultLabel>());
    }
    if (basicBlock->address()) {
        if (!isDefault) {
            foreach (ConstantValue value, switchContext.getCaseValues(*basicBlock->address())) {
                block->addStatement(std::make_unique<likec::CaseLabel>(
                    std::make_unique<likec::IntegerConstant>(value, switchContext.valueType())));
            }
        }
        switchContext.eraseCaseValues(*basicBlock->address());
    }
}

void DefinitionGenerator::makeStatements(const cflow::Node *node, likec::Block *block, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB, SwitchContext &switchContext) {
    switch (node->nodeKind()) {
    case cflow::Node::BASIC: {
        auto basicNode = node->as<cflow::BasicNode>();

        addLabels(basicNode->basicBlock(), block, switchContext);

        foreach (const ir::Statement *statement, basicNode->basicBlock()->statements()) {
            saveIndexes(statement, block);
            if (auto likecStatement = makeStatement(statement, nextBB, breakBB, continueBB)) {
                block->addStatement(std::move(likecStatement));
            }
        }

        break;
    }
    case cflow::Node::REGION: {
        auto region = node->as<cflow::Region>();

        switch (region->regionKind()) {
        case cflow::Region::UNKNOWN: {
            assert(region->nodes().size() > 0);

            /*
             * We tend to process nodes in DFS order because it is likely
             * to minimize the number of generated gotos.
             */
            makeStatements(cflow::Dfs(region).preordering(), block, nextBB, breakBB, continueBB, switchContext);
            break;
        }
        case cflow::Region::BLOCK: {
            assert(region->nodes().size() > 0);

            makeStatements(region->nodes(), block, nextBB, breakBB, continueBB, switchContext);
            break;
        }
        case cflow::Region::COMPOUND_CONDITION: {
            assert(region->nodes().size() == 2);

            makeStatements(region->nodes(), block, nextBB, breakBB, continueBB, switchContext);
            break;
        }
        case cflow::Region::IF_THEN_ELSE: {
            assert(region->nodes().size() == 3);

            std::unique_ptr<likec::Expression> condition(makeExpression(region->nodes()[0], block,
                region->nodes()[1]->getEntryBasicBlock(), region->nodes()[2]->getEntryBasicBlock(), switchContext));

            auto thenBlock = std::make_unique<likec::Block>();
            makeStatements(region->nodes()[1], thenBlock.get(), nextBB, breakBB, continueBB, switchContext);

            auto elseBlock = std::make_unique<likec::Block>();
            makeStatements(region->nodes()[2], elseBlock.get(), nextBB, breakBB, continueBB, switchContext);

            block->addStatement(std::make_unique<likec::If>(std::move(condition), std::move(thenBlock), std::move(elseBlock)));

            break;
        }
        case cflow::Region::IF_THEN: {
            assert(region->nodes().size() == 2);
            assert(region->exitBasicBlock() != nullptr);

            std::unique_ptr<likec::Expression> condition(makeExpression(region->nodes()[0], block,
                region->nodes()[1]->getEntryBasicBlock(), region->exitBasicBlock(), switchContext));

            /* Control reaches the exit from the end of the body and if the condition is false. */
            auto thenBlock = std::make_unique<likec::Block>();
            makeStatements(region->nodes()[1], thenBlock.get(), region->exitBasicBlock(), breakBB, continueBB, switchContext);

            block->addStatement(std::make_unique<likec::If>(std::move(condition), std::move(thenBlock)));

            if (auto jump = makeJump(region->exitBasicBlock(), nextBB, breakBB, continueBB)) {
                block->addStatement(std::move(jump));
            }

            break;
        }
        case cflow::Region::LOOP: {
            assert(region->nodes().size() > 0);

            auto condition = std::make_unique<likec::IntegerConstant>(1, tree().makeIntegerType(tree().intSize(), false));

            cflow::Dfs dfs(region);

            auto body = std::make_unique<likec::Block>();
            const BasicBlock *entryBB = region->entry()->getEntryBasicBlock();

            makeStatements(dfs.preordering(), body.get(), entryBB, nextBB, entryBB, switchContext);

            block->addStatement(std::make_unique<likec::While>(std::move(condition), std::move(body)));

            break;
        }
        case cflow::Region::WHILE: {
            assert(region->nodes().size() > 0);
            assert(region->exitBasicBlock() != nullptr);

            addLabels(region->entry()->getEntryBasicBlock(), block, switchContext);

            auto condition = makeExpression(region->entry(), nullptr,
                region->entry()->uniqueSuccessor()->getEntryBasicBlock(),
                region->exitBasicBlock(), switchContext);

            cflow::Dfs dfs(region);
            auto &nodes = dfs.preordering();

            assert(nodes.front() == region->entry());
            nodes.erase(nodes.begin());

            auto body = std::make_unique<likec::Block>();
            const BasicBlock *conditionBB = region->entry()->getEntryBasicBlock();

            makeStatements(nodes, body.get(), conditionBB, region->exitBasicBlock(), conditionBB, switchContext);

            block->addStatement(std::make_unique<likec::While>(std::move(condition), std::move(body)));

            if (auto jump = makeJump(region->exitBasicBlock(), nextBB, breakBB, continueBB)) {
                block->addStatement(std::move(jump));
            }

            break;
        }
        case cflow::Region::DO_WHILE: {
            assert(region->nodes().size() > 0);
            assert(region->exitBasicBlock() != nullptr);
            assert(region->loopCondition() != nullptr);

            cflow::Dfs dfs(region);
            auto &nodes = dfs.preordering();

            assert(nc::contains(nodes, region->loopCondition()));
            nodes.erase(std::find(nodes.begin(), nodes.end(), region->loopCondition()));

            auto body = std::make_unique<likec::Block>();
            const BasicBlock *conditionBB = region->loopCondition()->getEntryBasicBlock();

            /*
             * 'continue' goes to the condition in parentheses. The other statements
             * of its basic block are at the end of the body and would be skipped.
             */
            makeStatements(nodes, body.get(), conditionBB, region->exitBasicBlock(),
                hasStatements(conditionBB) ? nullptr : conditionBB, switchContext);

            auto condition = makeExpression(region->loopCondition(), body.get(),
                region->entry()->getEntryBasicBlock(),
                region->exitBasicBlock(),
                switchContext);

            block->addStatement(std::make_unique<likec::DoWhile>(std::move(body), std::move(condition)));

            if (auto jump = makeJump(region->exitBasicBlock(), nextBB, breakBB, continueBB)) {
                block->addStatement(std::move(jump));
            }

            break;
        }
        case cflow::Region::SWITCH: {
            auto witch = region->as<cflow::Switch>();

            /*
             * Generates code for the basic block, except the code for its terminator.
             */
            auto makeStatementsButLast = [&](const BasicBlock *basicBlock, likec::Block *block) {
                auto iend = --basicBlock->statements().end();
                for (auto i = basicBlock->statements().begin(); i != iend; ++i) {
                    saveIndexes(*i, block);
                    /* We do not care about breakBB and others: we will not create gotos. */
                    if (auto likecStatement = makeStatement(*i, nullptr, nullptr, nullptr)) {
                        block->addStatement(std::move(likecStatement));
                    }
                }
            };

            /* The jump via the jump table. */
            const auto *switchBB = witch->switchNode()->basicBlock();
            const Jump *jump = switchBB->getJump();
            assert(jump != nullptr);
            assert(jump->isUnconditional());

            const auto *indexType = tree().makeIntegerType(witch->switchTerm()->size(), true);

            /* Generate code for the basic block doing the bounds check. */
            if (witch->boundsCheckNode()) {
                const auto *checkBB = witch->boundsCheckNode()->basicBlock();
                addLabels(checkBB, block, switchContext);
                makeStatementsButLast(checkBB, block);
                saveIndexes(checkBB->getJump(), block);
            }

            /* Generate code for the basic block with the table-based jump. */
            addLabels(switchBB, block, switchContext);
            if (hasEffectOutOfBounds(witch)) {
                auto body = std::make_unique<likec::Block>();
                makeStatementsButLast(switchBB, body.get());
                block->addStatement(std::make_unique<likec::If>(
                    std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::LT,
                        makeIndex(jump, witch->boundsCheckTerm(), indexType),
                        std::make_unique<likec::IntegerConstant>(witch->jumpTableSize(), indexType)),
                    std::move(body)));
            } else {
                makeStatementsButLast(switchBB, block);
            }
            saveIndexes(jump, block);

            /* The jump table. */
            const JumpTable *jumpTable = jump->thenTarget().table();
            assert(jumpTable != nullptr);

            /*
             * Make a new switch context.
             */
            SwitchContext newSwitchContext;

            newSwitchContext.setValueType(indexType);

            for (std::size_t i = 0, size = witch->jumpTableSize(); i < size; ++i) {
                // The other values are impossible.
                if ((*jumpTable)[i].basicBlock()) newSwitchContext.addCaseValue((*jumpTable)[i].address(), i);
            }

            if (witch->defaultBasicBlock()) {
                newSwitchContext.setDefaultBasicBlock(witch->defaultBasicBlock());
            }

            /* Exit basic block of the switch. */
            const BasicBlock *exitBB = witch->exitBasicBlock();
            if (!exitBB) {
                exitBB = nextBB;
            }

            /*
             * Generate the switch expression.
             */
            auto expression = makeIndex(jump, witch->switchTerm(), indexType);

            /*
             * Generate the body of the switch.
             */
            cflow::Dfs dfs(region);
            auto &nodes = dfs.preordering();

            nodes.erase(
                std::remove_if(nodes.begin(), nodes.end(),
                    [witch](const cflow::Node *node){ return node == witch->boundsCheckNode() || node == witch->switchNode(); }),
                nodes.end());

            auto body = std::make_unique<likec::Block>();

            makeStatements(nodes, body.get(), exitBB, exitBB, continueBB, newSwitchContext);

            /*
             * Generate case labels that were not generated before. Their
             * basic blocks are outside of the switch.
             */
            if (!newSwitchContext.caseValuesMap().empty() && !body->statements().empty()) {
                const auto *last = body->statements().back().get();
                if (!last->is<likec::Break>() && !last->is<likec::Goto>() && !last->is<likec::Return>() &&
                    !last->is<likec::Continue>()) {
                    if (auto jump = makeJump(exitBB, nullptr, exitBB, continueBB)) body->addStatement(std::move(jump));
                }
            }
            foreach (const auto &pair, newSwitchContext.caseValuesMap()) {
                foreach (ConstantValue value, pair.second) {
                    body->addStatement(std::make_unique<likec::CaseLabel>(
                        std::make_unique<likec::IntegerConstant>(value, newSwitchContext.valueType())));
                }
                const BasicBlock *target = nullptr;
                foreach (const auto &entry, *jumpTable) {
                    if (entry.address() == pair.first) target = entry.basicBlock();
                }
                if (target) {
                    body->addStatement(makeJump(target, nullptr, exitBB, continueBB));
                } else {
                    body->addStatement(std::make_unique<likec::Goto>(
                        std::make_unique<likec::IntegerConstant>(
                            pair.first,
                            tree().makeIntegerType(tree().pointerSize(), true))));
                }
            }

            /*
             * The basic block for the values out of bounds can be a part of
             * another region, like the basic blocks above.
             */
            if (witch->boundsCheckNode() && !witch->defaultBasicBlock()) {
                const Jump *check = witch->boundsCheckNode()->basicBlock()->getJump();
                const JumpTarget &target = check->thenTarget().basicBlock() == switchBB ? check->elseTarget()
                                                                                        : check->thenTarget();

                if (!target.basicBlock() || target.basicBlock() != exitBB) {
                    if (!body->statements().empty()) {
                        const auto *last = body->statements().back().get();
                        if (!last->is<likec::Break>() && !last->is<likec::Goto>() && !last->is<likec::Return>() &&
                            !last->is<likec::Continue>()) {
                            if (auto jump = makeJump(exitBB, nullptr, exitBB, continueBB)) body->addStatement(std::move(jump));
                        }
                    }
                    if (auto jump = makeJump(check, target, nullptr, exitBB, continueBB)) {
                        body->addStatement(std::make_unique<likec::DefaultLabel>());
                        body->addStatement(std::move(jump));
                    }
                }
            }

            /* Generate the switch. */
            block->addStatement(std::make_unique<likec::Switch>(std::move(expression), std::move(body)));

            /* Generate a jump to the exit basic block, if it's not the nextBB. */
            if (auto jump = makeJump(exitBB, nextBB, breakBB, continueBB)) {
                block->addStatement(std::move(jump));
            }

            break;
        }
        default:
            unreachable();
        }
        break;
    }
    default:
        unreachable();
    }
}

bool DefinitionGenerator::hasStatements(const BasicBlock *basicBlock) {
    foreach (const ir::Statement *statement, basicBlock->statements()) {
        if (const auto *assignment = statement->asAssignment()) {
            if (!nc::contains(hookStatements_, statement) && liveness_.isLive(assignment->left()) &&
                !isSubstituted(assignment->left())) {
                return true;
            }
        } else if (statement->asCall() || statement->kind() == ir::Statement::INLINE_ASSEMBLY) {
            return true;
        }
    }
    return false;
}

bool DefinitionGenerator::hasEffect(const BasicBlock *basicBlock, const BasicBlock *other) {
    foreach (const auto *statement, basicBlock->statements()) {
        if (statement->asCall() || statement->kind() == Statement::INLINE_ASSEMBLY) return true;
        const auto *assignment = statement->asAssignment();
        if (!assignment || nc::contains(hookStatements_, statement) || !liveness_.isLive(assignment->left()) ||
            isSubstituted(assignment->left())) continue;

        const auto *variable = parent().variables().getVariable(assignment->left());
        if (!variable || !variable->isLocal() || variable->isFrameObject()) return true;

        // Look for a use of the previous value of the variable.
        boost::unordered_map<const Statement *, bool> accesses; // Whether the statement only writes the variable.
        foreach (const auto &termAndLocation, variable->termsAndLocations()) {
            const auto *term = termAndLocation.term;
            if (!term->statement() || !liveness_.isLive(term)) continue;
            const bool isWrite = term->isWrite() && termAndLocation.location.covers(variable->memoryLocation());
            const auto i = accesses.insert(std::make_pair(term->statement(), isWrite)).first;
            i->second = i->second && isWrite;
        }
        std::vector<const BasicBlock *> queue(1, other);
        boost::unordered_set<const BasicBlock *> visited;
        while (!queue.empty()) {
            const auto *next = queue.back();
            queue.pop_back();
            if (!visited.insert(next).second) continue;
            bool isWritten = false;
            foreach (const auto *use, next->statements()) {
                const auto i = accesses.find(use);
                if (i == accesses.end()) continue;
                if (!i->second) return true;
                isWritten = true;
                break;
            }
            if (isWritten) continue;
            foreach (const auto *successor, cfg_->getSuccessors(next)) {
                queue.push_back(successor);
            }
        }
    }
    return false;
}

bool DefinitionGenerator::hasEffectOutOfBounds(const cflow::Switch *witch) {
    if (!witch->boundsCheckNode() || !liveness_.isLive(witch->boundsCheckTerm())) return false;
    const auto *switchBB = witch->switchNode()->basicBlock();
    const auto *check = witch->boundsCheckNode()->basicBlock()->getJump();
    const auto *other = check->thenTarget().basicBlock() == switchBB ? check->elseTarget().basicBlock()
                                                                     : check->thenTarget().basicBlock();
    return other ? hasEffect(switchBB, other) : hasStatements(switchBB);
}

void DefinitionGenerator::findUnstableIndexes() {
    boost::unordered_set<const Jump *> jumps;

    auto addIndex = [&](const Jump *jump, const Term *index, SmallBitSize size) {
        auto declaration = std::make_unique<likec::VariableDeclaration>(
            indexes_.empty() ? QString(QLatin1String("index")) : QString(QLatin1String("index%1")).arg(indexes_.size() + 1),
            tree().makeIntegerType(size, true));
        indexes_[jump] = declaration.get();
        savedIndexes_[index->statement()].push_back(std::make_pair(index, declaration.get()));
        definition()->block()->addDeclaration(std::move(declaration));
    };

    foreach (const auto *node, graph_.nodes()) {
        const auto *region = node->as<cflow::Region>();
        const auto *witch = region ? region->as<cflow::Switch>() : nullptr;
        if (!witch) continue;
        const auto *jump = witch->switchNode()->basicBlock()->getJump();
        jumps.insert(jump);
        const bool isStable = canBeMoved(witch->switchTerm(), jump);
        if (!witch->boundsCheckNode() || !liveness_.isLive(witch->boundsCheckTerm())) {
            if (!isStable) addIndex(jump, witch->switchTerm(), witch->switchTerm()->size());
        } else if (!isStable || (hasEffectOutOfBounds(witch) &&
                                 !canBeMoved(witch->boundsCheckTerm(), witch->boundsCheckNode()->basicBlock()->getJump()))) {
            addIndex(jump, witch->boundsCheckTerm(), witch->switchTerm()->size());
        }
    }
    foreach (const auto *basicBlock, function_->basicBlocks()) {
        const auto *jump = basicBlock->getJump();
        if (!jump || !jump->thenTarget().table() || nc::contains(jumps, jump)) continue;
        const auto access = misc::recognizeJumpTableAccess(jump->thenTarget().address(), dataflow_).entry;
        if (!access || !access.index() || !liveness_.isLive(access.index())) continue;
        if (!canBeMoved(access.index(), jump)) addIndex(jump, access.index(), access.index()->size());
    }
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeIndexAssignment(const SavedIndex &index) {
    return std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ASSIGN,
        std::make_unique<likec::VariableIdentifier>(index.second),
        std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, index.second->type(), makeExpression(index.first)));
}

void DefinitionGenerator::saveIndexes(const Statement *statement, likec::Block *block) {
    foreach (const auto &index, nc::find(savedIndexes_, statement)) {
        block->addStatement(std::make_unique<likec::ExpressionStatement>(makeIndexAssignment(index)));
    }
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeIndex(const Jump *jump, const Term *term, const likec::Type *type) {
    if (auto *declaration = nc::find(indexes_, jump)) return std::make_unique<likec::VariableIdentifier>(declaration);
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type, makeExpression(term));
}

void DefinitionGenerator::makeStatements(const std::vector<cflow::Node *> &nodes, likec::Block *block, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB, SwitchContext &switchContext) {
    if (nodes.empty()) {
        return;
    }
    for (std::size_t i = 0, last = nodes.size() - 1; i != last; ++i) {
        makeStatements(nodes[i], block, nodes[i + 1]->getEntryBasicBlock(), breakBB, continueBB, switchContext);
    }
    makeStatements(nodes.back(), block, nextBB, breakBB, continueBB, switchContext);
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeExpression(const cflow::Node *node, likec::Block *block, const BasicBlock *thenBB, const BasicBlock *elseBB, SwitchContext &switchContext) {
    assert(node != nullptr);
    assert(thenBB != nullptr);
    assert(elseBB != nullptr);
    assert(node->isCondition() && "Can only generate expressions from condition nodes.");

    std::unique_ptr<likec::Expression> result;

    if (const cflow::BasicNode *basicNode = node->as<cflow::BasicNode>()) {
        if (block) {
            addLabels(basicNode->basicBlock(), block, switchContext);
        }

        foreach (const ir::Statement *statement, basicNode->basicBlock()->statements()) {
            std::unique_ptr<likec::Expression> expression;

            auto addExpression = [&]() {
                if (!expression) return;
                if (!result) {
                    result = std::move(expression);
                } else {
                    result = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::COMMA,
                        std::move(result), std::move(expression));
                }
            };

            if (block) {
                saveIndexes(statement, block);
            } else {
                foreach (const auto &index, nc::find(savedIndexes_, statement)) {
                    expression = makeIndexAssignment(index);
                    addExpression();
                    expression.reset();
                }
            }

            if (const Jump *jump = statement->asJump()) {
                assert(jump == basicNode->basicBlock()->getJump());

                expression = makeExpression(jump->condition());

                assert((jump->thenTarget().basicBlock() == thenBB && jump->elseTarget().basicBlock() == elseBB) ||
                       (jump->thenTarget().basicBlock() == elseBB && jump->elseTarget().basicBlock() == thenBB));

                if (jump->thenTarget().basicBlock() != thenBB) {
                    expression = std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::LOGICAL_NOT,
                                                                        std::move(expression));
                }
            } else if (auto stmt = makeStatement(statement, nullptr, nullptr, nullptr)) {
                if (block) {
                    block->addStatement(std::move(stmt));
                } else if (likec::ExpressionStatement *expressionStatement = stmt->as<likec::ExpressionStatement>()) {
                    expression = expressionStatement->releaseExpression();
                }
            }

            addExpression();
        }
    } else if (const cflow::Region *region = node->as<cflow::Region>()) {
        assert(region->regionKind() == cflow::Region::COMPOUND_CONDITION);
        assert(region->nodes().size() == 2);

        /*
         * Distinguishing AND from OR:
         *
         * if (a || b) { then } { else }
         *
         * a -> then || b
         * b -> then || else
         *
         * if (a && b) { then } { else }
         *
         * a -> b || else
         * b -> then || else
         */

        const cflow::Node *n = region->nodes()[0];
        while (const cflow::Region *r = n->as<cflow::Region>()) {
            assert(r->regionKind() == cflow::Region::COMPOUND_CONDITION);
            assert(r->nodes().size() == 2);
            n = r->nodes()[1];
        }

        const cflow::BasicNode *b = n->as<cflow::BasicNode>();
        assert(b != nullptr);

        const Jump *j = b->basicBlock()->getJump();
        assert(j != nullptr);

        if (j->thenTarget().basicBlock() == thenBB || j->elseTarget().basicBlock() == thenBB) {
            auto left  = makeExpression(region->nodes()[0], block, thenBB, region->nodes()[1]->getEntryBasicBlock(), switchContext);
            auto right = makeExpression(region->nodes()[1], nullptr, thenBB, elseBB, switchContext);

            result = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::LOGICAL_OR,
                std::move(left), std::move(right));
        } else if (j->thenTarget().basicBlock() == elseBB || j->elseTarget().basicBlock() == elseBB) {
            auto left  = makeExpression(region->nodes()[0], block, region->nodes()[1]->getEntryBasicBlock(), elseBB, switchContext);
            auto right = makeExpression(region->nodes()[1], nullptr, thenBB, elseBB, switchContext);

            result = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::LOGICAL_AND,
                std::move(left), std::move(right));
        } else {
            assert(!"First component of compound condition must contain a jump to thenBB or elseBB.");
        }
    } else {
        assert(!"Node must be a basic block node or a region.");
    }

    assert(result != nullptr && "Something is very wrong.");

    return result;
}

std::unique_ptr<likec::Statement> DefinitionGenerator::makeStatement(const Statement *statement, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB) {
    assert(statement);

    if (nc::contains(hookStatements_, statement)) {
        return nullptr;
    }

    auto result = doMakeStatement(statement, nextBB, breakBB, continueBB);

    if (result != nullptr) {
        class StatementSetter {
            const ir::Statement *statement_;

        public:
            StatementSetter(const ir::Statement *statement): statement_(statement) {
                assert(statement != nullptr);
            }

            void operator()(likec::TreeNode *node) {
                if (auto stmt = node->as<likec::Statement>()) {
                    if (stmt->statement() == nullptr) {
                        stmt->setStatement(statement_);
                        stmt->callOnChildren(*this);
                    }
                }
            }
        };

        StatementSetter setter(statement);
        setter(result.get());
    }

    return result;
}

std::unique_ptr<likec::Statement> DefinitionGenerator::doMakeStatement(const Statement *statement, const BasicBlock *nextBB, const BasicBlock *breakBB, const BasicBlock *continueBB) {
    switch (statement->kind()) {
        case Statement::INLINE_ASSEMBLY: {
            return std::make_unique<likec::InlineAssembly>(
                statement->instruction() ? statement->instruction()->toString() : QString());
        }
        case Statement::ASSIGNMENT: {
            const Assignment *assignment = statement->asAssignment();

            if (!liveness_.isLive(assignment->left())) {
                return nullptr;
            }

            if (isSubstituted(assignment->left())) {
                return nullptr;
            }

            if (const auto *low = zeroExtendingWrite(assignment)) {
                if (low != assignment) {
                    return nullptr; // The high half was emitted with the low write.
                }
                auto variable = parent().variables().getVariable(low->left());
                auto left = std::make_unique<likec::VariableIdentifier>(makeVariableDeclaration(variable));
                left->setTerm(low->left());
                auto right = makeExpression(low->right());
                const auto castKind = isFloat(right.get()) ? likec::Typecast::REINTERPRET_CAST : likec::Typecast::STATIC_CAST;
                return std::make_unique<likec::ExpressionStatement>(
                    std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ASSIGN,
                        std::move(left), std::make_unique<likec::Typecast>(
                            castKind, tree().makeIntegerType(32, true), std::move(right))));
            }

            std::unique_ptr<likec::Expression> left(makeExpression(assignment->left()));
            std::unique_ptr<likec::Expression> right(makeExpression(assignment->right()));

            return std::make_unique<likec::ExpressionStatement>(
                std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ASSIGN,
                    std::move(left),
                    std::make_unique<likec::Typecast>(
                        likec::Typecast::REINTERPRET_CAST,
                        makeAccessType(assignment->left()),
                        std::move(right))));
        }
        case Statement::JUMP: {
            const Jump *jump = statement->asJump();

            if (jump->isConditional()) {
                auto thenJump = makeJump(jump, jump->thenTarget(), nextBB, breakBB, continueBB);
                auto elseJump = makeJump(jump, jump->elseTarget(), nextBB, breakBB, continueBB);
                auto condition = makeExpression(jump->condition());

                if (thenJump == nullptr) {
                    if (elseJump == nullptr) {
                        return nullptr;
                    } else {
                        std::swap(thenJump, elseJump);
                        condition = std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::LOGICAL_NOT, std::move(condition));
                    }
                }
                return std::make_unique<likec::If>(std::move(condition), std::move(thenJump), std::move(elseJump));
            } else {
                return makeJump(jump, jump->thenTarget(), nextBB, breakBB, continueBB);
            }
        }
        case Statement::CALL: {
            const Call *call = statement->asCall();

            std::unique_ptr<likec::Expression> target;

            auto targetValue = dataflow_.getValue(call->target());
            if (targetValue->abstractValue().isConcrete()) {
                if (auto functionDeclaration = parent().makeFunctionDeclaration(targetValue->abstractValue().asConcrete().value())) {
                    target = std::make_unique<likec::FunctionIdentifier>(functionDeclaration);
                    target->setTerm(call->target());
                }
            }

            if (!target) {
                target = makeExpression(call->target());
            }

            auto callOperator = std::make_unique<likec::CallOperator>(std::move(target));

            if (auto callSignature = parent().signatures().getSignature(call)) {
                callOperator->setComment(callSignature->comment());
                if (auto callHook = parent().hooks().getCallHook(call)) {
                    foreach (const auto &argument, callSignature->arguments()) {
                        callOperator->addArgument(makePrototypeValue(callHook->getArgumentTerm(argument.get())));
                    }

                    if (callSignature->returnValue()) {
                        const Term *returnValueTerm = callHook->getReturnValueTerm(callSignature->returnValue().get());

                        if (liveness_.isLive(returnValueTerm)) {
                            return std::make_unique<likec::ExpressionStatement>(
                                std::make_unique<likec::BinaryOperator>(
                                    likec::BinaryOperator::ASSIGN,
                                    makeExpression(returnValueTerm),
                                    std::make_unique<likec::Typecast>(
                                        likec::Typecast::REINTERPRET_CAST,
                                        makeAccessType(returnValueTerm),
                                        std::move(callOperator))));
                        }
                    }
                }
            }

            return std::make_unique<likec::ExpressionStatement>(std::move(callOperator));
        }
        case Statement::HALT: {
            return nullptr;
        }
        case Statement::TOUCH: {
            return nullptr;
        }
        case Statement::CALLBACK: {
            return nullptr;
        }
    }

    unreachable();
    return nullptr;
}

std::unique_ptr<likec::Statement> DefinitionGenerator::makeJump(const BasicBlock *target, const BasicBlock *nextBB,
                                                                const BasicBlock *breakBB,
                                                                const BasicBlock *continueBB) {
    if (target == nextBB) {
        return nullptr;
    } else if (target == breakBB) {
        return std::make_unique<likec::Break>();
    } else if (target == continueBB) {
        return std::make_unique<likec::Continue>();
    } else if (auto result = makeSharedReturn(target)) {
        return result;
    } else {
        return std::make_unique<likec::Goto>(
                std::make_unique<likec::LabelIdentifier>(makeLabel(target)));
    }
}

std::unique_ptr<likec::Statement> DefinitionGenerator::makeSharedReturn(const BasicBlock *basicBlock) {
    const auto *jump = basicBlock->getJump();
    if (!jump || !jump->isUnconditional() || !jump->thenTarget().address() || jump->thenTarget().table() ||
        !dflow::isReturnAddress(jump->thenTarget().address(), dataflow_) || hasStatements(basicBlock)) return nullptr;

    auto result = makeJump(jump, jump->thenTarget(), nullptr, nullptr, nullptr);

    // Do not repeat long computations.
    std::size_t size = 0;
    std::function<void(likec::TreeNode *)> count = [&](likec::TreeNode *node) {
        ++size;
        node->callOnChildren(count);
    };
    count(result.get());
    return size <= 12 ? std::move(result) : nullptr;
}

std::unique_ptr<likec::Statement> DefinitionGenerator::makeJump(const Jump *jump, const JumpTarget &target,
                                                                const BasicBlock *nextBB, const BasicBlock *breakBB,
                                                                const BasicBlock *continueBB) {
    assert(jump != nullptr);

    if (target.basicBlock()) {
        return makeJump(target.basicBlock(), nextBB, breakBB, continueBB);
    } else if (target.address()) {
        if (dflow::isReturnAddress(target.address(), dataflow_)) {
            if (signature()->returnValue()) {
                if (auto returnHook = parent().hooks().getReturnHook(jump)) {
                    return std::make_unique<likec::Return>(
                        makePrototypeValue(returnHook->getReturnValueTerm(signature()->returnValue().get())));
                }
            }
            return std::make_unique<likec::Return>();
        }
        if (target.table()) {
            if (const auto *basicBlock = misc::getOnlyTableTarget(jump, dataflow_)) {
                return makeJump(basicBlock, nextBB, breakBB, continueBB);
            }
            if (auto witch = makeSwitch(jump, target, nextBB, continueBB)) return witch;
        }
        const auto &address = dataflow_.getValue(target.address())->abstractValue();
        if (address.isConcrete()) {
            // Not a string, even if one has the same address in a low-based image.
            return std::make_unique<likec::Goto>(std::make_unique<likec::IntegerConstant>(
                address.asConcrete(), tree().makeIntegerType(address.size(), true)));
        }
        return std::make_unique<likec::Goto>(makeExpression(target.address()));
    } else {
        return std::make_unique<likec::Goto>(std::make_unique<likec::String>(QLatin1String("???")));
    }
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeTableElement(const Dereference *dereference) {
    const auto *type = parent().makeType(parent().types().getType(dereference));
    if (!dereference->isRead() || !type->isScalar() || type->size() % CHAR_BIT || type->size() > 64) return nullptr;
    const ByteSize size = type->size() / CHAR_BIT;

    // The address is a sum of the address of a table and an offset. A
    // literal alone is more likely an offset of a member of a structure.
    ByteAddr base = 0;
    bool hasAddress = false;
    const Term *offset = nullptr;
    std::vector<const Term *> summands(1, dereference->address());
    for (std::size_t i = 0; i < summands.size(); ++i) {
        const auto *term = summands[i];
        const auto &value = dataflow_.getValue(term)->abstractValue();
        if (value.isConcrete()) {
            hasAddress = hasAddress || !term->asConstant();
            base += value.asConcrete().value();
        } else if (isLocalAddress(term)) {
            return nullptr;
        } else if (const auto *substitute = liveness_.isLive(term) ? getSubstitute(term) : nullptr) {
            summands.push_back(substitute);
        } else if (term->asBinaryOperator() && term->asBinaryOperator()->operatorKind() == BinaryOperator::ADD) {
            summands.push_back(term->asBinaryOperator()->left());
            summands.push_back(term->asBinaryOperator()->right());
        } else if (offset) {
            return nullptr;
        } else {
            offset = term;
        }
    }
    if (!hasAddress || !offset) return nullptr;

    // The bits that the offset can have limit the size of the table.
    const auto maxOffset = dataflow_.getValue(offset)->abstractValue().oneBits();
    const bool limited = !(maxOffset >> (offset->size() - 1) & 1);

    // The sum of a pointer and a constant refers to a member of a structure.
    const bool computed = offset->asUnaryOperator() || offset->asBinaryOperator();
    if (!limited && !computed && parent().types().getType(offset)->isPointer()) return nullptr;

    auto *table = parent().makeConstantTable(base, type, limited ? boost::make_optional<ByteSize>(maxOffset + size) : boost::none);
    if (!table) return nullptr;
    const auto *elementType = table->type()->as<likec::PointerType>()->as<likec::ArrayType>()->elementType();

    // Find the index of the element.
    std::unique_ptr<likec::Expression> index;
    if (elementType->size() == type->size()) {
        ConstantValue scale = 1;
        const auto *factor = offset;
        if (const auto *binary = offset->asBinaryOperator()) {
            const auto &right = dataflow_.getValue(binary->right())->abstractValue();
            if (right.isConcrete() && binary->operatorKind() == BinaryOperator::SHL && right.asConcrete().value() < 16) {
                scale = ConstantValue(1) << right.asConcrete().value();
                factor = binary->left();
            } else if (right.isConcrete() && binary->operatorKind() == BinaryOperator::MUL) {
                scale = right.asConcrete().value();
                factor = binary->left();
            }
        }
        if (scale && scale % size == 0) {
            index = makeExpression(factor);
            if (parent().types().getType(factor)->isPointer()) {
                // The program keeps other values in the same variable.
                index = std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                    tree().makeIntegerType(factor->size(), true), std::move(index));
            }
            if (scale != static_cast<ConstantValue>(size)) {
                index = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::MUL, std::move(index),
                    std::make_unique<likec::IntegerConstant>(scale / size, tree().makeIntegerType(tree().intSize(), false)));
            }
        }
    }
    if (index) {
        std::unique_ptr<likec::Expression> element = std::make_unique<likec::BinaryOperator>(
            likec::BinaryOperator::ARRAY_SUBSCRIPT, std::make_unique<likec::VariableIdentifier>(table), std::move(index));
        if (type == elementType) return element;
        return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type, std::move(element));
    }
    return std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::DEREFERENCE,
        std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, tree().makePointerType(type),
            std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ADD,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                    tree().makeIntegerType(tree().pointerSize(), false), std::make_unique<likec::VariableIdentifier>(table)),
                makeExpression(offset))));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makePrototypeValue(const Term *term) {
    auto value = makeExpression(term);
    const auto *type = parent().makePrototypeType(term);
    if (type == parent().makeType(parent().types().getType(term))) return value;
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type, std::move(value));
}

bool DefinitionGenerator::isFloat(const likec::Expression *expression) {
    return likec::TypeCalculator(tree()).getType(expression)->isFloat();
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeSubstitute(const Term *term, const Term *value) {
    auto result = makeExpression(value);
    if (floatVariables_.empty() || !isFloat(result.get()) || makeAccessType(term)->isFloat()) return result;

    const auto size = likec::TypeCalculator(tree()).getType(result.get())->size();
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, tree().makeIntegerType(size, true), std::move(result));
}

const likec::Type *DefinitionGenerator::makeAccessType(const Term *term) {
    if (dataflow_.getMemoryLocation(term) && nc::contains(floatVariables_, parent().variables().getVariable(term))) {
        return tree().makeFloatType(term->size());
    }
    return parent().makeType(parent().types().getType(term));
}

void DefinitionGenerator::findFloatVariables() {
    enum Use {
        COPY,  ///< The value only goes to or comes from another place.
        FLOAT, ///< Something needs a floating-point number.
        OTHER  ///< Something needs an integer, an address, or a part of the value.
    };
    struct Uses {
        bool isFloat;
        bool isOther;

        Uses(): isFloat(false), isOther(false) {}
    };
    boost::unordered_map<const vars::Variable *, Uses> variables;
    std::vector<std::pair<const vars::Variable *, const vars::Variable *>> copies;

    const auto getVariable = [&](const Term *term) -> const vars::Variable * {
        return dataflow_.getMemoryLocation(term) ? parent().variables().getVariable(term) : nullptr;
    };
    const auto addUse = [&](const Term *term, Use use) {
        const auto *variable = getVariable(term);
        if (!variable || !liveness_.isLive(term)) return;
        auto &uses = variables[variable];
        const bool isWhole = dataflow_.getMemoryLocation(term) == variable->memoryLocation();
        uses.isFloat |= isWhole && use == FLOAT;
        uses.isOther |= !isWhole || use == OTHER;
    };
    std::function<void(const Term *, Use)> addUses = [&](const Term *term, Use use) {
        if (const auto *unary = term->asUnaryOperator()) {
            switch (unary->operatorKind()) {
                case UnaryOperator::FLOAT_VALUE:
                case UnaryOperator::BITS_TO_FLOAT:
                case UnaryOperator::FLOAT_TO_BITS:
                    return addUses(unary->operand(), use);
                case UnaryOperator::FLOAT_NEGATE:
                case UnaryOperator::FLOAT_ABS:
                case UnaryOperator::FLOAT_SQRT:
                case UnaryOperator::FLOAT_FLOOR:
                case UnaryOperator::FLOAT_CEIL:
                case UnaryOperator::FLOAT_TRUNC:
                case UnaryOperator::FLOAT_ROUND:
                case UnaryOperator::FLOAT_CONVERT:
                case UnaryOperator::FLOAT_TO_SIGNED:
                case UnaryOperator::FLOAT_TO_UNSIGNED:
                case UnaryOperator::FLOAT_IS_NAN:
                    return addUses(unary->operand(), FLOAT);
                default:
                    return addUses(unary->operand(), OTHER);
            }
        }
        if (const auto *binary = term->asBinaryOperator()) {
            const bool isFloat = binary->operatorKind() >= BinaryOperator::FLOAT_ADD && binary->operatorKind() <= BinaryOperator::FLOAT_UNORDERED;
            addUses(binary->left(), isFloat ? FLOAT : OTHER);
            addUses(binary->right(), isFloat ? FLOAT : OTHER);
            return;
        }
        addUse(term, use);
        term->callOnChildren([&](const Term *child) { addUses(child, OTHER); });
    };
    // What an assignment says about the variable on its left side.
    const auto getValueUse = [](const Term *term) {
        while (const auto *unary = term->asUnaryOperator()) {
            switch (unary->operatorKind()) {
                case UnaryOperator::FLOAT_VALUE:
                case UnaryOperator::BITS_TO_FLOAT:
                case UnaryOperator::FLOAT_TO_BITS:
                    term = unary->operand();
                    continue;
                case UnaryOperator::FLOAT_TO_SIGNED:
                case UnaryOperator::FLOAT_TO_UNSIGNED:
                case UnaryOperator::FLOAT_IS_NAN:
                    return OTHER;
                default:
                    return unary->operatorKind() >= UnaryOperator::FLOAT_NEGATE ? FLOAT : OTHER;
            }
        }
        if (const auto *binary = term->asBinaryOperator()) {
            return binary->operatorKind() >= BinaryOperator::FLOAT_ADD && binary->operatorKind() <= BinaryOperator::FLOAT_FMA ? FLOAT : OTHER;
        }
        return term->isRead() || term->asConstant() ? COPY : OTHER;
    };
    const auto addPrototype = [&](const Term *term) {
        addUse(term, parent().makePrototypeType(term)->isFloat() ? FLOAT : OTHER);
    };

    foreach (const auto *basicBlock, function_->basicBlocks()) {
        foreach (const auto *statement, basicBlock->statements()) {
            if (const auto *assignment = statement->asAssignment()) {
                // The hooks only mark the arguments and the results.
                if (!liveness_.isLive(assignment->left()) || nc::contains(hookStatements_, statement)) continue;
                addUse(assignment->left(), getValueUse(assignment->right()));
                assignment->left()->callOnChildren([&](const Term *child) { addUses(child, OTHER); });
                addUses(assignment->right(), COPY);

                const auto *source = assignment->right();
                while (const auto *unary = source->asUnaryOperator()) source = unary->operand();
                const auto *from = source->isRead() ? getVariable(source) : nullptr;
                const auto *to = getVariable(assignment->left());
                if (from && to && from != to) copies.push_back(std::make_pair(from, to));
            } else if (const auto *jump = statement->asJump()) {
                if (jump->condition()) addUses(jump->condition(), OTHER);
                if (jump->thenTarget().address()) addUses(jump->thenTarget().address(), OTHER);
                if (jump->elseTarget().address()) addUses(jump->elseTarget().address(), OTHER);
                const auto *hook = signature()->returnValue() ? parent().hooks().getReturnHook(jump) : nullptr;
                if (hook) addPrototype(hook->getReturnValueTerm(signature()->returnValue().get()));
            } else if (const auto *call = statement->asCall()) {
                addUses(call->target(), OTHER);
                const auto callSignature = parent().signatures().getSignature(call);
                const auto *hook = callSignature ? parent().hooks().getCallHook(call) : nullptr;
                if (!hook) continue;
                foreach (const auto &argument, callSignature->arguments()) addPrototype(hook->getArgumentTerm(argument.get()));
                if (callSignature->returnValue()) addPrototype(hook->getReturnValueTerm(callSignature->returnValue().get()));
            }
        }
    }
    if (const auto *hook = parent().hooks().getEntryHook(function_)) {
        foreach (const auto &argument, signature()->arguments()) addPrototype(hook->getArgumentTerm(argument.get()));
    }

    // Copies have the same type.
    bool changed;
    do {
        changed = false;
        foreach (const auto &copy, copies) {
            auto &from = variables[copy.first], &to = variables[copy.second];
            if (from.isFloat && !from.isOther && !to.isFloat && !to.isOther) to.isFloat = changed = true;
            if (to.isFloat && !to.isOther && !from.isFloat && !from.isOther) from.isFloat = changed = true;
        }
    } while (changed);

    foreach (const auto &variableAndUses, variables) {
        const auto *variable = variableAndUses.first;
        const auto size = variable->memoryLocation().size();
        if (variableAndUses.second.isFloat && !variableAndUses.second.isOther && variable->isLocal() &&
            !variable->isFrameObject() && (size == 32 || size == 64) && !parent().makeVariableType(variable)->isFloat()) {
            floatVariables_.insert(variable);
        }
    }
}

std::unique_ptr<likec::Statement> DefinitionGenerator::makeSwitch(const Jump *jump, const JumpTarget &target,
                                                                  const BasicBlock *nextBB, const BasicBlock *continueBB) {
    assert(target.address() && target.table());

    const auto access = misc::recognizeJumpTableAccess(target.address(), dataflow_).entry;
    if (!access || !access.index() || !liveness_.isLive(access.index())) return nullptr;

    // Keep the order of the cases.
    std::vector<std::pair<const BasicBlock *, std::vector<ConstantValue>>> cases;
    ConstantValue value = 0;
    foreach (const auto &entry, *target.table()) {
        if (!entry.basicBlock()) {
            // The program never uses this value.
            ++value;
            continue;
        }
        auto i = std::find_if(cases.begin(), cases.end(),
            [&](const std::pair<const BasicBlock *, std::vector<ConstantValue>> &pair) { return pair.first == entry.basicBlock(); });
        if (i == cases.end()) i = cases.insert(cases.end(), std::make_pair(entry.basicBlock(), std::vector<ConstantValue>()));
        i->second.push_back(value++);
    }

    const auto *valueType = tree().makeIntegerType(access.index()->size(), true);
    auto body = std::make_unique<likec::Block>();
    foreach (const auto &pair, cases) {
        foreach (ConstantValue caseValue, pair.second) {
            body->addStatement(std::make_unique<likec::CaseLabel>(std::make_unique<likec::IntegerConstant>(caseValue, valueType)));
        }
        body->addStatement(makeJump(pair.first, nullptr, nextBB, continueBB));
    }
    return std::make_unique<likec::Switch>(makeIndex(jump, access.index(), valueType), std::move(body));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeExpression(const Term *term) {
    assert(term != nullptr);

    auto result = doMakeExpression(term);
    assert(result != nullptr);

    class TermSetter {
        const ir::Term *term_;

    public:
        TermSetter(const ir::Term *term): term_(term) {
            assert(term != nullptr);
        }

        void operator()(likec::TreeNode *node) {
            if (auto expression = node->as<likec::Expression>()) {
                if (expression->term() == nullptr) {
                    expression->setTerm(term_);
                    expression->callOnChildren(*this);
                }
            }
        }
    };

    TermSetter setter(term);
    setter(result.get());

    return result;
}

std::unique_ptr<likec::Expression> DefinitionGenerator::doMakeExpression(const Term *term) {
#ifdef NC_PREFER_CONSTANTS_TO_EXPRESSIONS
    if (term->isRead()) {
        const dflow::Value *value = dataflow_.getValue(term);

        if (value->abstractValue().isConcrete()) {
            return makeConstant(term, value->abstractValue().asConcrete());
        }
    }
#endif

    if (isLocalAddress(term)) {
        if (auto address = makeSharedVariableAddress(term)) {
            return address;
        }
    }

    if (term->isRead()) {
        if (const Term *substitute = getSubstitute(term)) {
            return makeSubstitute(term, substitute);
        }
        if (const Term *whole = getSubstitutedDefinition(term)) {
            // An instruction reads the low part of a register, and often
            // another one wrote only this part.
            const auto *extension = whole->asUnaryOperator();
            if (extension && extension->operand()->size() >= term->size() &&
                (extension->operatorKind() == UnaryOperator::ZERO_EXTEND ||
                 extension->operatorKind() == UnaryOperator::SIGN_EXTEND) &&
                parent().makeType(parent().types().getType(extension->operand()))->isInteger()) whole = extension->operand();
            return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                parent().makeType(parent().types().getType(term)), makeSubstitute(term, whole));
        }
    }

    if (parent().variables().getVariable(term)) {
        return makeVariableAccess(term);
    }

    switch (term->kind()) {
        case Term::INT_CONST: {
            return makeConstant(term, term->asConstant()->value());
        }
        case Term::INTRINSIC: {
            return doMakeExpression(term->as<Intrinsic>());
        }
        case Term::MEMORY_LOCATION_ACCESS: {
            assert(!"The term must belong to a variable.");
            return nullptr;
        }
        case Term::DEREFERENCE: {
            assert(!dataflow_.getMemoryLocation(term) && "The term must belong to a variable.");

            auto dereference = term->asDereference();
            auto type = parent().types().getType(dereference);
            auto addressType = parent().types().getType(dereference->address());

            if (auto element = makeTableElement(dereference)) return element;

            return std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::DEREFERENCE,
                std::make_unique<likec::Typecast>(
                    likec::Typecast::REINTERPRET_CAST,
                    tree().makePointerType(addressType->size(), parent().makeType(type)),
                    makeExpression(dereference->address())));
        }
        case Term::UNARY_OPERATOR: {
            return doMakeExpression(term->asUnaryOperator());
        }
        case Term::BINARY_OPERATOR: {
            return doMakeExpression(term->asBinaryOperator());
        }
        case Term::HELPER: {
            return doMakeExpression(term->asHelper());
        }
        default: {
            unreachable();
            return nullptr;
        }
    }
}

std::unique_ptr<likec::Expression> DefinitionGenerator::doMakeExpression(const UnaryOperator *unary) {
    std::unique_ptr<likec::Expression> operand;
    switch (unary->operatorKind()) {
        case UnaryOperator::FLOAT_NEGATE:
        case UnaryOperator::FLOAT_SQRT:
        case UnaryOperator::FLOAT_ABS:
        case UnaryOperator::FLOAT_FLOOR:
        case UnaryOperator::FLOAT_CEIL:
        case UnaryOperator::FLOAT_TRUNC:
        case UnaryOperator::FLOAT_ROUND:
        case UnaryOperator::FLOAT_IS_NAN:
        case UnaryOperator::FLOAT_TO_SIGNED:
        case UnaryOperator::FLOAT_TO_UNSIGNED:
        case UnaryOperator::FLOAT_CONVERT:
            operand = makeFloatExpression(unary->operand());
            break;
        default:
            operand = makeExpression(unary->operand());
            break;
    }

    switch (unary->operatorKind()) {
        case UnaryOperator::FLOAT_VALUE:
            return operand;
        case UnaryOperator::BITS_TO_FLOAT: {
            if (!parent().makeType(parent().types().getType(unary))->isFloat()) return operand;
            if (isFloat(operand.get())) return operand;
            auto type = tree().makeFloatType(unary->size());
            const auto &bits = dataflow_.getValue(unary->operand())->abstractValue();
            if (bits.isConcrete()) return std::make_unique<likec::FloatingConstant>(bits.asConcrete(), type);
            auto call = makeIntrinsicCall(QLatin1String(unary->size() == 32 ?
                "std::bit_cast<float>" : "std::bit_cast<double>"), type);
            call->addArgument(std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                tree().makeIntegerType(unary->size(), true), std::move(operand)));
            return call;
        }
        case UnaryOperator::FLOAT_TO_BITS: {
            if (!isFloat(operand.get())) return operand;
            if (parent().makeType(parent().types().getType(unary))->isFloat()) return operand;
            if (const auto *literal = operand->as<likec::FloatingConstant>()) {
                if (literal->bits().size() == unary->size()) {
                    return std::make_unique<likec::IntegerConstant>(literal->bits(),
                        tree().makeIntegerType(unary->size(), true));
                }
            }
            auto call = makeIntrinsicCall(QLatin1String(unary->size() == 32 ?
                "std::bit_cast<uint32_t>" : "std::bit_cast<uint64_t>"), tree().makeIntegerType(unary->size(), true));
            call->addArgument(std::move(operand));
            return call;
        }
        case UnaryOperator::FLOAT_NEGATE:
            return makeFloatResult(unary, std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::NEGATION, std::move(operand)));
        case UnaryOperator::FLOAT_SQRT:
        case UnaryOperator::FLOAT_ABS:
        case UnaryOperator::FLOAT_FLOOR:
        case UnaryOperator::FLOAT_CEIL:
        case UnaryOperator::FLOAT_TRUNC:
        case UnaryOperator::FLOAT_ROUND: {
            const char *name;
            switch (unary->operatorKind()) {
                case UnaryOperator::FLOAT_SQRT: name = "std::sqrt"; break;
                case UnaryOperator::FLOAT_ABS: name = "std::fabs"; break;
                case UnaryOperator::FLOAT_FLOOR: name = "std::floor"; break;
                case UnaryOperator::FLOAT_CEIL: name = "std::ceil"; break;
                case UnaryOperator::FLOAT_TRUNC: name = "std::trunc"; break;
                case UnaryOperator::FLOAT_ROUND: name = "std::round"; break;
                default: unreachable();
            }
            auto call = makeIntrinsicCall(QLatin1String(name), tree().makeFloatType(unary->size()));
            call->addArgument(std::move(operand));
            return makeFloatResult(unary, std::move(call));
        }
        case UnaryOperator::FLOAT_IS_NAN: {
            auto call = makeIntrinsicCall(QLatin1String("std::isnan"), tree().makeIntegerType(1, true));
            call->addArgument(std::move(operand));
            return call;
        }
        case UnaryOperator::FLOAT_TO_SIGNED:
        case UnaryOperator::FLOAT_TO_UNSIGNED:
            return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                tree().makeIntegerType(unary->size(), unary->operatorKind() == UnaryOperator::FLOAT_TO_UNSIGNED),
                std::move(operand));
        case UnaryOperator::FLOAT_FROM_SIGNED:
        case UnaryOperator::FLOAT_FROM_UNSIGNED:
        case UnaryOperator::FLOAT_CONVERT: {
            if (unary->operatorKind() != UnaryOperator::FLOAT_CONVERT) {
                auto input = tree().makeIntegerType(unary->operand()->size(),
                    unary->operatorKind() == UnaryOperator::FLOAT_FROM_UNSIGNED);
                operand = std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, input, std::move(operand));
            }
            return makeFloatResult(unary, std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                tree().makeFloatType(unary->size()), std::move(operand)));
        }
        case UnaryOperator::BIT_REVERSE:
        case UnaryOperator::BYTE_SWAP: {
            const char *name;
            if (unary->operatorKind() == UnaryOperator::BIT_REVERSE) {
                name = unary->size() == 64 ? "__builtin_bitreverse64" : "__builtin_bitreverse32";
            } else {
                name = unary->size() == 64 ? "__builtin_bswap64" :
                       unary->size() == 32 ? "__builtin_bswap32" : "__builtin_bswap16";
            }
            auto call = makeIntrinsicCall(QLatin1String(name), tree().makeIntegerType(unary->size(), true));
            call->addArgument(std::move(operand));
            return call;
        }
        case UnaryOperator::COUNT_LEADING_ZEROS: {
            // C++20 defines the zero case and selects the width from the
            // unsigned input. The library function itself returns int.
            auto word = tree().makeIntegerType(unary->size(), true);
            auto call = makeIntrinsicCall(QLatin1String("std::countl_zero"), tree().makeIntegerType(32, false));
            call->addArgument(std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                              word, std::move(operand)));
            return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, word, std::move(call));
        }
        case UnaryOperator::NOT: {
            const types::Type *operandType = parent().types().getType(unary->operand());
            return std::make_unique<likec::UnaryOperator>(
                likec::UnaryOperator::BITWISE_NOT,
                std::make_unique<likec::Typecast>(
                    likec::Typecast::REINTERPRET_CAST,
                    tree().makeIntegerType(operandType->size(), operandType->isUnsigned()), std::move(operand)));
        }
        case UnaryOperator::NEGATION: {
            const types::Type *operandType = parent().types().getType(unary->operand());
            return std::make_unique<likec::UnaryOperator>(
                likec::UnaryOperator::NEGATION,
                std::make_unique<likec::Typecast>(
                    likec::Typecast::REINTERPRET_CAST,
                    tree().makeIntegerType(operandType->size(), operandType->isUnsigned()), std::move(operand)));
        }
        case UnaryOperator::SIGN_EXTEND: {
            return std::make_unique<likec::Typecast>(
                likec::Typecast::STATIC_CAST, tree().makeIntegerType(unary->size(), false),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(unary->operand()->size(), false),
                                                  std::move(operand)));
        }
        case UnaryOperator::ZERO_EXTEND: {
            return std::make_unique<likec::Typecast>(
                likec::Typecast::STATIC_CAST, tree().makeIntegerType(unary->size(), true),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(unary->operand()->size(), true),
                                                  std::move(operand)));
        }
        case UnaryOperator::TRUNCATE: {
            const types::Type *type = parent().types().getType(unary);
            const types::Type *operandType = parent().types().getType(unary->operand());
            return std::make_unique<likec::Typecast>(
                likec::Typecast::STATIC_CAST, tree().makeIntegerType(unary->size(), type->isUnsigned()),
                std::make_unique<likec::Typecast>(
                    likec::Typecast::REINTERPRET_CAST,
                    tree().makeIntegerType(unary->operand()->size(), operandType->isUnsigned()), std::move(operand)));
        }
        default:
            unreachable();
    }
}

std::unique_ptr<likec::Expression> DefinitionGenerator::doMakeExpression(const BinaryOperator *binary) {
    if (binary->operatorKind() == BinaryOperator::FLOAT_FMA) {
        auto product = binary->left()->asBinaryOperator();
        assert(product && product->operatorKind() == BinaryOperator::FLOAT_MUL);
        auto call = makeIntrinsicCall(QLatin1String("std::fma"), tree().makeFloatType(binary->size()));
        call->addArgument(makeFloatExpression(product->left()));
        call->addArgument(makeFloatExpression(product->right()));
        call->addArgument(makeFloatExpression(binary->right()));
        return makeFloatResult(binary, std::move(call));
    }

    const types::Type *leftType = parent().types().getType(binary->left());
    const types::Type *rightType = parent().types().getType(binary->right());

    const bool floats = binary->isFloat();
    std::unique_ptr<likec::Expression> left(floats ? makeFloatExpression(binary->left()) : makeExpression(binary->left()));
    std::unique_ptr<likec::Expression> right(floats ? makeFloatExpression(binary->right()) : makeExpression(binary->right()));

    // An immediate displacement added to a pointer is a byte offset.
    // In a low-based ELF it can also happen to index a printable string.
    if (binary->operatorKind() == BinaryOperator::ADD && leftType->isPointer() &&
        binary->right()->asConstant() && right->is<likec::String>()) {
        const auto &arch = parent().image().platform().architecture()->name();
        if (arch == QLatin1String("arm-le") || arch == QLatin1String("aarch64")) {
            right = std::make_unique<likec::IntegerConstant>(binary->right()->asConstant()->value().value(),
                tree().makeIntegerType(rightType->size(), rightType->isUnsigned()));
            right->setTerm(binary->right());
        }
    }

    switch (binary->operatorKind()) {
        case BinaryOperator::FLOAT_ADD:
            return makeFloatResult(binary, std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ADD, std::move(left), std::move(right)));
        case BinaryOperator::FLOAT_SUB:
            return makeFloatResult(binary, std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::SUB, std::move(left), std::move(right)));
        case BinaryOperator::FLOAT_MUL:
            return makeFloatResult(binary, std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::MUL, std::move(left), std::move(right)));
        case BinaryOperator::FLOAT_DIV:
            return makeFloatResult(binary, std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::DIV, std::move(left), std::move(right)));
        case BinaryOperator::FLOAT_EQUAL:
            return std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::EQ, std::move(left), std::move(right));
        case BinaryOperator::FLOAT_LESS:
            return std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::LT, std::move(left), std::move(right));
        case BinaryOperator::FLOAT_LESS_OR_EQUAL:
            return std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::LEQ, std::move(left), std::move(right));
        case BinaryOperator::FLOAT_UNORDERED: {
            auto call = makeIntrinsicCall(QLatin1String("std::isunordered"), tree().makeIntegerType(1, true));
            call->addArgument(std::move(left));
            call->addArgument(std::move(right));
            return call;
        }
        case BinaryOperator::AND:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::BITWISE_AND,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), leftType->isUnsigned()),
                                                  std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::OR:
            return std::make_unique<likec::BinaryOperator>(
                // The alignment of a recovered array is not that of the stack.
                dataflow_.getPointedFrameObject(binary->left()) || dataflow_.getPointedFrameObject(binary->right()) ?
                    likec::BinaryOperator::ADD : likec::BinaryOperator::BITWISE_OR,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), leftType->isUnsigned()),
                                                  std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::XOR:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::BITWISE_XOR,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), leftType->isUnsigned()),
                                                  std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::SHL:
            // Machine shifts retain the low bits even for negative operands.
            // Use an unsigned left operand so generated C++ can do the same.
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::SHL,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), true), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::SHR:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::SHR,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), true), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::SAR:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::SHR,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), false), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::ADD: {
            // C++ promotes narrow integers to signed int. A register ADD
            // with an extended operand wraps even at INT_MAX + 1.
            auto narrowExtension = [](const likec::Expression *expr) {
                const auto *op = expr->term() ? expr->term()->asUnaryOperator() : nullptr;
                return op && (op->operatorKind() == UnaryOperator::ZERO_EXTEND ||
                              op->operatorKind() == UnaryOperator::SIGN_EXTEND) &&
                       (op->operand()->size() == 8 || op->operand()->size() == 16);
            };
            const auto &arch = parent().image().platform().architecture()->name();
            const bool wrap = (binary->size() == 32 || binary->size() == 64) &&
                !leftType->isPointer() && !rightType->isPointer() &&
                (arch == QLatin1String("arm-le") || arch == QLatin1String("arm-be") ||
                 arch == QLatin1String("aarch64")) &&
                (narrowExtension(left.get()) || narrowExtension(right.get()));
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::ADD,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), wrap || leftType->isUnsigned()),
                                                  std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));
        }

        case BinaryOperator::SUB:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::SUB,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), leftType->isUnsigned()),
                                                  std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::MUL:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::MUL,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), leftType->isUnsigned()),
                                                  std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), rightType->isUnsigned()),
                                                  std::move(right)));

        case BinaryOperator::MUL_LOW: {
            // Use unsigned arithmetic even for the low half of IMUL.
            // Widen 16-bit operands so C++ promotions cannot overflow int.
            auto arithmetic = tree().makeIntegerType(std::max<int>(32, binary->size()), true);
            auto product = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::MUL,
                std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, arithmetic, std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, arithmetic, std::move(right)));
            return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                tree().makeIntegerType(binary->size(), true), std::move(product));
        }
        case BinaryOperator::SIGNED_MUL_HIGH:
        case BinaryOperator::UNSIGNED_MUL_HIGH: {
            // Only the generated expression needs double precision. Keep
            // both IR operands and the result within Snowman's word size.
            const bool uns = binary->operatorKind() == BinaryOperator::UNSIGNED_MUL_HIGH;
            auto word = tree().makeIntegerType(binary->size(), uns);
            auto wide = tree().makeIntegerType(2 * binary->size(), uns);
            auto product = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::MUL,
                std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, wide,
                    std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, word, std::move(left))),
                std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, word, std::move(right)));
            auto high = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::SHR, std::move(product),
                std::make_unique<likec::IntegerConstant>(binary->size(), tree().makeIntegerType(32, false)));
            return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, word, std::move(high));
        }
        case BinaryOperator::SIGNED_DIV:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::DIV,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), false), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), false), std::move(right)));

        case BinaryOperator::SIGNED_REM:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::REM,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), false), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), false), std::move(right)));

        case BinaryOperator::UNSIGNED_DIV:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::DIV,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), true), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), true), std::move(right)));

        case BinaryOperator::UNSIGNED_REM:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::REM,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), true), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), true), std::move(right)));

        case BinaryOperator::EQUAL: {
            // Compare the bits of a number, not its value.
            auto compareBits = [&](std::unique_ptr<likec::Expression> &operand, const types::Type *type) {
                if (parent().makeType(type)->isFloat()) {
                    operand = std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                        tree().makeIntegerType(type->size(), true), std::move(operand));
                }
            };
            compareBits(left, leftType);
            compareBits(right, rightType);
            // C++ promotes byte and halfword sums to int. A machine
            // equality (including the zero flag) observes the wrapped
            // result. For example, 0 - 1 - 255 is zero in eight bits.
            const auto width = binary->left()->size();
            auto sumOrDifference = [](const likec::Expression *expr) {
                const auto *op = expr->as<likec::BinaryOperator>();
                return op && (op->operatorKind() == likec::BinaryOperator::ADD ||
                              op->operatorKind() == likec::BinaryOperator::SUB);
            };
            if ((width == 8 || width == 16) && width == binary->right()->size() &&
                !leftType->isPointer() && !rightType->isPointer() &&
                (sumOrDifference(left.get()) || sumOrDifference(right.get()))) {
                auto narrow = [&](std::unique_ptr<likec::Expression> &operand) {
                    const auto *constant = operand->as<likec::IntegerConstant>();
                    if (!constant || constant->value().value() != 0) {
                        operand = std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                            tree().makeIntegerType(width, true), std::move(operand));
                    }
                };
                narrow(left);
                narrow(right);
            } else if ((width == 8 || width == 16) && leftType->size() == width && rightType->size() == width) {
                // Equal bytes compare unequal if their promotions extend the
                // sign of just one. Prefer the declared type to a constant's.
                const auto *leftOperand = parent().makeType(leftType);
                const auto *rightOperand = parent().makeType(rightType);
                if (leftOperand->isInteger() && rightOperand->isInteger()) {
                    const bool constant = left->is<likec::IntegerConstant>();
                    if (constant || leftOperand != rightOperand || right->is<likec::IntegerConstant>()) {
                        auto &operand = constant ? left : right;
                        operand = std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                            constant ? rightOperand : leftOperand, std::move(operand));
                    }
                }
            }
            return std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::EQ, std::move(left), std::move(right));
        }

        case BinaryOperator::SIGNED_LESS:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::LT,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), false), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), false), std::move(right)));

        case BinaryOperator::SIGNED_LESS_OR_EQUAL:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::LEQ,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), false), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), false), std::move(right)));

        case BinaryOperator::UNSIGNED_LESS:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::LT,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), true), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), true), std::move(right)));

        case BinaryOperator::UNSIGNED_LESS_OR_EQUAL:
            return std::make_unique<likec::BinaryOperator>(
                likec::BinaryOperator::LEQ,
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(leftType->size(), true), std::move(left)),
                std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                                                  tree().makeIntegerType(rightType->size(), true), std::move(right)));

        default:
            unreachable();
            return nullptr;
    }
}

std::unique_ptr<likec::Expression> DefinitionGenerator::doMakeExpression(const Intrinsic *intrinsic) {
    switch (intrinsic->intrinsicKind()) {
        case Intrinsic::ARM_THREAD_ID: {
            const bool a64 = intrinsic->size() == 64;
            auto call = makeIntrinsicCall(QLatin1String(a64 ? "__arm_rsr64" : "__arm_rsr"),
                                          tree().makeIntegerType(intrinsic->size(), true));
            call->addArgument(std::make_unique<likec::String>(QLatin1String(
                a64 ? "3:3:13:0:2" : "cp15:0:c13:c0:3")));
            return call;
        }
        case Intrinsic::ARM_EXCLUSIVE_FAILED:
            return makeIntrinsicCall(QLatin1String("__exclusive_store_failed"),
                                     tree().makeIntegerType(intrinsic->size(), true));
        case Intrinsic::CLEARED_BITS:
            return std::make_unique<likec::IntegerConstant>(0, tree().makeIntegerType(intrinsic->size(), true));
        case Intrinsic::EXCEPTION_OBJECT:
            return makeIntrinsicCall(QLatin1String("__exception_object"),
                tree().makePointerType(tree().pointerSize(), tree().makeVoidType()));
        case Intrinsic::EXCEPTION_SELECTOR:
            return makeIntrinsicCall(QLatin1String("__exception_selector"),
                tree().makeIntegerType(intrinsic->size(), false));
        case Intrinsic::UNDEFINED:
            return makeIntrinsicCall(
                QLatin1String("__undefined"),
                parent().makeType(parent().types().getType(intrinsic)));
        case Intrinsic::ZERO_STACK_OFFSET:
            return makeIntrinsicCall(
                QLatin1String("__zero_stack_offset"),
                parent().tree().makePointerType(parent().tree().pointerSize(), parent().tree().makeVoidType()));
        case Intrinsic::RETURN_ADDRESS:
            return makeIntrinsicCall(
                QLatin1String("__return_address"),
                parent().tree().makePointerType(parent().tree().pointerSize(), parent().tree().makeVoidType()));
    }
    return makeIntrinsicCall(QLatin1String("__intrinsic"), parent().makeType(parent().types().getType(intrinsic)));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeFloatExpression(const Term *term) {
    auto expression = makeExpression(term);
    if (parent().makeType(parent().types().getType(term))->isFloat() || (term->size() != 32 && term->size() != 64)) {
        return expression;
    }
    // The register or the memory also holds integers. Keep the bits.
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, tree().makeFloatType(term->size()), std::move(expression));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeFloatResult(const Term *term, std::unique_ptr<likec::Expression> expression) {
    const auto *type = parent().makeType(parent().types().getType(term));
    if (type->isFloat() || (term->size() != 32 && term->size() != 64)) return expression;
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, tree().makeIntegerType(term->size(), true), std::move(expression));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::doMakeExpression(const Helper *helper) {
    const bool floats = helper->representation() == Helper::FLOATS;
    auto call = makeIntrinsicCall(QString::fromStdString(helper->name()), floats ?
        static_cast<const likec::Type *>(tree().makeFloatType(helper->size())) : tree().makeIntegerType(helper->size(), true));
    foreach (const auto &operand, helper->operands()) {
        if (const auto *constant = operand->asConstant()) {
            call->addArgument(std::make_unique<likec::IntegerConstant>(constant->value().value(), tree().makeIntegerType(32, false)));
        } else if (floats) {
            call->addArgument(makeFloatExpression(operand.get()));
        } else if (operand->asHelper()) {
            call->addArgument(makeExpression(operand.get()));
        } else {
            call->addArgument(std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                tree().makeIntegerType(operand->size(), true), makeExpression(operand.get())));
        }
    }
    return floats ? makeFloatResult(helper, std::move(call)) : std::move(call);
}

std::unique_ptr<likec::CallOperator> DefinitionGenerator::makeIntrinsicCall(QString name, const likec::Type *returnType) {
    return std::make_unique<likec::CallOperator>(std::make_unique<likec::UndeclaredIdentifier>(
        std::move(name), std::make_unique<likec::FunctionPointerType>(parent().tree().pointerSize(), returnType)));
}

namespace {

} // anonymous namespace

std::unique_ptr<likec::Expression> DefinitionGenerator::makeConstant(const Term *term, const SizedValue &value) {
    const types::Type *type = parent().types().getType(term);
    if (type->isFloat() && !type->isInteger() && (value.size() == 32 || value.size() == 64)) {
        return std::make_unique<likec::FloatingConstant>(value, tree().makeFloatType(value.size()));
    }

    // Flat inputs commonly start at address zero. A numeric zero is not
    // a reference to their first function. Calls resolve targets separately.
    if (!value.value() && !type->isPointer()) {
        return std::make_unique<likec::IntegerConstant>(value, tree().makeIntegerType(value.size(), type->isUnsigned()));
    }

    // Any number below the size of the program looks like an address.
    if (parent().image().platform().architecture()->name() != QLatin1String("aarch64") || dflow::mayBeAddress(term, dataflow_)) {
        if (auto address = parent().makeKnownAddress(value.value(), type->isPointer() || !type->isInteger())) return address;
    }

#ifdef NC_PREFER_GLOBAL_VARIABLES_TO_CONSTANTS
    if (type->pointee() && type->pointee()->size()) {
        return std::make_unique<likec::UnaryOperator>(
            likec::UnaryOperator::REFERENCE,
            std::make_unique<likec::VariableIdentifier>(
                parent().makeGlobalVariableDeclaration(
                    MemoryLocation(MemoryDomain::MEMORY, value.value() * CHAR_BIT, type->pointee()->size()),
                    type)));
    }
#endif

    return std::make_unique<likec::IntegerConstant>(value, tree().makeIntegerType(value.size(), type->isUnsigned()));
}

namespace {

bool isRegisterLocation(const MemoryLocation &location) {
    return location.domain() >= MemoryDomain::FIRST_REGISTER && location.domain() <= MemoryDomain::LAST_REGISTER;
}

} // namespace

const Assignment *DefinitionGenerator::zeroExtendingWrite(const Assignment *assignment) {
    // X86MasterAnalyzer represents EAX = x as separate writes of x and zero.
    // Keep them separate through dataflow, where each half can be used independently.
    const auto &location = dataflow_.getMemoryLocation(assignment->left());
    if (!assignment->instruction() || !isRegisterLocation(location) || location.size() != 32 ||
        (location.addr() != 0 && location.addr() != 32)) {
        return nullptr;
    }
    const auto *variable = parent().variables().getVariable(assignment->left());
    if (!variable || variable->memoryLocation() != MemoryLocation(location.domain(), 0, 64) ||
        !parent().makeVariableType(variable)->isInteger()) {
        return nullptr;
    }
    const auto &list = assignment->basicBlock()->statements();
    auto it = list.get_iterator(assignment);
    if (location.addr() == 0) {
        if (++it == list.end()) return nullptr;
    } else {
        if (it == list.begin()) return nullptr;
        --it;
    }
    const auto *other = (*it)->asAssignment();
    if (!other || other->instruction() != assignment->instruction() ||
        !liveness_.isLive(other->left()) || parent().variables().getVariable(other->left()) != variable ||
        isSubstituted(other->left())) {
        return nullptr;
    }
    const auto *low = location.addr() == 0 ? assignment : other;
    const auto *high = location.addr() == 0 ? other : assignment;
    const bool cleared = dflow::isCleared(high->left());
    if (dataflow_.getMemoryLocation(low->left()) != MemoryLocation(location.domain(), 0, 32) ||
        dataflow_.getMemoryLocation(high->left()) != MemoryLocation(location.domain(), 32, 32) ||
        (!cleared && (!high->right()->asConstant() || high->right()->asConstant()->value().value() != 0)) ||
        (!cleared && !parent().makeType(parent().types().getType(low->right()))->isInteger())) {
        return nullptr;
    }
    return low;
}

const likec::ArrayType *DefinitionGenerator::makeFrameObjectType(const vars::Variable *variable) {
    assert(variable != nullptr);
    assert(variable->isFrameObject());

    const ByteSize begin = variable->memoryLocation().addr() / CHAR_BIT;
    const ByteSize size = variable->memoryLocation().size() / CHAR_BIT;

    const types::Type *element = nullptr;
    const Term *elementTerm = nullptr;

    // Consider the type of an element, preferring small ones and those
    // found first. The order of the calls does not matter.
    auto consider = [&](const Term *term, const types::Type *type) {
        if (!type || !type->size() || type->size() % CHAR_BIT || size % (type->size() / CHAR_BIT)) return;
        if (elementTerm && (element->size() < type->size() ||
                            (element->size() == type->size() && TermLess()(elementTerm, term)))) return;
        elementTerm = term;
        element = type;
    };

    foreach (const auto &termAndValue, dataflow_.term2value()) {
        const auto *term = termAndValue.first;
        if (!term->isRead() || !liveness_.isLive(term)) continue;
        const auto object = dataflow_.getPointedFrameObject(term);
        const auto *type = object && *object == begin ? parent().types().getType(term) : nullptr;
        if (type && type->isPointer()) consider(term, type->pointee());
    }
    if (!element) {
        foreach (const auto &termAndLocation, variable->termsAndLocations()) {
            consider(termAndLocation.term, parent().types().getType(termAndLocation.term));
        }
    }
    const likec::Type *elementType = element ? parent().makeType(element) : tree().makeIntegerType(CHAR_BIT, true);
    if (!elementType->isScalar()) elementType = tree().makeIntegerType(element->size(), true);

    return tree().makeArrayType(elementType, size / (elementType->size() / CHAR_BIT));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeFrameObjectAddress(const vars::Variable *variable, ByteSize offset,
                                                                               const likec::Type *type) {
    const ByteSize position = variable->memoryLocation().addr() / CHAR_BIT + offset;
    if (auto *object = getStructObject(position, position)) {
        return makeStructObjectAddress(*object, position - object->begin, type);
    }
    auto *declaration = makeVariableDeclaration(variable);
    const auto *elementType = declaration->type()->as<likec::PointerType>()->as<likec::ArrayType>()->elementType();
    const ByteSize elementSize = elementType->size() / CHAR_BIT;
    std::unique_ptr<likec::Expression> result = std::make_unique<likec::VariableIdentifier>(declaration);

    if (offset % elementSize == 0) {
        if (offset) {
            result = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ADD, std::move(result),
                std::make_unique<likec::IntegerConstant>(offset / elementSize, tree().makeIntegerType(tree().intSize(), false)));
        }
        const auto *pointer = type->as<likec::PointerType>();
        if (pointer && pointer->pointeeType() == elementType) return result;
    } else {
        result = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ADD,
            std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                tree().makeIntegerType(tree().pointerSize(), true), std::move(result)),
            std::make_unique<likec::IntegerConstant>(offset, tree().makeIntegerType(tree().pointerSize(), true)));
    }
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type, std::move(result));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeFrameObjectAccess(const vars::Variable *variable, const Term *term) {
    const auto &location = dataflow_.getMemoryLocation(term);
    const ByteSize offset = (location.addr() - variable->memoryLocation().addr()) / CHAR_BIT;
    const auto *type = parent().makeType(parent().types().getType(term));
    auto *declaration = makeVariableDeclaration(variable);
    const auto *elementType = declaration->type()->as<likec::PointerType>()->as<likec::ArrayType>()->elementType();

    if (type->size() == elementType->size() && offset % (elementType->size() / CHAR_BIT) == 0 &&
        (type == elementType || (type->isInteger() && elementType->isInteger()))) {
        std::unique_ptr<likec::Expression> element = std::make_unique<likec::BinaryOperator>(
            likec::BinaryOperator::ARRAY_SUBSCRIPT,
            std::make_unique<likec::VariableIdentifier>(declaration),
            std::make_unique<likec::IntegerConstant>(offset / (elementType->size() / CHAR_BIT),
                                                     tree().makeIntegerType(tree().intSize(), false)));
        if (type == elementType || term->isWrite()) return element;
        return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, type, std::move(element));
    }
    return std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::DEREFERENCE,
        makeFrameObjectAddress(variable, offset, tree().makePointerType(type)));
}

void DefinitionGenerator::findStructObjects() {
    hasStructObjects_ = true;
    if (dataflow_.escapes().empty()) return;

    std::set<ByteSize> offsets;
    foreach (const auto &termAndEscape, dataflow_.escapes()) offsets.insert(termAndEscape.second.offset);

    std::vector<const Term *> pointers;
    foreach (const auto &termAndValue, dataflow_.term2value()) {
        if (termAndValue.second->isStackOffset() && termAndValue.first->isRead() && liveness_.isLive(termAndValue.first) &&
            offsets.count(static_cast<ByteSize>(termAndValue.second->stackOffset()))) pointers.push_back(termAndValue.first);
    }
    // The order influences the names of the structures.
    std::sort(pointers.begin(), pointers.end(), TermLess());

    std::vector<StructObject> objects;
    foreach (const auto *term, pointers) {
        const auto *traits = parent().types().getType(term);
        if (!traits->isPointer()) continue;
        const auto *pointer = parent().makeType(traits)->as<likec::PointerType>();
        const auto *type = pointer ? pointer->pointeeType()->as<likec::StructType>() : nullptr;
        if (!type || !type->size()) continue;
        const ByteSize begin = dataflow_.getValue(term)->stackOffset();
        objects.push_back(StructObject{begin, static_cast<ByteSize>(begin + type->size() / CHAR_BIT), type, nullptr});
    }

    // The type can describe a larger structure than this one. Then it covers
    // the registers saved for the caller, or a part of another variable.
    objects.erase(std::remove_if(objects.begin(), objects.end(), [&](const StructObject &object) {
        if (object.end > 0) return true;
        const BitAddr begin = object.begin * CHAR_BIT, end = object.end * CHAR_BIT;
        foreach (const auto &termAndLocation, dataflow_.term2location()) {
            const auto &location = termAndLocation.second;
            if (!location || location.domain() != MemoryDomain::STACK || location.endAddr() <= begin ||
                location.addr() >= end || !(termAndLocation.first->isRead() || termAndLocation.first->isWrite())) continue;
            if (location.addr() < begin || location.endAddr() > end) return true;
            const auto *source = termAndLocation.first->isWrite() ? termAndLocation.first->source() : nullptr;
            if (!source) continue;
            if (dataflow_.getValue(source)->isReturnAddress()) return true;
            if (const auto *unary = source->asUnaryOperator()) source = unary->operand();
            if (source->asMemoryLocationAccess() && dataflow_.getDefinitions(source).empty()) return true;
        }
        foreach (const auto &frameObject, dataflow_.frameObjects()) {
            if (frameObject.first < object.end && object.begin < frameObject.second &&
                (frameObject.first < object.begin || object.end < frameObject.second)) return true;
        }
        return false;
    }), objects.end());

    // Prefer the largest structure at the same offset, and a structure to its
    // members.
    std::stable_sort(objects.begin(), objects.end(), [](const StructObject &a, const StructObject &b) {
        return a.begin != b.begin ? a.begin < b.begin : a.end > b.end;
    });
    foreach (const auto &object, objects) {
        if (structObjects_.empty() || structObjects_.back().end <= object.begin) structObjects_.push_back(object);
    }
}

DefinitionGenerator::StructObject *DefinitionGenerator::getStructObject(ByteSize begin, ByteSize end) {
    if (!hasStructObjects_) findStructObjects();
    foreach (auto &object, structObjects_) {
        if (object.begin <= begin && begin < object.end && end <= object.end) return &object;
    }
    return nullptr;
}

std::size_t DefinitionGenerator::getNumberOfStructObjects() const {
    return std::count_if(structObjects_.begin(), structObjects_.end(),
        [](const StructObject &object) { return object.declaration != nullptr; });
}

bool DefinitionGenerator::isLocalAddress(const Term *term) {
    if (dataflow_.isSharedVariableAddress(term)) return true;
    if (!term->isRead() || dataflow_.escapes().empty()) return false;
    const auto *value = dataflow_.getValue(term);
    if (!value->isStackOffset() || value->stackOffset() >= 0) return false;
    const auto offset = static_cast<ByteSize>(value->stackOffset());
    return getStructObject(offset, offset) != nullptr;
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeStructObject(StructObject &object) {
    if (!object.declaration) {
        auto nameAndComment = parent().nameGenerator().getLocalVariableName(
            MemoryLocation(MemoryDomain::STACK, object.begin * CHAR_BIT, object.type->size()),
            variableDeclarations_.size() + getNumberOfStructObjects() + 1);
        auto declaration = std::make_unique<likec::VariableDeclaration>(std::move(nameAndComment.name()), object.type);
        declaration->setComment(std::move(nameAndComment.comment()));
        object.declaration = declaration.get();
        definition()->block()->addDeclaration(std::move(declaration));
    }
    return std::make_unique<likec::VariableIdentifier>(object.declaration);
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeStructObjectAddress(StructObject &object, ByteSize offset,
                                                                                const likec::Type *type) {
    const auto *pointer = type->as<likec::PointerType>();
    if (offset) {
        const auto *member = object.type->getMember(offset * CHAR_BIT);
        if (member && pointer && pointer->pointeeType() == member->type()) {
            return std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::REFERENCE,
                std::make_unique<likec::MemberAccessOperator>(likec::MemberAccessOperator::DOT, makeStructObject(object), member));
        }
    }
    std::unique_ptr<likec::Expression> result = std::make_unique<likec::UnaryOperator>(
        likec::UnaryOperator::REFERENCE, makeStructObject(object));
    if (!offset && pointer && pointer->pointeeType() == object.type) return result;
    if (offset) {
        result = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::ADD,
            std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                tree().makeIntegerType(tree().pointerSize(), true), std::move(result)),
            std::make_unique<likec::IntegerConstant>(offset, tree().makeIntegerType(tree().pointerSize(), true)));
    }
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type, std::move(result));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeStructObjectAccess(StructObject &object, const Term *term) {
    const auto &location = dataflow_.getMemoryLocation(term);
    const auto *type = parent().makeType(parent().types().getType(term));
    const ByteSize offset = location.addr() / CHAR_BIT - object.begin;

    const auto *member = object.type->getMember(offset * CHAR_BIT);
    if (member && member->type()->size() == type->size() &&
        (member->type() == type || (member->type()->isInteger() && type->isInteger()))) {
        std::unique_ptr<likec::Expression> access = std::make_unique<likec::MemberAccessOperator>(
            likec::MemberAccessOperator::DOT, makeStructObject(object), member);
        if (member->type() == type || term->isWrite()) return access;
        return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, type, std::move(access));
    }
    return std::make_unique<likec::UnaryOperator>(likec::UnaryOperator::DEREFERENCE,
        makeStructObjectAddress(object, offset, tree().makePointerType(type)));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeSharedVariableAddress(const Term *term) {
    const auto position = static_cast<ByteSize>(dataflow_.getValue(term)->stackOffset());
    if (auto *object = getStructObject(position, position)) {
        return makeStructObjectAddress(*object, position - object->begin, parent().makeType(parent().types().getType(term)));
    }
    if (const auto object = dataflow_.getPointedFrameObject(term)) {
        const auto *variable = parent().variables().getFrameObject(function_, *object);
        assert(variable != nullptr && "A frame object must have a variable.");
        return makeFrameObjectAddress(variable, dataflow_.getValue(term)->stackOffset() - *object,
                                      parent().makeType(parent().types().getType(term)));
    }

    const BitAddr address = dataflow_.getValue(term)->stackOffset() * CHAR_BIT;

    if (sharedVariables_.empty()) {
        foreach (const auto &termAndLocation, dataflow_.term2location()) {
            const auto &location = termAndLocation.second;
            if (location && location.domain() == MemoryDomain::STACK && location.addr() % CHAR_BIT == 0 &&
                dataflow_.sharedVariables().count(location.addr() / CHAR_BIT)) {
                if (auto variable = parent().variables().getVariable(termAndLocation.first)) {
                    sharedVariables_[location.addr()] = variable;
                }
            }
        }
    }

    auto variable = nc::find(sharedVariables_, address);
    assert(variable != nullptr && "A shared variable must have terms.");

    std::unique_ptr<likec::Expression> result = std::make_unique<likec::UnaryOperator>(
        likec::UnaryOperator::REFERENCE,
        std::make_unique<likec::VariableIdentifier>(makeVariableDeclaration(variable)));
    if (address != variable->memoryLocation().addr()) {
        result = std::make_unique<likec::BinaryOperator>(
            likec::BinaryOperator::ADD,
            std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
                tree().makeIntegerType(tree().pointerSize(), false), std::move(result)),
            std::make_unique<likec::IntegerConstant>((address - variable->memoryLocation().addr()) / CHAR_BIT,
                tree().makeIntegerType(tree().pointerSize(), false)));
    }
    return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST,
        parent().makeType(parent().types().getType(term)), std::move(result));
}

std::unique_ptr<likec::Expression> DefinitionGenerator::makeVariableAccess(const Term *term) {
    assert(term != nullptr);

    const auto &termLocation = dataflow_.getMemoryLocation(term);
    assert(termLocation);

    auto variable = parent().variables().getVariable(term);
    assert(variable != nullptr);

    if (termLocation.domain() == MemoryDomain::STACK && termLocation.addr() < 0 && termLocation.addr() % CHAR_BIT == 0 &&
        termLocation.size() % CHAR_BIT == 0) {
        if (auto *object = getStructObject(termLocation.addr() / CHAR_BIT, termLocation.endAddr() / CHAR_BIT)) {
            return makeStructObjectAccess(*object, term);
        }
    }

    if (variable->isFrameObject()) {
        return makeFrameObjectAccess(variable, term);
    }

    auto identifier = std::make_unique<likec::VariableIdentifier>(makeVariableDeclaration(variable));

    if (termLocation == variable->memoryLocation()) {
        return identifier;
    }
    const auto &whole = variable->memoryLocation();
    if (term->isRead() && isRegisterLocation(whole) && whole.covers(termLocation) &&
        whole.size() <= 64 && identifier->declaration()->type()->isInteger() &&
        (termLocation.size() == 8 || termLocation.size() == 16 || termLocation.size() == 32)) {
        const auto *type = parent().makeType(parent().types().getType(term));
        if (type->isInteger() || (type->isFloat() && type->size() == 32)) {
            std::unique_ptr<likec::Expression> value = std::move(identifier);
            const auto offset = termLocation.addr() - whole.addr();
            if (offset) {
                value = std::make_unique<likec::BinaryOperator>(likec::BinaryOperator::SHR,
                    std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST,
                        tree().makeIntegerType(whole.size(), true), std::move(value)),
                    std::make_unique<likec::IntegerConstant>(offset, tree().makeIntegerType(tree().intSize(), false)));
            }
            if (type->isFloat()) {
                value = std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, tree().makeIntegerType(32, true), std::move(value));
                return std::make_unique<likec::Typecast>(likec::Typecast::REINTERPRET_CAST, type, std::move(value));
            }
            return std::make_unique<likec::Typecast>(likec::Typecast::STATIC_CAST, type, std::move(value));
        }
    }
    /*
     * Generate pointer arithmetics to get to the right part of the variable.
     *
     * Note: this does not handle the case of non-byte-aligned locations.
     * However, I am not sure whether they can be reliably handled in C at all.
     */
    auto variableAddress = std::make_unique<likec::Typecast>(
        likec::Typecast::REINTERPRET_CAST,
        tree().makeIntegerType(tree().pointerSize(), false),
        std::make_unique<likec::UnaryOperator>(
            likec::UnaryOperator::REFERENCE,
            std::move(identifier)));

    std::unique_ptr<likec::Expression> termAddress;
    if (termLocation.addr() == variable->memoryLocation().addr()) {
        termAddress = std::move(variableAddress);
    } else {
        termAddress = std::make_unique<likec::BinaryOperator>(
            likec::BinaryOperator::ADD,
            std::move(variableAddress),
            std::make_unique<likec::IntegerConstant>(
                (termLocation.addr() - variable->memoryLocation().addr()) / CHAR_BIT,
                tree().makeIntegerType(tree().pointerSize(), false)));
    }

    return std::make_unique<likec::UnaryOperator>(
        likec::UnaryOperator::DEREFERENCE,
        std::make_unique<likec::Typecast>(
            likec::Typecast::REINTERPRET_CAST,
            tree().makePointerType(parent().makeType(parent().types().getType(term))),
            std::move(termAddress)));
}

const Term *DefinitionGenerator::getSubstitute(const Term *read) {
    const auto *source = getSubstitutedDefinition(read);
    return source && source->size() == read->size() ? source : nullptr;
}

const Term *DefinitionGenerator::getSubstitutedDefinition(const Term *read) {
    assert(read != nullptr);
    assert(read->isRead());
    assert(liveness_.isLive(read));

    if (auto write = getTheOnlyDefinition(read, dataflow_)) {
        if (isSubstituted(write)) {
            return write->source();
        }
    }
    return nullptr;
}

bool DefinitionGenerator::isLowPart(const Term *read, const Term *write) {
    const auto &part = dataflow_.getMemoryLocation(read);
    const auto &whole = dataflow_.getMemoryLocation(write);
    return isRegisterLocation(whole) && whole.size() == 64 && part.domain() == whole.domain() && part.addr() == whole.addr() &&
           (part.size() == 8 || part.size() == 16 || part.size() == 32) &&
           parent().makeType(parent().types().getType(read))->isInteger() &&
           parent().makeType(parent().types().getType(write->source()))->isInteger();
}

bool DefinitionGenerator::isSubstituted(const Term *write) {
    assert(write != nullptr);
    assert(write->isWrite());
    assert(liveness_.isLive(write));

    auto i = isSubstituted_.find(write);
    if (i != isSubstituted_.end()) {
        /* The result is being computed? */
        if (i->second == boost::none) {
            /* Cyclic dependency. */
            i->second = false;
        }
        return *i->second;
    }

    /* Mark the result as being computed. */
    isSubstituted_.emplace_hint(i, std::make_pair(write, boost::none));

    auto result = computeIsSubstituted(write);

    auto &cached = isSubstituted_[write];
    if (!cached) {
        cached = result;
    }

    return result;
}

bool DefinitionGenerator::computeIsSubstituted(const Term *write) {
    auto source = write->source();
    if (!source) {
        return false;
    }

    if (nc::contains(hookStatements_, write->statement())) {
        return false;
    }

    const auto &memoryLocation = dataflow_.getMemoryLocation(write);
    if (!memoryLocation) {
        return false;
    }

    const auto *variable = parent().variables().getVariable(write);
    if (!variable->isLocal() || variable->isFrameObject()) {
        return false;
    }

    std::size_t nuses = 0;

    foreach (const auto &use, uses_->getUses(write)) {
        auto read = use.term();

        /* The variable itself must contain the value. */
        if (!read->isRead()) {
            return false;
        }

        if (liveness_.isLive(read)) {
            if (dataflow_.getMemoryLocation(read) != memoryLocation && !isLowPart(read, write)) {
                return false;
            }

            auto theOnlyDefinition = getTheOnlyDefinition(read, dataflow_);
            if (!theOnlyDefinition) {
                return false;
            }
            assert(theOnlyDefinition == write);

            if (!isDominating(write->statement(), read->statement(), *dominators_)) {
                return false;
            }

            if (!canBeMoved(source, read->statement())) {
                return false;
            }

            ++nuses;
        }
    }

    assert(nuses >= 1 && "Live write must have at least one live read.");

    if (nuses > 1) {
        auto sourceSubstitute = getSubstitute(source);
        if (!sourceSubstitute) {
            sourceSubstitute = source;
        }
        if (sourceSubstitute->asIntrinsic() &&
            (sourceSubstitute->asIntrinsic()->intrinsicKind() == Intrinsic::ARM_THREAD_ID ||
             sourceSubstitute->asIntrinsic()->intrinsicKind() == Intrinsic::ARM_EXCLUSIVE_FAILED ||
             sourceSubstitute->asIntrinsic()->intrinsicKind() == Intrinsic::EXCEPTION_OBJECT ||
             sourceSubstitute->asIntrinsic()->intrinsicKind() == Intrinsic::EXCEPTION_SELECTOR)) return false;
        const auto *unary = sourceSubstitute->asUnaryOperator();
        const bool isLiteral = unary && unary->operatorKind() == UnaryOperator::BITS_TO_FLOAT &&
                               dataflow_.getValue(unary->operand())->abstractValue().isConcrete();
        if (!isLiteral &&
            (sourceSubstitute->kind() == Term::UNARY_OPERATOR || sourceSubstitute->kind() == Term::BINARY_OPERATOR)) {
            /* We do not want to substitute complex expressions multiple times. */
            return false;
        }
    }

    return true;
}

bool DefinitionGenerator::canBeMoved(const Term *term, const Statement *destination) {
    assert(term != nullptr);
    assert(term->isRead());
    assert(destination != nullptr);
    assert(liveness_.isLive(term));

#ifdef NC_PREFER_CONSTANTS_TO_EXPRESSIONS
    if (dataflow_.getValue(term)->abstractValue().isConcrete()) {
        return true;
    }
#endif

    /* The address of a variable does not change. */
    if (isLocalAddress(term)) {
        return true;
    }

    if (auto substitute = getSubstitutedDefinition(term)) {
        return canBeMoved(substitute, destination);
    }

    switch (term->kind()) {
        case Term::INT_CONST:
            return true;
        case Term::INTRINSIC: {
            if (term->asIntrinsic()->intrinsicKind() == Intrinsic::ARM_THREAD_ID ||
                term->asIntrinsic()->intrinsicKind() == Intrinsic::ARM_EXCLUSIVE_FAILED) {
                // A call or an opaque system instruction can change the register.
                return allOfStatementsBetween(term->statement(), destination, *cfg_,
                    [](const Statement *s) {
                        return s->kind() != Statement::CALL && s->kind() != Statement::INLINE_ASSEMBLY;
                    }) == true;
            }
            return true;
        }
        case Term::MEMORY_LOCATION_ACCESS:
        case Term::DEREFERENCE: {
            auto variable = parent().variables().getVariable(term);
            if (variable && !variable->isFrameObject()) {
                /*
                 * This assumes that our dataflow analysis has successfully
                 * detected all accesses to the local variable, which obviously
                 * cannot always be the case.
                 */
                return variable->isLocal() &&
                     allOfStatementsBetween(
                        term->statement(), destination, *cfg_,
                        [&](const Statement *statement) -> bool {
                            if (auto touch = statement->asTouch()) {
                                auto escape = dataflow_.escapes().find(touch->term());
                                if (escape != dataflow_.escapes().end() &&
                                    variable->memoryLocation().domain() == MemoryDomain::STACK &&
                                    escape->second.offset * CHAR_BIT < variable->memoryLocation().endAddr()) {
                                    return false;
                                }
                            }
                            auto term = getWrittenTerm(statement);
                            return !term || parent().variables().getVariable(term) != variable;
                        }) == true;
            }

            // The address must have the same value there, too.
            if (term->asDereference() && liveness_.isLive(term->asDereference()->address()) &&
                !canBeMoved(term->asDereference()->address(), destination)) {
                return false;
            }

            Domain domain = *getDomain(term);
            return allOfStatementsBetween(
                term->statement(), destination, *cfg_,
                [&](const Statement *statement) -> bool {
                    // A callee can write to any memory.
                    if (statement->kind() == Statement::CALL) return false;
                    auto term = getWrittenTerm(statement);
                    return !term || getDomain(term) != domain;
                }) == true;
        }
        case Term::UNARY_OPERATOR: {
            auto unary = term->asUnaryOperator();
            return canBeMoved(unary->operand(), destination);
        }
        case Term::BINARY_OPERATOR: {
            auto binary = term->asBinaryOperator();
            return canBeMoved(binary->left(), destination) &&
                   canBeMoved(binary->right(), destination);
        }
        case Term::HELPER: {
            foreach (const auto &operand, term->asHelper()->operands()) {
                if (!canBeMoved(operand.get(), destination)) return false;
            }
            return true;
        }
    }
    unreachable();
}

} // namespace cgen
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

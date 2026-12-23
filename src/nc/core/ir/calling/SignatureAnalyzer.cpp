/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "SignatureAnalyzer.h"

#include <cstdint> /* uintptr_t */

#include <boost/range/adaptor/map.hpp>

#include <nc/common/Foreach.h>
#include <nc/common/make_unique.h>

#include <nc/core/image/Symbol.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Functions.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/dflow/Dataflows.h>
#include <nc/core/ir/dflow/Uses.h>
#include <nc/core/ir/dflow/Value.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/liveness/Livenesses.h>

#include "CallHook.h"
#include "Convention.h"
#include "Conventions.h"
#include "EntryHook.h"
#include "Hooks.h"
#include "ReturnHook.h"
#include "Signatures.h"

namespace nc {
namespace core {
namespace ir {
namespace calling {

SignatureAnalyzer::SignatureAnalyzer(Signatures &signatures, const dflow::Dataflows &dataflows, const Hooks &hooks,
                                     const liveness::Livenesses &livenesses, const CancellationToken &canceled,
                                     const LogToken &log)
    : signatures_(signatures), dataflows_(dataflows), hooks_(hooks), livenesses_(livenesses), canceled_(canceled),
      log_(log) {
}

SignatureAnalyzer::~SignatureAnalyzer() {}

void SignatureAnalyzer::addArmJniSymbol(const image::Symbol *symbol) {
    if (auto method = ArmJni::parse(symbol)) {
        auto slot = jniMethods_.emplace(*symbol->value(), method);
        auto &existing = slot.first->second;
        if (!slot.second && existing && !existing->sameLayout(*method)) existing = boost::none;
    }
}

void SignatureAnalyzer::analyze() {
    computeMappings();
    computeUses();
    computeArgumentsAndReturnValues();
    computeSignatures();
}

void SignatureAnalyzer::computeMappings() {
    foreach (const auto &functionAndDataflow, dataflows_) {
        auto function = functionAndDataflow.first;
        auto &dataflow = *functionAndDataflow.second;

        const auto functionId = getCalleeId(function);
        id2referrers_[functionId].functions.push_back(function);
        const bool jni = functionId.entryAddress() && nc::find(jniMethods_, *functionId.entryAddress());

        foreach (auto basicBlock, function->basicBlocks()) {
            foreach (auto statement, basicBlock->statements()) {
                if (auto call = statement->asCall()) {
                    auto id = getCalleeId(call, dataflow);

                    if (jni && id.callAddress() && basicBlock == function->entry()) {
                        if (auto convention = hooks_.conventions().getConvention(id)) {
                            auto snapshot = hooks_.getCallHook(call)->snapshotStatement();
                            if (auto target = ArmJni::tableCall(call, snapshot, *convention, dataflow)) {
                                jniCalls_.emplace(call, std::move(*target));
                            }
                        }
                    }

                    id2referrers_[id].calls.push_back(call);
                    function2calls_[function].push_back(call);

                    foreach (const auto &locationAndTerm, hooks_.getCallHook(call)->speculativeReturnValueTerms()) {
                        speculativeReturnValueTerm2calleeId_[locationAndTerm.second] = id;
                    }
                } else if (auto jump = statement->asJump()) {
                    if (dflow::isReturn(jump, dataflow)) {
                        auto id = getCalleeId(function);

                        id2referrers_[id].returns.push_back(jump);
                        function2returns_[function].push_back(jump);

                        foreach (const auto &locationAndTerm, hooks_.getReturnHook(jump)->speculativeReturnValueTerms()) {
                            speculativeReturnValueTerm2calleeId_[locationAndTerm.second] = id;
                        }
                    }
                }
            }
        }
    }
}

void SignatureAnalyzer::computeUses() {
    foreach (const auto &functionAndDataflow, dataflows_) {
        function2uses_[functionAndDataflow.first] = std::make_unique<dflow::Uses>(*functionAndDataflow.second);
    }
}

void SignatureAnalyzer::computeArgumentsAndReturnValues() {
    int niterations = 0;

    bool changed;
    do {
        changed = false;

        foreach (const CalleeId &calleeId, id2referrers_ | boost::adaptors::map_keys) {
            if (computeArguments(calleeId)) {
                changed = true;
            }
            if (computeReturnValue(calleeId)) {
                changed = true;
            }
        }

        if (++niterations > 3) {
            log_.warning(tr("Fixpoint was not reached after %1 iterations while reconstructing arguments. Giving up.").arg(niterations));
            break;
        }

        canceled_.poll();
    } while (changed);
}

namespace {

template<class Container>
bool isHomogeneous(const Container &container) {
    if (container.empty()) {
        return true;
    }

    const auto &first = *container.begin();
    foreach (const auto &value, container) {
        if (value != first) {
            return false;
        }
    }

    return true;
}

} // anonymous namespace

bool SignatureAnalyzer::computeArguments(const CalleeId &calleeId) {
    assert(calleeId);

    auto convention = hooks_.conventions().getConvention(calleeId);
    if (!convention) {
        return false;
    }

    const auto &referrers = nc::find(id2referrers_, calleeId);

    // Give the ordinary dataflow and liveness passes the exact register
    // reads. In particular, env can pass through without a local write.
    if (calleeId.callAddress() && referrers.calls.size() == 1) {
        auto it = jniCalls_.find(referrers.calls.front());
        if (it != jniCalls_.end()) {
            auto &args = id2arguments_[calleeId];
            if (args == it->second.arguments) return false;
            args = it->second.arguments;
            return true;
        }
    }

    struct Placement {
        MemoryLocation inFunctions;
        boost::unordered_map<const Call *, MemoryLocation> inCalls;
    };

    boost::unordered_map<MemoryLocation, Placement> placements;

    foreach (auto function, referrers.functions) {
        foreach (const auto &memoryLocation, getUndefinedUses(function)) {
            if (auto argumentLocation = convention->getArgumentLocationCovering(memoryLocation)) {
                placements[argumentLocation].inFunctions.merge(memoryLocation);
            }
        }
    }

    foreach (auto call, referrers.calls) {
        foreach (const auto &memoryLocation, getUnusedDefines(call)) {
            if (auto argumentLocation = convention->getArgumentLocationCovering(memoryLocation)) {
                placements[argumentLocation].inCalls[call].merge(memoryLocation);
            }
        }
    }

    auto getArgumentLocation = [](const Placement &placement) -> MemoryLocation {
        if (placement.inFunctions) {
            return placement.inFunctions;
        } else if (!placement.inCalls.empty() && isHomogeneous(placement.inCalls | boost::adaptors::map_values)) {
            return placement.inCalls.begin()->second;
        } else {
            return MemoryLocation();
        }
    };

    std::vector<MemoryLocation> arguments;
    boost::unordered_map<const Call *, std::vector<MemoryLocation>> extraArguments;

    foreach (auto &locationAndPlacement, placements) {
        if (auto location = getArgumentLocation(locationAndPlacement.second)) {
            if (location.addr() == locationAndPlacement.first.addr()) {
                arguments.push_back(location);
            }
        } else {
            foreach (const auto &callAndLocation, locationAndPlacement.second.inCalls) {
                if (callAndLocation.second.addr() == locationAndPlacement.first.addr()) {
                    extraArguments[callAndLocation.first].push_back(callAndLocation.second);
                }
            }
        }
    }

    bool ordered = false;
    if (calleeId.entryAddress() && !jniMethods_.empty()) {
        auto it = jniMethods_.find(*calleeId.entryAddress());
        if (it != jniMethods_.end() && it->second) {
            std::vector<MemoryLocation> reads;
            for (const auto &placement : placements) {
                if (placement.second.inFunctions) reads.push_back(placement.second.inFunctions);
            }
            ordered = it->second->recover(*convention, reads, arguments);
        }
    }
    if (!ordered) arguments = convention->sortArguments(std::move(arguments));

    foreach (auto &callAndLocations, extraArguments) {
        auto &callArguments = callAndLocations.second;
        callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());
        callArguments = convention->sortArguments(std::move(callArguments));
        callArguments.erase(
            std::remove_if(callArguments.begin(), callArguments.end(),
                [&](const MemoryLocation &location) {
                    return !nc::contains(arguments, location);
                }),
            callArguments.end());
    }

    bool changed = false;

    auto &oldArguments = id2arguments_[calleeId];
    if (oldArguments != arguments) {
        oldArguments = std::move(arguments);
        changed = true;
    }

    foreach (auto &callAndLocations, extraArguments) {
        auto &oldExtraArguments = call2extraArguments_[callAndLocations.first];
        if (oldExtraArguments != callAndLocations.second) {
            oldExtraArguments = std::move(callAndLocations.second);
            changed = true;
        }
    }

    return changed;
}

bool SignatureAnalyzer::computeReturnValue(const CalleeId &calleeId) {
    assert(calleeId);

    auto convention = hooks_.conventions().getConvention(calleeId);
    if (!convention) {
        return false;
    }

    const auto &referrers = nc::find(id2referrers_, calleeId);

    struct Placement {
        MemoryLocation location;
        std::size_t votes;

        Placement(): votes(0) {}
    };

    boost::unordered_map<MemoryLocation, Placement> placements;

    foreach (auto call, referrers.calls) {
        foreach (const auto &memoryLocation, getUsedReturnValueLocations(call)) {
            auto &placement = placements[convention->getReturnValueLocationCovering(memoryLocation)];
            ++placement.votes;
            placement.location = MemoryLocation::merge(placement.location, memoryLocation);
        }
    }

    if (placements.empty()) {
        foreach (auto function, referrers.functions) {
            foreach (auto ret, nc::find(function2returns_, function)) {
                foreach (const auto &memoryLocation, getUnusedReturnValueLocations(ret)) {
                    auto &placement = placements[convention->getReturnValueLocationCovering(memoryLocation)];
                    ++placement.votes;
                    placement.location = MemoryLocation::merge(placement.location, memoryLocation);
                }
            }
        }
    }

    MemoryLocation returnValueLocation;

    if (!placements.empty()) {
        auto it = std::max_element(placements.begin(), placements.end(),
            [](const std::pair<MemoryLocation, Placement> &a, const std::pair<MemoryLocation, Placement> &b){
                return a.second.votes < b.second.votes;
        });

        returnValueLocation = it->second.location;
    }

    auto &oldReturnValueLocation = id2returnValue_[calleeId];
    if (oldReturnValueLocation != returnValueLocation) {
        oldReturnValueLocation = returnValueLocation;
        return true;
    } else {
        return false;
    }
}

namespace {

class StackOffsetFixer {
    boost::optional<BitSize> stackOffset_;

public:
    StackOffsetFixer(const Term *stackPointer, const dflow::Dataflow &dataflow) {
        if (stackPointer) {
            auto value = dataflow.getValue(stackPointer);
            if (value->isStackOffset()) {
                stackOffset_ = value->stackOffset() * CHAR_BIT;
            }
        }
    }

    MemoryLocation addStackOffset(const MemoryLocation &memoryLocation) {
        if (memoryLocation.domain() == MemoryDomain::STACK) {
            if (stackOffset_) {
                return memoryLocation.shifted(*stackOffset_);
            } else {
                return MemoryLocation();
            }
        } else {
            return memoryLocation;
        }
    }

    MemoryLocation removeStackOffset(const MemoryLocation &memoryLocation) {
        if (memoryLocation.domain() == MemoryDomain::STACK) {
            if (stackOffset_) {
                return memoryLocation.shifted(-*stackOffset_);
            } else {
                return MemoryLocation();
            }
        } else {
            return memoryLocation;
        }
    }
};

} // anonymous namespace

std::vector<MemoryLocation> SignatureAnalyzer::getUndefinedUses(const Function *function) {
    assert(function != nullptr);

    auto &dataflow = *dataflows_.at(function);

    std::vector<MemoryLocation> result;

    /*
     * If a term reads a memory location through which an argument
     * can be passed, and nobody defines this memory location, this
     * location is likely to be actually used for passing an argument.
     */
    foreach (const auto &termAndLocation, dataflow.term2location()) {
        auto term = termAndLocation.first;
        const auto &memoryLocation = termAndLocation.second;

        if (memoryLocation && term->isRead() && dataflow.getDefinitions(term).empty() && intersect(term, memoryLocation)) {
            result.push_back(memoryLocation);
        }
    }

    /*
     * If a call has an argument whose memory location can be used
     * for passing arguments to this function, and this memory location
     * is not defined in the function, this memory location is likely
     * to be used for passing an argument.
     */
    foreach (auto call, nc::find(function2calls_, function)) {
        const auto calleeId = getCalleeId(call, dataflow);
        const auto &callArguments = nc::find(id2arguments_, calleeId);
        if (callArguments.empty()) {
            continue;
        }

        auto callHook = hooks_.getCallHook(call);
        auto fixer = StackOffsetFixer(callHook->stackPointer(), dataflow);
        auto &reachingDefinitions = dataflow.getDefinitions(callHook->snapshotStatement());

        foreach (auto memoryLocation, callArguments) {
            memoryLocation = fixer.addStackOffset(memoryLocation);

            if (memoryLocation && reachingDefinitions.projected(memoryLocation).empty()) {
                result.push_back(memoryLocation);
            }
        }
    }

    return result;
}

std::vector<MemoryLocation> SignatureAnalyzer::getUnusedDefines(const Call *call) {
    assert(call != nullptr);

    std::vector<MemoryLocation> result;

    auto callHook = hooks_.getCallHook(call);
    auto function = call->basicBlock()->function();
    auto &dataflow = *dataflows_.at(function);
    auto &uses = *function2uses_.at(function);
    auto fixer = StackOffsetFixer(callHook->stackPointer(), dataflow);

    foreach (const auto &chunk, dataflow.getDefinitions(callHook->snapshotStatement()).chunks()) {
        foreach (const Term *term, chunk.definitions()) {
            if (intersect(term, chunk.location())) {
                bool used = false;
                foreach (const auto &use, uses.getUses(term)) {
                    if (intersect(use.term(), use.location())) {
                        used = true;
                        break;
                    }
                }
                if (!used) {
                    if (auto memoryLocation = fixer.removeStackOffset(chunk.location())) {
                        result.push_back(memoryLocation);
                    }
                }
            }
        }
    }

    return result;
}

std::vector<MemoryLocation> SignatureAnalyzer::getUsedReturnValueLocations(const Call *call) {
    assert(call != nullptr);

    std::vector<MemoryLocation> result;

    auto callHook = hooks_.getCallHook(call);
    auto function = call->basicBlock()->function();
    auto &uses = *function2uses_.at(function);

    foreach (const auto &locationAndTerm, callHook->speculativeReturnValueTerms()) {
        MemoryLocation usedPart;

        foreach (const auto &use, uses.getUses(locationAndTerm.second)) {
            usedPart.merge(intersect(use.term(), use.location()));
        }

        if (usedPart && usedPart.addr() == locationAndTerm.first.addr()) {
            result.push_back(usedPart);
        }
    }

    return result;
}

// A legacy scalar SSE load or calculation can leave zeroes above its
// result in XMM0. Do not treat those zeroes as part of the return value.
// Keep packed results and mixed definitions at their original width.
static bool hasScalarResult(const MemoryLocation &reg, const dflow::ReachingDefinitions &defs,
                            const dflow::Dataflow &flow) {
    const auto &chunks = defs.chunks();
    if (reg.size() != 128 || chunks.size() < 2 || chunks.front().location().addr() != reg.addr() ||
        chunks.front().definitions().size() != 1) {
        return false;
    }
    const auto *low = chunks.front().definitions().front();
    const auto *assignment = low->statement() ? low->statement()->asAssignment() : nullptr;
    if (!assignment || assignment->left() != low || (low->size() != 32 && low->size() != 64) ||
        chunks.front().location().size() != low->size()) {
        return false;
    }
    const auto *value = assignment->right();
    const auto *binary = value->asBinaryOperator();
    const auto *unary = value->asUnaryOperator();
    if (!value->asDereference() &&
        !(binary && (binary->operatorKind() == BinaryOperator::FLOAT_ADD ||
                     binary->operatorKind() == BinaryOperator::FLOAT_SUB ||
                     binary->operatorKind() == BinaryOperator::FLOAT_MUL ||
                     binary->operatorKind() == BinaryOperator::FLOAT_DIV)) &&
        !(unary && (unary->operatorKind() == UnaryOperator::FLOAT_CONVERT ||
                    unary->operatorKind() == UnaryOperator::FLOAT_SQRT))) {
        return false;
    }
    // CVTSD2SS in place preserves bits 32..63 of the input double.
    // Only ignore that fragment if this conversion read its exact definition.
    const Term *converted = nullptr;
    if (unary && unary->operatorKind() == UnaryOperator::FLOAT_CONVERT && low->size() == 32 &&
        flow.getMemoryLocation(unary->operand()) == reg.resized(64)) {
        const auto &input = flow.getDefinitions(unary->operand()).chunks();
        if (input.size() == 1 && input.front().definitions().size() == 1 &&
            input.front().location() == reg.resized(64) && input.front().definitions().front()->size() == 64) {
            converted = input.front().definitions().front();
        }
    }
    for (std::size_t i = 1; i < chunks.size(); ++i) {
        foreach (const Term *definition, chunks[i].definitions()) {
            if (definition == converted && chunks[i].location() == reg.shifted(32).resized(32)) {
                continue;
            }
            const auto *upper = definition->statement() ? definition->statement()->asAssignment() : nullptr;
            if (!upper || upper->left() != definition || !upper->right()->asConstant() ||
                upper->right()->asConstant()->value().value() != 0) {
                return false;
            }
        }
    }
    return true;
}

std::vector<MemoryLocation> SignatureAnalyzer::getUnusedReturnValueLocations(const Jump *jump) {
    assert(jump != nullptr);

    std::vector<MemoryLocation> result;

    auto returnHook = hooks_.getReturnHook(jump);
    auto function = jump->basicBlock()->function();
    auto &dataflow = *dataflows_.at(function);
    auto &uses = *function2uses_.at(function);
    auto &liveness = *livenesses_.at(function);
    const auto *convention = hooks_.conventions().getConvention(getCalleeId(function));
    std::vector<MemoryLocation> transferred;

    foreach (const auto &locationAndTerm, returnHook->speculativeReturnValueTerms()) {
        MemoryLocation unusedPart;

        const auto &defs = dataflow.getDefinitions(locationAndTerm.second);
        const bool scalarResult = hasScalarResult(locationAndTerm.first, defs, dataflow);
        foreach (const auto &chunk, defs.chunks()) {
            if (scalarResult && chunk.location().addr() != locationAndTerm.first.addr()) {
                break;
            }
            foreach (const Term *definition, chunk.definitions()) {
                if (auto intersection = intersect(definition, chunk.location())) {
                    bool used = false;
                    foreach (const auto &use, uses.getUses(definition)) {
                        // AAPCS-VFP may reload R0 from a spill, move its bits
                        // to S0 and convert them there. Prior to signature
                        // recovery the conversion need not be live yet.
                        if (convention && convention->returnValueLocations().size() > 1 &&
                            convention->isArgumentPair(locationAndTerm.first.resized(64)) &&
                            use.term()->statement()) {
                            auto assignment = use.term()->statement()->asAssignment();
                            if (assignment && assignment->right() == use.term()) {
                                const auto &to = dataflow.getMemoryLocation(assignment->left());
                                if (to.domain() != locationAndTerm.first.domain() &&
                                    convention->getReturnValueLocationCovering(to)) {
                                    transferred.push_back(locationAndTerm.first);
                                }
                            }
                        }
                        if (use.term() != locationAndTerm.second && intersect(use.term(), use.location()) &&
                            liveness.isLive(use.term()))
                        {
                            used = true;
                            break;
                        }
                    }
                    if (!used) {
                        // A single wide transfer to the return register pair
                        // is stronger evidence than independent writes to R0/R1.
                        const auto &written = dataflow.getMemoryLocation(definition);
                        if (convention && written.size() > locationAndTerm.first.size() &&
                            written.addr() == locationAndTerm.first.addr() &&
                            convention->isArgumentPair(written) && written.covers(locationAndTerm.first)) {
                            unusedPart.merge(written);
                        } else {
                            unusedPart.merge(intersection);
                        }
                    }
                }
            }
        }

        if (unusedPart && unusedPart.addr() == locationAndTerm.first.addr()) {
            result.push_back(unusedPart);
        }
    }

    if (result.size() == 2 && transferred.size() == 1) {
        for (auto it = result.begin(); it != result.end(); ++it) {
            if (transferred.front().covers(*it)) {
                result.erase(it);
                break;
            }
        }
    }
    return result;
}

MemoryLocation SignatureAnalyzer::intersect(const Term *term, const MemoryLocation &memoryLocation) {
    assert(term);
    assert(memoryLocation);

    if (auto calleeId = nc::find(speculativeReturnValueTerm2calleeId_, term)) {
        return MemoryLocation::intersect(nc::find(id2returnValue_, calleeId), memoryLocation);
    } else {
        return memoryLocation;
    }
}

void SignatureAnalyzer::computeSignatures() {
    foreach (const auto &calleeId, id2referrers_ | boost::adaptors::map_keys) {
        computeSignatures(calleeId);
        canceled_.poll();
    }
}

namespace {

class ArgumentFactory {
    MemoryLocation stackPointer_;
public:

    ArgumentFactory(const Convention *convention) {
        if (convention) {
            stackPointer_ = convention->stackPointer();
        }
    }

    std::shared_ptr<Term> operator()(const MemoryLocation &memoryLocation) const {
        if (memoryLocation.domain() == MemoryDomain::STACK) {
            if (stackPointer_) {
                return std::make_shared<Dereference>(
                    std::make_unique<BinaryOperator>(
                        BinaryOperator::ADD,
                        std::make_unique<MemoryLocationAccess>(stackPointer_),
                        std::make_unique<Constant>(SizedValue(
                            stackPointer_.size<SmallBitSize>(),
                            memoryLocation.addr() / CHAR_BIT)),
                        stackPointer_.size<SmallBitSize>()),
                    MemoryDomain::MEMORY,
                    memoryLocation.size<SmallBitSize>()
                );
            } else {
                return nullptr;
            }
        } else {
            return std::make_shared<MemoryLocationAccess>(memoryLocation);
        }
    }
};

} // anonymous namespace

void SignatureAnalyzer::computeSignatures(const CalleeId &calleeId) {
    assert(calleeId);

    auto functionSignature = std::make_shared<FunctionSignature>();
    auto convention = hooks_.conventions().getConvention(calleeId);
    auto argumentFactory = ArgumentFactory(convention);

    foreach (const auto &memoryLocation, nc::find(id2arguments_, calleeId)) {
        if (auto term = argumentFactory(memoryLocation)) {
            functionSignature->arguments().push_back(term);
        }
    }

    if (auto &returnValueLocation = nc::find(id2returnValue_, calleeId)) {
        functionSignature->setReturnValue(std::make_shared<MemoryLocationAccess>(returnValueLocation));
    }

    if (calleeId.entryAddress()) {
        auto it = jniMethods_.find(*calleeId.entryAddress());
        if (it != jniMethods_.end() && it->second) {
            functionSignature->setFloatArguments(it->second->floatArguments());
        }
        signatures_.setSignature(*calleeId.entryAddress(), functionSignature);
    }

    const auto &referrers = nc::find(id2referrers_, calleeId);
    foreach (auto function, referrers.functions) {
        signatures_.setSignature(function, functionSignature);
    }

    foreach (auto call, referrers.calls) {
        auto callSignature = std::make_shared<CallSignature>();

        auto jni = jniCalls_.find(call);
        if (jni != jniCalls_.end() && referrers.calls.size() == 1) {
            callSignature->setComment(jni->second.comment);
        }

        callSignature->arguments() = functionSignature->arguments();
        foreach (const auto &memoryLocation, nc::find(call2extraArguments_, call)) {
            if (auto term = argumentFactory(memoryLocation)) {
                callSignature->arguments().push_back(term);
                functionSignature->setVariadic();
            }
        }
        callSignature->setReturnValue(functionSignature->returnValue());

        signatures_.setSignature(call, callSignature);
    }
}

} // namespace calling
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

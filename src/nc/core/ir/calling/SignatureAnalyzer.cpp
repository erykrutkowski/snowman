/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "SignatureAnalyzer.h"

#include <algorithm>
#include <functional>
#include <map>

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

namespace {

/**
 * \return Parameters in the mangled name of a function that is neither a
 *         member of a class nor a template, or an empty string.
 */
QString getMangledParameters(const QString &name) {
    if (!name.startsWith(QLatin1String("_Z"))) return QString();
    int i = name.startsWith(QLatin1String("_ZL")) ? 3 : 2;
    int length = 0;
    while (i < name.size() && name.at(i) >= '0' && name.at(i) <= '9' && length < name.size()) {
        length = length * 10 + name.at(i++).digitValue();
    }
    return length ? name.mid(i + length) : QString();
}

} // anonymous namespace

void SignatureAnalyzer::addArmJniSymbol(const image::Symbol *symbol) {
    if (auto method = ArmJni::parse(symbol)) {
        addArmJniMethod(*symbol->value(), *method);
    } else if (symbol->type() == image::SymbolType::FUNCTION && symbol->value() && symbol->section()) {
        const auto &name = symbol->name();
        const auto parameters = getMangledParameters(name);
        if (name == QLatin1String("JNI_OnLoad") || name == QLatin1String("JNI_OnUnload") ||
            name.startsWith(QLatin1String("_ZN7_JavaVM")) || parameters.startsWith(QLatin1String("P7_JavaVM"))) {
            jniMachineUsers_.push_back(*symbol->value());
        } else if (name.startsWith(QLatin1String("_ZN7_JNIEnv")) || parameters.startsWith(QLatin1String("P7_JNIEnv"))) {
            // The former are inline functions of <jni.h> that the compiler has not inlined.
            jniEnvironmentUsers_.push_back(*symbol->value());
        }
    }
}

void SignatureAnalyzer::addArmJniMethod(ByteAddr address, const QString &descriptor) {
    if (auto method = ArmJni::fromDescriptor(descriptor)) addArmJniMethod(address, *method);
}

void SignatureAnalyzer::addArmJniMethod(ByteAddr address, const ArmJni &method) {
    auto slot = jniMethods_.emplace(address, method);
    auto &existing = slot.first->second;
    if (!slot.second && existing && !existing->sameLayout(method)) existing = boost::none;
}

void SignatureAnalyzer::computeJniCalls(const image::Image *image) {
    JniCalls calls(image, dataflows_, hooks_, function2entryValues_);
    foreach (const auto &addressAndMethod, jniMethods_) {
        if (addressAndMethod.second) calls.addEnvironment(addressAndMethod.first);
    }
    foreach (auto address, jniEnvironmentUsers_) {
        calls.addEnvironment(address);
    }
    foreach (auto address, jniMachineUsers_) {
        calls.addMachine(address);
    }
    jniCalls_ = calls.analyze(canceled_);
}

const JniCalls::TableCall *SignatureAnalyzer::getJniCall(const CalleeId &calleeId) const {
    if (jniCalls_.empty() || !calleeId.callAddress()) return nullptr;

    // Code shared by several functions gives several calls with one address.
    const JniCalls::TableCall *result = nullptr;
    foreach (const auto *call, nc::find(id2referrers_, calleeId).calls) {
        auto i = jniCalls_.find(call);
        if (i == jniCalls_.end() || (result && !(*result == i->second))) return nullptr;
        result = &i->second;
    }
    return result;
}

void SignatureAnalyzer::analyze(const image::Image *image) {
    computeMappings();
    computeOrder();
    computeUses();
    computeJniCalls(image);
    computeArgumentsAndReturnValues();
    computeSignatures();
}

void SignatureAnalyzer::computeMappings() {
    foreach (const auto &functionAndDataflow, dataflows_) {
        auto function = functionAndDataflow.first;
        auto &dataflow = *functionAndDataflow.second;

        const auto functionId = getCalleeId(function);
        id2referrers_[functionId].functions.push_back(function);

        foreach (auto basicBlock, function->basicBlocks()) {
            foreach (auto statement, basicBlock->statements()) {
                if (auto call = statement->asCall()) {
                    auto id = getCalleeId(call, dataflow);

                    id2referrers_[id].calls.push_back(call);
                    function2calls_[function].push_back(call);

                    foreach (const auto &locationAndTerm, hooks_.getCallHook(call)->speculativeReturnValueTerms()) {
                        speculativeReturnValueTerm2calleeId_[locationAndTerm.second] = id;
                    }
                    foreach (const auto &locationAndTerm, hooks_.getCallHook(call)->speculativeExtensionTerms()) {
                        speculativeReturnValueTerm2calleeId_[locationAndTerm.second] = id;
                        extensionTerm2returnValueTerm_[locationAndTerm.second] =
                            hooks_.getCallHook(call)->speculativeReturnValueTerms().front().second;
                    }
                } else if (auto jump = statement->asJump()) {
                    if (dflow::isReturn(jump, dataflow)) {
                        auto id = getCalleeId(function);

                        id2referrers_[id].returns.push_back(jump);
                        function2returns_[function].push_back(jump);

                        foreach (const auto &locationAndTerm, hooks_.getReturnHook(jump)->speculativeReturnValueTerms()) {
                            speculativeReturnValueTerm2calleeId_[locationAndTerm.second] = id;
                        }
                        foreach (const auto &locationAndTerm, hooks_.getReturnHook(jump)->speculativeExtensionTerms()) {
                            speculativeReturnValueTerm2calleeId_[locationAndTerm.second] = id;
                            extensionTerm2returnValueTerm_[locationAndTerm.second] =
                                hooks_.getReturnHook(jump)->speculativeReturnValueTerms().front().second;
                        }
                    }
                }
            }
        }
    }
}

void SignatureAnalyzer::computeOrder() {
    // Signatures of callees are a source of information about callers.
    boost::unordered_set<CalleeId> visited;
    std::vector<std::pair<CalleeId, std::vector<CalleeId>>> stack;

    auto enter = [&](const CalleeId &calleeId) {
        if (!visited.insert(calleeId).second) return;
        std::vector<CalleeId> callees;
        foreach (const auto *function, nc::find(id2referrers_, calleeId).functions) {
            const auto &dataflow = *dataflows_.at(function);
            foreach (const auto *call, nc::find(function2calls_, function)) {
                callees.push_back(getCalleeId(call, dataflow));
            }
        }
        std::reverse(callees.begin(), callees.end());
        stack.push_back(std::make_pair(calleeId, std::move(callees)));
    };

    foreach (const auto &functionAndDataflow, dataflows_) {
        enter(getCalleeId(functionAndDataflow.first));
        while (!stack.empty()) {
            auto &callees = stack.back().second;
            if (callees.empty()) {
                calleeIds_.push_back(stack.back().first);
                stack.pop_back();
            } else {
                const auto callee = callees.back();
                callees.pop_back();
                enter(callee);
            }
        }
    }
    assert(calleeIds_.size() == id2referrers_.size());
}

void SignatureAnalyzer::computeUses() {
    // Registers written by functions that call nothing else.
    boost::unordered_map<CalleeId, std::vector<MemoryLocation>> leaves;
    foreach (const auto &idAndReferrers, id2referrers_) {
        const auto &functions = idAndReferrers.second.functions;
        std::vector<MemoryLocation> written;
        const bool isLeaf = !functions.empty() && std::all_of(functions.begin(), functions.end(), [&](const Function *function) {
            if (!nc::find(function2calls_, function).empty() || nc::find(function2returns_, function).empty()) return false;
            foreach (auto basicBlock, function->basicBlocks()) {
                foreach (auto statement, basicBlock->statements()) {
                    if (statement->kind() == Statement::INLINE_ASSEMBLY) return false;
                    if (auto assignment = statement->asAssignment()) {
                        written.push_back(dataflows_.at(function)->getMemoryLocation(assignment->left()));
                    }
                }
            }
            return true;
        });
        if (isLeaf) leaves[idAndReferrers.first] = std::move(written);
    }

    foreach (const auto &functionAndDataflow, dataflows_) {
        const auto *function = functionAndDataflow.first;
        function2uses_[function] = std::make_unique<dflow::Uses>(*functionAndDataflow.second);
        if (auto convention = hooks_.conventions().getConvention(getCalleeId(function))) {
            const auto &dataflow = *functionAndDataflow.second;
            function2entryValues_[function] = EntryValues(function, *convention, dataflow,
                [&](const Call *call, const MemoryLocation &reg) {
                    auto leaf = leaves.find(getCalleeId(call, dataflow));
                    return leaf != leaves.end() && std::none_of(leaf->second.begin(), leaf->second.end(),
                        [&](const MemoryLocation &location) { return location && location.overlaps(reg); });
                });
            auto saved = getSavedRegisters(function, *convention);
            if (!saved.empty()) {
                variadic_.insert(getCalleeId(function));
                function2savedRegisters_[function] = std::move(saved);
            }
        }
    }
}

std::vector<MemoryLocation> SignatureAnalyzer::getSavedRegisters(const Function *function, const Convention &convention) {
    std::vector<MemoryLocation> result;
    if (convention.argumentGroups().empty() || convention.argumentGroups().front().empty()) return result;

    const auto &dataflow = *dataflows_.at(function);
    const auto &uses = *function2uses_.at(function);

    // Registers that are read, and those with a read other than a save.
    std::vector<MemoryLocation> read, used;
    std::vector<BitAddr> saveEnds;
    std::vector<std::pair<MemoryLocation, MemoryLocation>> saves;
    foreach (const auto &entryRead, function2entryValues_[function].reads()) {
        const auto *term = entryRead.first;
        const auto *assignment = term->statement()->asAssignment();
        const auto reg = convention.getArgumentLocationCovering(entryRead.second);
        read.push_back(reg);
        if (assignment) {
            const auto *source = assignment->right();
            if (auto unary = source->asUnaryOperator()) {
                if (unary->operatorKind() == UnaryOperator::FLOAT_TO_BITS || unary->operatorKind() == UnaryOperator::FLOAT_VALUE) {
                    source = unary->operand();
                }
            }
            const auto &slot = dataflow.getMemoryLocation(assignment->left());
            // VA_START passes the address of the save area on.
            const auto &saveUses = uses.getUses(assignment->left());
            const bool reloaded = std::any_of(saveUses.begin(), saveUses.end(),
                [&](const dflow::Uses::Use &use) { return use.term()->isRead() && !isUnusedLoad(use.term(), uses); });
            if (source == term && slot.domain() == MemoryDomain::STACK && !reloaded) {
                if (reg == convention.argumentGroups().front().back()) saveEnds.push_back(slot.endAddr());
                if (slot.size() == reg.size()) saves.push_back(std::make_pair(reg, slot));
                continue;
            }
        }
        used.push_back(reg);
    }

    // The save area always extends to the last general-purpose register.
    const auto &general = convention.argumentGroups().front();
    const auto overlaps = [](const std::vector<MemoryLocation> &locations, const MemoryLocation &reg) {
        return std::any_of(locations.begin(), locations.end(),
                           [&](const MemoryLocation &location) { return location.overlaps(reg); });
    };
    for (std::size_t i = general.size(); i-- > 0;) {
        if (!overlaps(read, general[i]) || overlaps(used, general[i])) break;
        // Unoptimized code stores unused parameters as well, but in the
        // opposite order, and only the part of the register that has a value.
        const bool inArea = std::any_of(saves.begin(), saves.end(), [&](const std::pair<MemoryLocation, MemoryLocation> &save) {
            return save.first == general[i] &&
                   (result.empty() ||
                    std::any_of(saves.begin(), saves.end(), [&](const std::pair<MemoryLocation, MemoryLocation> &next) {
                        return next.first == result.back() && next.second.addr() == save.second.endAddr();
                    }));
        });
        if (!inArea) break;
        result.push_back(general[i]);
    }
    // One va_arg pointer walks over both registers and stack arguments
    // if the convention does not have separate floating-point registers.
    if (convention.argumentGroups().size() == 1 && !nc::contains(saveEnds, convention.firstArgumentOffset())) result.clear();
    if (!result.empty()) {
        for (std::size_t group = 1; group < convention.argumentGroups().size(); ++group) {
            foreach (const auto &reg, convention.argumentGroups()[group]) {
                if (overlaps(read, reg) && !overlaps(used, reg)) result.push_back(reg);
            }
        }
        // A single register has no order. Expect the floating-point ones, too.
        if (convention.argumentGroups().size() > 1 && result.size() == 1) result.clear();
    }
    return result;
}

void SignatureAnalyzer::computeArgumentsAndReturnValues() {
    int niterations = 0;

    bool changed;
    do {
        changed = false;

        foreach (const CalleeId &calleeId, calleeIds_) {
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
    const auto *jniCall = getJniCall(calleeId);
    if (jniCall && jniCall->complete) {
        auto &args = id2arguments_[calleeId];
        if (args == jniCall->arguments) return false;
        args = jniCall->arguments;
        return true;
    }

    // An import stub only jumps to an unknown address. It says nothing about
    // the arguments of the function it stands for.
    const bool unknownBody = std::all_of(referrers.functions.begin(), referrers.functions.end(),
        [&](const Function *function) {
            return nc::find(function2returns_, function).empty() && nc::find(function2calls_, function).empty() &&
                   function2entryValues_[function].reads().empty();
        });

    struct Placement {
        MemoryLocation inFunctions;
        bool proven;
        std::size_t undecided; ///< Number of other calls that do not contradict the argument.
        boost::unordered_map<const Call *, MemoryLocation> inCalls;

        Placement(): proven(false), undecided(0) {}
    };

    std::map<MemoryLocation, Placement> placements;

    foreach (auto function, referrers.functions) {
        foreach (const auto &use, getUndefinedUses(function)) {
            if (auto argumentLocation = convention->getArgumentLocationCovering(use.first)) {
                auto &placement = placements[argumentLocation];
                placement.inFunctions.merge(use.first);
                placement.proven = placement.proven || use.second;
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

    if (unknownBody) {
        foreach (auto &locationAndPlacement, placements) {
            foreach (auto call, referrers.calls) {
                if (!nc::contains(locationAndPlacement.second.inCalls, call) &&
                    isPossibleArgument(call, locationAndPlacement.first)) {
                    ++locationAndPlacement.second.undecided;
                }
            }
        }
    }

    const bool variadic = variadic_.find(calleeId) != variadic_.end();
    auto getArgumentLocation = [&](const Placement &placement) -> MemoryLocation {
        if (placement.inFunctions) {
            return placement.inFunctions;
        } else if (!variadic && !placement.inCalls.empty() &&
                   placement.inCalls.size() * 2 + placement.undecided >= referrers.calls.size() &&
                   isHomogeneous(placement.inCalls | boost::adaptors::map_values)) {
            return placement.inCalls.begin()->second;
        } else {
            return MemoryLocation();
        }
    };

    std::vector<MemoryLocation> arguments, proven;
    boost::unordered_map<const Call *, std::vector<MemoryLocation>> extraArguments;

    foreach (auto &locationAndPlacement, placements) {
        if (auto location = getArgumentLocation(locationAndPlacement.second)) {
            if (location.addr() == locationAndPlacement.first.addr()) {
                arguments.push_back(location);
                // Without the function itself, trust all its callers.
                if (locationAndPlacement.second.proven || (unknownBody &&
                    locationAndPlacement.second.inCalls.size() + locationAndPlacement.second.undecided ==
                        referrers.calls.size())) proven.push_back(location);
            }
        } else if (unknownBody || variadic || jniCall) {
            // Otherwise, a few callers left an unused value in the register.
            foreach (const auto &callAndLocation, locationAndPlacement.second.inCalls) {
                if (callAndLocation.second.addr() == locationAndPlacement.first.addr()) {
                    extraArguments[callAndLocation.first].push_back(callAndLocation.second);
                }
            }
        }
    }

    if (jniCall) {
        // Add what the function certainly reads to the variable arguments.
        foreach (const auto &location, jniCall->arguments) {
            arguments.erase(std::remove_if(arguments.begin(), arguments.end(),
                [&](const MemoryLocation &argument) { return argument.overlaps(location); }), arguments.end());
            arguments.push_back(location);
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
    if (!ordered) {
        arguments = convention->sortArguments(std::move(arguments), proven, unknownBody ? 2 : -1);
    }

    foreach (auto &callAndLocations, extraArguments) {
        auto &callArguments = callAndLocations.second;
        callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());
        callArguments = convention->sortArguments(std::move(callArguments));
        callArguments.erase(
            std::remove_if(callArguments.begin(), callArguments.end(),
                [&](const MemoryLocation &location) {
                    return nc::contains(arguments, location);
                }),
            callArguments.end());
    }

    bool changed = false;

    auto &oldProvenArguments = id2provenArguments_[calleeId];
    if (oldProvenArguments != proven) {
        oldProvenArguments = std::move(proven);
        changed = true;
    }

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

    // The declaration is better evidence than the use of the registers.
    if (const auto *jniCall = getJniCall(calleeId)) {
        if (!jniCall->returnsValue || jniCall->returnValue) {
            const bool changed = id2returnValue_[calleeId] != jniCall->returnValue;
            id2returnValue_[calleeId] = jniCall->returnValue;
            return changed;
        }
    }
    if (calleeId.entryAddress() && !jniMethods_.empty()) {
        const auto method = nc::find(jniMethods_, *calleeId.entryAddress());
        if (method && !method->returnKind().isNull()) {
            const auto location = ArmJni::getReturnValueLocation(*convention, method->returnKind());
            if (location || method->returnKind() == 'V') {
                const bool changed = id2returnValue_[calleeId] != location;
                id2returnValue_[calleeId] = location;
                return changed;
            }
        }
    }

    const auto &referrers = nc::find(id2referrers_, calleeId);

    struct Placement {
        MemoryLocation location;
        std::size_t votes;

        Placement(): votes(0) {}
    };

    std::map<MemoryLocation, Placement> placements;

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

    // A function leaves the upper part of a large result in its registers.
    if (returnValueLocation && !convention->returnValueExtensions().empty() &&
        returnValueLocation.covers(convention->returnValueLocations().front())) {
        const auto lower = convention->returnValueLocations().front();
        while (returnValueLocation.size() > lower.size()) {
            const std::size_t last = returnValueLocation.size() / lower.size() == 2 ? 0 : 1;
            bool hasReturns = false, plausible = false;
            foreach (auto function, referrers.functions) {
                foreach (auto ret, nc::find(function2returns_, function)) {
                    hasReturns = true;
                    const auto *term = hooks_.getReturnHook(ret)->speculativeExtensionTerms()[last].second;
                    foreach (const auto &chunk, dataflows_.at(function)->getDefinitions(term).chunks()) {
                        foreach (const Term *definition, chunk.definitions()) {
                            plausible = plausible || intersect(definition, chunk.location());
                        }
                    }
                }
            }
            // Import stubs jump to an unknown address.
            const bool unknownBody = std::all_of(referrers.functions.begin(), referrers.functions.end(),
                [&](const Function *function) {
                    return nc::find(function2returns_, function).empty() && nc::find(function2calls_, function).empty();
                });
            if (plausible || (!hasReturns && unknownBody)) break;
            returnValueLocation = lower.resized(returnValueLocation.size() / 2);
        }
    }

    // The callers of a function can ignore the upper half of its result.
    if (returnValueLocation && !convention->returnValueExtensions().empty() &&
        nc::contains(convention->returnValueLocations(), returnValueLocation) && !referrers.calls.empty()) {
        foreach (auto function, referrers.functions) {
            foreach (auto ret, nc::find(function2returns_, function)) {
                foreach (const auto &memoryLocation, getUnusedReturnValueLocations(ret)) {
                    if (memoryLocation.covers(returnValueLocation)) returnValueLocation = memoryLocation;
                }
            }
        }
    } else if (returnValueLocation && !convention->returnValueExtensions().empty() && !referrers.calls.empty()) {
        // They can also use only the lowest bits of a single register.
        auto size = returnValueLocation.size();
        foreach (auto function, referrers.functions) {
            foreach (auto ret, nc::find(function2returns_, function)) {
                size = std::max(size, getReturnedSize(ret, returnValueLocation));
            }
        }
        returnValueLocation = returnValueLocation.resized(size);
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

bool SignatureAnalyzer::isUnusedLoad(const Term *term, const dflow::Uses &uses) {
    const auto *load = term->statement()->asAssignment();
    if (!load || load->right() != term) return false;
    const auto &loadUses = uses.getUses(load->left());
    return std::none_of(loadUses.begin(), loadUses.end(),
                        [&](const dflow::Uses::Use &use) { return intersect(use.term(), use.location()); });
}

std::vector<std::pair<MemoryLocation, bool>> SignatureAnalyzer::getUndefinedUses(const Function *function) {
    assert(function != nullptr);

    auto &dataflow = *dataflows_.at(function);

    std::vector<std::pair<MemoryLocation, bool>> result;
    const auto &entryValues = function2entryValues_[function];
    const auto &saved = nc::find(function2savedRegisters_, function);

    /*
     * An argument register read before any write contains an argument.
     */
    const auto *convention = hooks_.conventions().getConvention(getCalleeId(function));
    const auto &uses = *function2uses_.at(function);
    auto isAllocation = [&](const Term *read) {
        // PUSH with an arbitrary register is the shortest way to allocate
        // stack space, and POP to free it. A parameter would be used again.
        const auto *assignment = read->statement()->asAssignment();
        if (!assignment || convention->pushedArguments()) return false;
        if (!dflow::isRegisterSave(assignment->left(), convention->stackPointer(), dataflow)) return false;
        const auto &slotUses = uses.getUses(assignment->left());
        return std::none_of(slotUses.begin(), slotUses.end(),
            [&](const dflow::Uses::Use &use) { return use.term()->isRead() && !isUnusedLoad(use.term(), uses); });
    };
    foreach (const auto &read, entryValues.reads()) {
        const auto isSaved = [&](const MemoryLocation &reg) { return reg.covers(read.second); };
        if (std::none_of(saved.begin(), saved.end(), isSaved) && !isAllocation(read.first)) {
            if (auto location = intersect(read.first, read.second)) result.push_back(std::make_pair(location, true));
        }
    }

    /*
     * If a term reads a stack location through which an argument
     * can be passed, and nobody defines this memory location, this
     * location is likely to be actually used for passing an argument.
     */
    foreach (const auto &termAndLocation, dataflow.term2location()) {
        auto term = termAndLocation.first;
        const auto &memoryLocation = termAndLocation.second;

        if (memoryLocation && memoryLocation.domain() == MemoryDomain::STACK && term->isRead() &&
            dataflow.getDefinitions(term).empty() && intersect(term, memoryLocation)) {
            result.push_back(std::make_pair(memoryLocation, true));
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

        const auto &provenArguments = nc::find(id2provenArguments_, calleeId);
        foreach (auto memoryLocation, callArguments) {
            const bool proven = nc::contains(provenArguments, memoryLocation);
            memoryLocation = fixer.addStackOffset(memoryLocation);

            if (memoryLocation && reachingDefinitions.projected(memoryLocation).empty() &&
                (memoryLocation.domain() == MemoryDomain::STACK || entryValues.isIntact(call, memoryLocation))) {
                result.push_back(std::make_pair(memoryLocation, proven));
            }
        }
    }

    return result;
}

namespace {

/**
 * Whether a term is read only to compute a flag that nobody reads. T32 code
 * prefers short instructions, such as MOVS, that always update the flags.
 */
bool isDeadFlag(const Term *read, const dflow::Uses &uses, int depth = 0) {
    const auto *assignment = read->statement() ? read->statement()->asAssignment() : nullptr;
    if (!assignment || assignment->left()->size() != 1 || !assignment->left()->asMemoryLocationAccess() || depth > 3) {
        return false;
    }
    foreach (const auto &use, uses.getUses(assignment->left())) {
        if (!isDeadFlag(use.term(), uses, depth + 1)) return false;
    }
    return true;
}

} // anonymous namespace

bool SignatureAnalyzer::isPossibleArgument(const Call *call, const MemoryLocation &location) {
    const auto *function = call->basicBlock()->function();
    const auto &entryValues = function2entryValues_[function];
    if (entryValues.isIntact(call, location)) return true;
    if (!entryValues.isAvailable(call, location)) return false;

    const auto definitions = dataflows_.at(function)->getDefinitions(
        hooks_.getCallHook(call)->snapshotStatement()).projected(location);
    foreach (const auto &chunk, definitions.chunks()) {
        foreach (const Term *term, chunk.definitions()) {
            if (term->isWrite() && !dflow::isCleared(term) && intersect(term, chunk.location())) return true;
        }
    }
    return false;
}

std::vector<MemoryLocation> SignatureAnalyzer::getUnusedDefines(const Call *call) {
    assert(call != nullptr);

    std::vector<MemoryLocation> result;

    auto callHook = hooks_.getCallHook(call);
    auto function = call->basicBlock()->function();
    auto &dataflow = *dataflows_.at(function);
    auto &uses = *function2uses_.at(function);
    auto fixer = StackOffsetFixer(callHook->stackPointer(), dataflow);
    const auto &entryValues = function2entryValues_[function];

    const auto *convention = hooks_.conventions().getConvention(getCalleeId(call, dataflow));

    foreach (const auto &chunk, dataflow.getDefinitions(callHook->snapshotStatement()).chunks()) {
        // Arguments of an earlier call are not arguments of this one.
        if (!entryValues.isAvailable(call, chunk.location())) continue;
        foreach (const Term *term, chunk.definitions()) {
            if (term->isWrite() && !dflow::isCleared(term) && intersect(term, chunk.location())) {
                if (convention && !convention->pushedArguments() &&
                    dflow::isRegisterSave(term, convention->stackPointer(), dataflow)) continue;
                // A cleanup ignores the type of the exception.
                const auto *intrinsic = term->source() ? term->source()->asIntrinsic() : nullptr;
                if (intrinsic && intrinsic->intrinsicKind() == Intrinsic::EXCEPTION_SELECTOR) continue;
                bool used = false;
                foreach (const auto &use, uses.getUses(term)) {
                    if (intersect(use.term(), use.location()) && !isDeadFlag(use.term(), uses)) {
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

    // A read of the next register after the call can only be a read of the
    // rest of a larger value. The callee does not preserve these registers.
    const auto &dataflow = *dataflows_.at(function);
    const auto &extensions = callHook->speculativeExtensionTerms();
    auto isExtensionUse = [&](const dflow::Uses::Use &use) {
        if (!intersect(use.term(), use.location())) return false;
        if (const auto *returned = nc::find(extensionTerm2returnValueTerm_, use.term())) {
            // The function returns the entire result of the call.
            foreach (const auto &chunk, dataflow.getDefinitions(returned).chunks()) {
                if (nc::contains(chunk.definitions(), callHook->speculativeReturnValueTerms().front().second)) return true;
            }
            return false;
        }
        // A predicated write and a read with the same predicate look as if
        // the read could see the older value.
        foreach (const auto &chunk, dataflow.getDefinitions(use.term()).chunks()) {
            if (!chunk.location().overlaps(use.location())) continue;
            foreach (const Term *definition, chunk.definitions()) {
                if (!nc::contains(extensionTerm2returnValueTerm_, definition)) return false;
            }
        }
        return true;
    };
    for (std::size_t i = extensions.size(); i-- > 0;) {
        const auto &extensionUses = uses.getUses(extensions[i].second);
        if (std::any_of(extensionUses.begin(), extensionUses.end(), isExtensionUse)) {
            const auto first = callHook->speculativeReturnValueTerms().front().first;
            const auto wide = first.resized(first.size() * (i == 0 ? 2 : 4));
            result.erase(std::remove_if(result.begin(), result.end(),
                [&](const MemoryLocation &location) { return location.overlaps(first); }), result.end());
            result.push_back(wide);
            break;
        }
    }

    return result;
}

/**
 * Functions seldom leave an unused value in the second result register. If
 * they do, it is the upper half of the result, unless the instruction has
 * another purpose.
 */
bool SignatureAnalyzer::isPreparedResult(const Function *function, const Term *definition, const MemoryLocation &location) {
    const auto *convention = hooks_.conventions().getConvention(getCalleeId(function));
    if (!convention || convention->scratchRegisters().empty() || location != convention->returnValueLocations().front()) return false;

    const auto &dataflow = *dataflows_.at(function);
    const auto written = [&]() {
        std::vector<bool> result(convention->scratchRegisters().size());
        foreach (const auto *basicBlock, function->basicBlocks()) {
            foreach (const auto *statement, basicBlock->statements()) {
                const auto *assignment = statement->asAssignment();
                const auto *access = assignment ? assignment->left()->asMemoryLocationAccess() : nullptr;
                if (!access) continue;
                for (std::size_t i = 0; i < result.size(); ++i) {
                    if (convention->scratchRegisters()[i].overlaps(access->memoryLocation())) result[i] = true;
                }
            }
        }
        return result;
    }();
    if (!written.front() || std::find(written.begin(), written.end(), false) == written.end()) return false;

    // A value computed from the first argument can stay in its register, and
    // an argument of a call has to be there.
    const auto &entryReads = function2entryValues_[function].reads();
    std::vector<const Term *> definitions(1, definition);
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        const auto *statement = definitions[i]->statement();
        const auto *assignment = statement ? statement->asAssignment() : nullptr;
        if (!assignment || assignment->left() != definitions[i] || !assignment->instruction()) return false;

        bool derived = false;
        std::function<void(const Term *)> visit = [&](const Term *term) {
            const auto &read = dataflow.getMemoryLocation(term);
            if (read && read.overlaps(location)) {
                derived = derived || std::any_of(entryReads.begin(), entryReads.end(),
                    [&](const EntryValues::Read &entryRead) { return entryRead.first == term; });
                foreach (const auto &chunk, dataflow.getDefinitions(term).chunks()) {
                    foreach (const Term *other, chunk.definitions()) {
                        if (!nc::contains(definitions, other)) definitions.push_back(other);
                    }
                }
            }
            term->callOnChildren(visit);
        };
        visit(assignment->right());
        if (derived) return false;
    }
    foreach (const auto *call, nc::find(function2calls_, function)) {
        const auto &passed = dataflow.getDefinitions(hooks_.getCallHook(call)->snapshotStatement()).projected(location);
        foreach (const auto &chunk, passed.chunks()) {
            foreach (const Term *other, chunk.definitions()) {
                if (nc::contains(definitions, other)) return false;
            }
        }
    }
    return true;
}

bool SignatureAnalyzer::isUpperHalf(const Term *definition, const MemoryLocation &lower, const dflow::Dataflow &dataflow,
                                    const dflow::Uses &uses) {
    const auto *assignment = definition->statement() ? definition->statement()->asAssignment() : nullptr;
    if (!assignment || assignment->left() != definition || !assignment->instruction()) return false;

    // POP into an arbitrary register frees stack space.
    const auto &source = dataflow.getMemoryLocation(assignment->right());
    if (source && source.domain() == MemoryDomain::STACK && dataflow.getDefinitions(assignment->right()).empty()) return false;

    auto isShifted = [](const Term *term) {
        const auto *truncate = term->asUnaryOperator();
        const auto *shift = truncate && truncate->operatorKind() == UnaryOperator::TRUNCATE ?
            truncate->operand()->asBinaryOperator() : nullptr;
        return shift && (shift->operatorKind() == BinaryOperator::SHR || shift->operatorKind() == BinaryOperator::SAR);
    };

    foreach (const auto *statement, assignment->basicBlock()->statements()) {
        const auto *other = statement->instruction() == assignment->instruction() ? statement->asAssignment() : nullptr;
        if (!other || other == assignment || !other->left()->asMemoryLocationAccess()) continue;
        const auto &location = other->left()->asMemoryLocationAccess()->memoryLocation();
        if (location.size() == 1) {
            // A comparison of 64-bit values also computes a difference.
            const auto &flagUses = uses.getUses(other->left());
            if (std::any_of(flagUses.begin(), flagUses.end(), [&](const dflow::Uses::Use &use) {
                    return use.term()->statement() && use.term()->statement()->instruction() != assignment->instruction();
                })) return false;
        } else if (location == lower) {
            // Two registers with one instruction: a load, or a product with
            // its halves in this order. A write-back does not qualify.
            const bool loads = assignment->right()->asDereference() && other->right()->asDereference();
            if (!loads && !isShifted(assignment->right())) return false;
        } else if (location.domain() == lower.domain() && !other->right()->asConstant()) {
            return false; // An assignment of a constant updates the program counter.
        }
    }
    return true;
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

namespace {

/**
 * The bits of a floating-point register are printed as a constant if they are
 * known. The instruction that stores the register still uses it.
 */
bool isLiveTransfer(const Term *term, const dflow::Dataflow &dataflow, const liveness::Liveness &liveness) {
    const auto *assignment = term->statement() ? term->statement()->asAssignment() : nullptr;
    const auto *transfer = assignment ? assignment->right()->asUnaryOperator() : nullptr;
    return transfer && transfer->operatorKind() == UnaryOperator::FLOAT_TO_BITS && transfer->operand() == term &&
           dataflow.getValue(transfer)->abstractValue().isConcrete() && liveness.isLive(assignment->left());
}

} // anonymous namespace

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
                if (dflow::isCleared(definition)) continue;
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
                            (liveness.isLive(use.term()) || isLiveTransfer(use.term(), dataflow, liveness)))
                        {
                            used = true;
                            break;
                        }
                    }
                    if (used && isPreparedResult(function, definition, locationAndTerm.first)) used = false;
                    if (!used) {
                        // A single wide transfer to the return register pair
                        // is stronger evidence than independent writes to R0/R1.
                        auto written = dataflow.getMemoryLocation(definition);
                        if (convention && locationAndTerm.first != convention->returnValueLocations().front()) {
                            // S0 can be a half of a double that another function returned.
                            if (auto calleeId = nc::find(speculativeReturnValueTerm2calleeId_, definition)) {
                                const auto returned = nc::find(id2returnValue_, calleeId);
                                if (returned && returned.covers(written)) written = returned;
                            }
                        }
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
            const auto &extensions = returnHook->speculativeExtensionTerms();
            if (!extensions.empty() && unusedPart == locationAndTerm.first &&
                locationAndTerm.first == returnHook->speculativeReturnValueTerms().front().first) {
                foreach (const auto &chunk, dataflow.getDefinitions(extensions.front().second).chunks()) {
                    foreach (const Term *definition, chunk.definitions()) {
                        const auto part = intersect(definition, chunk.location());
                        if (!part || part != extensions.front().first) continue;
                        const auto &definitionUses = uses.getUses(definition);
                        const bool used = std::any_of(definitionUses.begin(), definitionUses.end(),
                            [&](const dflow::Uses::Use &use) {
                                return use.term() != extensions.front().second && intersect(use.term(), use.location()) &&
                                       !isDeadFlag(use.term(), uses);
                            });
                        // The rest of a result that another function returned
                        // counts only together with its first register.
                        if (const auto *first = nc::find(extensionTerm2returnValueTerm_, definition)) {
                            foreach (const auto &lower, defs.chunks()) {
                                if (nc::contains(lower.definitions(), first)) unusedPart.merge(part);
                            }
                        } else if (!used && isUpperHalf(definition, locationAndTerm.first, dataflow, uses)) {
                            unusedPart.merge(part);
                        }
                    }
                }
            }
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

BitSize SignatureAnalyzer::getReturnedSize(const Jump *jump, const MemoryLocation &location) {
    const auto *function = jump->basicBlock()->function();
    const auto &dataflow = *dataflows_.at(function);
    BitSize result = 0;

    foreach (const auto &locationAndTerm, hooks_.getReturnHook(jump)->speculativeReturnValueTerms()) {
        const auto &reg = locationAndTerm.first;
        if (!reg.covers(location) || reg.addr() != location.addr()) continue;

        const auto &chunks = dataflow.getDefinitions(locationAndTerm.second).chunks();
        // An argument that is still in its register is returned as is.
        if (chunks.empty()) return reg.size();
        foreach (const auto &chunk, chunks) {
            foreach (const Term *definition, chunk.definitions()) {
                const auto part = intersect(definition, chunk.location());
                if (!part || dflow::isCleared(definition)) continue;
                BitSize size = part.endAddr() - reg.addr();
                const auto *assignment = definition->statement() ? definition->statement()->asAssignment() : nullptr;
                if (assignment && assignment->left() == definition && definition->size() == reg.size()) {
                    // A write to a narrow register clears the rest.
                    const auto *extension = assignment->right()->asUnaryOperator();
                    const auto *constant = assignment->right()->asConstant();
                    if (extension && extension->operatorKind() == UnaryOperator::ZERO_EXTEND) {
                        size = std::min<BitSize>(size, extension->operand()->size());
                    } else if (constant && constant->value().value() <= 0xffffffff) {
                        size = std::min<BitSize>(size, 32);
                    }
                }
                result = std::max(result, size);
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
    foreach (const auto &calleeId, calleeIds_) {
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
    if (variadic_.find(calleeId) != variadic_.end()) functionSignature->setVariadic();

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

        if (const auto *jniCall = getJniCall(calleeId)) {
            callSignature->setComment(jniCall->comment);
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

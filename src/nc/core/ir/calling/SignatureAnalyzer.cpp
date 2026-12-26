/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "SignatureAnalyzer.h"

#include <algorithm>
#include <functional>
#include <map>

#include <boost/range/adaptor/map.hpp>

#include <nc/common/Foreach.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Platform.h>
#include <nc/core/image/Reader.h>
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
#include "FormatStrings.h"
#include "Hooks.h"
#include "LibraryFunctions.h"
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
      log_(log), architecture_(nullptr) {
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
    architecture_ = image->platform().architecture();
    computeMappings();
    computeOrder();
    computeUses();
    computeJniCalls(image);
    computeKnownFunctions(image);
    computeFormats(image);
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
        foreach (const auto *call, nc::find(function2calls_, function)) {
            const auto *snapshot = hooks_.getCallHook(call)->snapshotStatement();
            foreach (const auto &chunk, functionAndDataflow.second->getDefinitions(snapshot).chunks()) {
                foreach (const Term *term, chunk.definitions()) {
                    if (nc::contains(speculativeReturnValueTerm2calleeId_, term)) {
                        returnValueTerm2nextCalls_[term].push_back(std::make_pair(call, chunk.location()));
                    }
                }
            }
        }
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
                const auto countNamed = [&](const std::vector<MemoryLocation> &group) -> std::size_t {
                    const auto isSaved = [&](const MemoryLocation &reg) { return nc::contains(saved, reg); };
                    const auto first = std::find_if(group.begin(), group.end(), isSaved);
                    return first == group.end() ? 0 : first - group.begin();
                };
                const auto &groups = convention->argumentGroups();
                const auto calleeId = getCalleeId(function);
                variadic_.insert(calleeId);
                id2namedArguments_[calleeId] =
                    NamedArguments{countNamed(groups.front()), groups.size() > 1 ? countNamed(groups[1]) : 0, false};
                function2savedRegisters_[function] = std::move(saved);
            } else {
                saved = getSavedState(function, *convention);
                if (!saved.empty()) function2savedRegisters_[function] = std::move(saved);
            }
        }
    }
}

std::vector<MemoryLocation> SignatureAnalyzer::getSavedState(const Function *function, const Convention &convention) {
    std::vector<MemoryLocation> result;
    if (convention.argumentGroups().size() < 2) return result;

    const auto &dataflow = *dataflows_.at(function);
    std::vector<MemoryLocation> used;
    foreach (const auto &read, function2entryValues_[function].reads()) {
        if (nc::contains(speculativeReturnValueTerm2calleeId_, read.first)) continue;
        const auto reg = convention.getArgumentLocationCovering(read.second);
        const auto *assignment = read.first->statement()->asAssignment();
        const auto *source = assignment ? assignment->right() : nullptr;
        if (source && source->asUnaryOperator()) source = source->asUnaryOperator()->operand();
        const bool isStored = source == read.first && assignment->left()->asDereference() &&
                              dataflow.getMemoryLocation(assignment->left()).domain() != MemoryDomain::STACK;
        (isStored ? result : used).push_back(reg);
    }
    result.erase(std::remove_if(result.begin(), result.end(),
        [&](const MemoryLocation &reg) { return nc::contains(used, reg); }), result.end());

    // The first argument is the address of the structure.
    foreach (const auto &group, convention.argumentGroups()) {
        foreach (const auto &reg, group) {
            if (reg != convention.argumentGroups().front().front() && !nc::contains(result, reg)) {
                result.clear();
                return result;
            }
        }
    }
    return result;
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
        // The first registers also return values, and these reads come with
        // every return.
        if (nc::contains(speculativeReturnValueTerm2calleeId_, term)) continue;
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
    if (result.empty() && convention.argumentGroups().size() > 1 && general.front().size() == 64) {
        // GCC omits the general-purpose registers if va_arg never needs them.
        // It saves whole vector registers, although their halves are enough.
        const auto &floating = convention.argumentGroups()[1];
        for (std::size_t i = floating.size(); i-- > 0;) {
            const auto save = std::find_if(saves.begin(), saves.end(),
                [&](const std::pair<MemoryLocation, MemoryLocation> &pair) { return pair.first == floating[i]; });
            if (save == saves.end() || overlaps(used, floating[i])) break;
            const bool inArea = result.empty() ||
                std::any_of(saves.begin(), saves.end(), [&](const std::pair<MemoryLocation, MemoryLocation> &next) {
                    return next.first == result.back() && next.second.addr() == save->second.addr() + 128;
                });
            if (!inArea) break;
            result.push_back(floating[i]);
        }
        if (result.size() < 2) result.clear();
    }
    return result;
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

namespace {

bool isArm(const image::Image *image) {
    if (!image || !image->platform().architecture()) return false;
    const auto &name = image->platform().architecture()->name();
    return name == QLatin1String("aarch64") || name.startsWith(QLatin1String("arm"));
}

} // anonymous namespace

bool SignatureAnalyzer::hasUnknownBody(const CalleeId &calleeId) const {
    // An import stub only jumps to an unknown address. It says nothing about
    // the arguments of the function it stands for.
    const auto &functions = nc::find(id2referrers_, calleeId).functions;
    return std::all_of(functions.begin(), functions.end(), [&](const Function *function) {
        return nc::find(function2calls_, function).empty() && nc::find(function2returns_, function).empty() &&
               nc::find(function2entryValues_, function).reads().empty();
    });
}

void SignatureAnalyzer::computeKnownFunctions(const image::Image *image) {
    if (!isArm(image)) return;

    foreach (const auto &idAndReferrers, id2referrers_) {
        const auto &calleeId = idAndReferrers.first;
        const auto *convention = hooks_.conventions().getConvention(calleeId);
        const auto *symbol = calleeId.entryAddress() ? image->getSymbol(*calleeId.entryAddress()) : nullptr;
        if (!convention || convention->argumentGroups().empty() || !symbol) continue;

        // A program can use the name of a library function for its own one.
        const auto &name = symbol->name();
        if (!hasUnknownBody(calleeId) && !name.startsWith(QLatin1String("__"))) continue;
        auto prototype = LibraryFunctions::getPrototype(name);
        if (prototype.isEmpty()) continue;

        KnownFunction function;
        function.variadic = prototype.endsWith(QLatin1Char(LibraryFunctions::VARIADIC));
        if (function.variadic) prototype.chop(1);
        function.kinds = prototype;

        const bool a64 = convention->argumentGroups().front().front().size() == 64;
        QString layout;
        bool floating = false;
        foreach (QChar kind, prototype) {
            switch (kind.toLatin1()) {
                case LibraryFunctions::VOID: layout += QLatin1Char('V'); break;
                case LibraryFunctions::INT: case LibraryFunctions::UNSIGNED: layout += QLatin1Char('I'); break;
                case LibraryFunctions::LONG: case LibraryFunctions::SIZE: layout += QLatin1Char(a64 ? 'J' : 'I'); break;
                case LibraryFunctions::LONG_LONG: case LibraryFunctions::UNSIGNED_LONG_LONG: layout += QLatin1Char('J'); break;
                case LibraryFunctions::POINTER: layout += QLatin1Char('L'); break;
                case LibraryFunctions::FLOAT: layout += QLatin1Char('F'); floating = true; break;
                case LibraryFunctions::DOUBLE: layout += QLatin1Char('D'); floating = true; break;
                default: assert(!"Unexpected kind of an argument.");
            }
        }
        // The VFP variant of the ARM convention needs another layout.
        if (floating && !a64 && convention->argumentGroups().size() > 1) continue;
        if (!ArmJni::getLayout(*convention, layout.mid(1), function.arguments)) continue;
        function.returnValue = ArmJni::getReturnValueLocation(*convention, layout[0]);
        id2knownFunction_[calleeId] = std::move(function);
    }
}

void SignatureAnalyzer::computeFormats(const image::Image *image) {
    if (!isArm(image)) return;

    foreach (const auto &idAndReferrers, id2referrers_) {
        const auto &calleeId = idAndReferrers.first;
        const auto *convention = hooks_.conventions().getConvention(calleeId);
        if (!convention || convention->argumentGroups().empty()) continue;

        bool scans = false;
        const auto *symbol = calleeId.entryAddress() ? image->getSymbol(*calleeId.entryAddress()) : nullptr;
        if (const auto function = symbol ? FormatStrings::getFunction(symbol->name()) : boost::none) {
            scans = function->scans;
            variadic_.insert(calleeId);
            id2namedArguments_[calleeId] = NamedArguments{function->formatIndex + 1, 0, true};
        }
        const auto named = id2namedArguments_.find(calleeId);
        if (named == id2namedArguments_.end() || !named->second.general) continue;
        const auto &general = convention->argumentGroups().front();
        if (named->second.general > general.size()) continue;
        const auto &location = general[named->second.general - 1];

        boost::unordered_map<const Call *, QString> formats;
        bool hasArguments = named->second.known;
        foreach (const auto *call, idAndReferrers.second.calls) {
            const auto &dataflow = *dataflows_.at(call->basicBlock()->function());
            const auto definitions = dataflow.getDefinitions(hooks_.getCallHook(call)->snapshotStatement()).projected(location);
            if (definitions.chunks().size() != 1 || definitions.chunks().front().location() != location) continue;

            // Different messages can share a call.
            boost::optional<QString> kinds;
            bool valid = true;
            foreach (const Term *term, definitions.chunks().front().definitions()) {
                const auto &value = dataflow.getValue(term)->abstractValue();
                if (!value.isConcrete()) {
                    valid = false;
                    break;
                }
                const auto address = static_cast<ByteAddr>(value.asConcrete().value());
                char byte;
                valid = image->readBytes(address, &byte, 1) == 1;
                if (!valid) break;
                const auto parsed = FormatStrings::parse(image::Reader(image).readAsciizString(address, 4096), scans);
                valid = parsed && (!kinds || *kinds == *parsed);
                if (!valid) break;
                kinds = parsed;
            }
            if (!valid || !kinds) continue;
            hasArguments = hasArguments || !kinds->isEmpty();
            formats[call] = *kinds;
        }
        // The last named argument of another function is an ordinary string.
        if (hasArguments) call2format_.insert(formats.begin(), formats.end());
    }
}

boost::optional<std::vector<MemoryLocation>> SignatureAnalyzer::getFormattedArguments(const Call *call, const CalleeId &calleeId) {
    const auto format = call2format_.find(call);
    if (format == call2format_.end()) return boost::none;

    const auto &convention = *hooks_.conventions().getConvention(calleeId);
    const auto &named = id2namedArguments_.at(calleeId);
    const auto &general = convention.argumentGroups().front();
    const auto word = general.front().size<BitSize>();
    const bool wide = word == 64;
    std::size_t ngeneral = named.general, nfloating = named.floating;
    BitSize stackOffset = convention.firstArgumentOffset();

    std::vector<MemoryLocation> result;
    foreach (QChar character, format->second) {
        const char kind = character.toLatin1();
        if (kind == LibraryFunctions::LONG_DOUBLE && wide) return boost::none;
        const bool floating = kind == LibraryFunctions::DOUBLE || kind == LibraryFunctions::LONG_DOUBLE;
        const BitSize size = kind == LibraryFunctions::INT || kind == LibraryFunctions::UNSIGNED ? 32
                           : floating || kind == LibraryFunctions::LONG_LONG || kind == LibraryFunctions::UNSIGNED_LONG_LONG ? 64
                           : word;
        // AAPCS passes 64 bits in an aligned pair of 32-bit registers.
        const std::size_t nwords = size > word ? 2 : 1;
        if (nwords == 2 && ngeneral % 2) ++ngeneral;

        MemoryLocation location;
        if (floating && wide) {
            const auto &registers = convention.argumentGroups()[1];
            if (nfloating < registers.size()) location = registers[nfloating++];
        } else if (ngeneral + nwords <= general.size()) {
            location = general[ngeneral].resized(size);
            ngeneral += nwords;
        }
        if (!location) {
            // An unused register does not take any values after the first
            // argument on the stack.
            if (!wide) {
                ngeneral = general.size();
                if (nwords == 2 && stackOffset % 64) stackOffset += word;
            }
            location = MemoryLocation(MemoryDomain::STACK, stackOffset, size);
            stackOffset += nwords * word;
        }
        result.push_back(location);
    }

    const auto *callHook = hooks_.getCallHook(call);
    const auto &dataflow = *dataflows_.at(call->basicBlock()->function());
    auto fixer = StackOffsetFixer(callHook->stackPointer(), dataflow);
    foreach (const auto &location, result) {
        if (location.domain() == MemoryDomain::STACK) {
            const auto slot = fixer.addStackOffset(location);
            if (!slot || dataflow.getDefinitions(callHook->snapshotStatement()).projected(slot).empty()) return boost::none;
        } else if (!isPossibleArgument(call, location)) {
            return boost::none;
        }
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

void SignatureAnalyzer::addIgnoredArguments(const std::vector<const Function *> &functions, const Convention &convention,
                                            std::vector<MemoryLocation> &arguments, std::vector<MemoryLocation> &proven) {
    if (convention.pushedArguments() || convention.argumentGroups().empty()) return;

    // An access far away from the others means that the offset is wrong.
    const std::size_t maxSlots = 16;
    std::vector<bool> usedSlots;
    foreach (const auto &location, arguments) {
        if (location.domain() != MemoryDomain::STACK || !nc::contains(proven, location)) continue;
        const std::size_t slotIndex = (location.addr() - convention.firstArgumentOffset()) / convention.argumentAlignment();
        if (location.addr() < convention.firstArgumentOffset() || slotIndex >= maxSlots) return;
        usedSlots.resize(std::max(usedSlots.size(), slotIndex + 1));
        usedSlots[slotIndex] = true;
    }
    if (usedSlots.empty()) return;

    auto isPassed = [&](const MemoryLocation &location) {
        return std::any_of(arguments.begin(), arguments.end(), [&](const MemoryLocation &argument) { return argument.overlaps(location); });
    };
    const bool isFull = std::any_of(convention.argumentGroups().begin(), convention.argumentGroups().end(),
        [&](const std::vector<MemoryLocation> &group) { return std::all_of(group.begin(), group.end(), isPassed); });

    // Numbers go to the stack after the last floating-point register.
    bool integers = false, floats = false;
    foreach (const auto *function, functions) {
        if (isFull) break;
        const auto &dataflow = *dataflows_.at(function);
        const auto &uses = *function2uses_.at(function);
        auto isConverted = [&](const Term *definition) {
            foreach (const auto &use, uses.getUses(definition)) {
                const auto *assignment = use.term()->statement() ? use.term()->statement()->asAssignment() : nullptr;
                const auto *source = assignment ? assignment->right() : nullptr;
                while (const auto *unary = source ? source->asUnaryOperator() : nullptr) {
                    if (unary->operatorKind() == UnaryOperator::FLOAT_FROM_SIGNED ||
                        unary->operatorKind() == UnaryOperator::FLOAT_FROM_UNSIGNED) return true;
                    source = unary->operand();
                }
            }
            return false;
        };
        foreach (const auto &termAndLocation, dataflow.term2location()) {
            const auto *term = termAndLocation.first;
            const auto &location = termAndLocation.second;
            if (!location || location.domain() != MemoryDomain::STACK || location.addr() < convention.firstArgumentOffset() ||
                !term->isRead() || !term->statement() || !dataflow.getDefinitions(term).empty()) continue;
            const auto *assignment = term->statement()->asAssignment();
            const auto &target = assignment ? dataflow.getMemoryLocation(assignment->left()) : MemoryLocation();
            const bool isFloat = convention.argumentGroups().size() > 1 && target &&
                architecture_->getRegisterClass(target) == arch::Architecture::FLOAT_REGISTER && !isConverted(assignment->left());
            (isFloat ? floats : integers) = true;
        }
    }

    auto add = [&](const MemoryLocation &location) {
        if (isPassed(location)) return;
        arguments.push_back(location);
        proven.push_back(location);
    };
    auto isLarge = [&](BitAddr offset) {
        return std::any_of(arguments.begin(), arguments.end(), [&](const MemoryLocation &argument) {
            return argument.domain() == MemoryDomain::STACK && argument.addr() == offset &&
                   argument.size() == 2 * convention.argumentAlignment();
        });
    };
    if (integers) {
        // The last register is skipped when a pair does not fit any more.
        const auto &group = convention.argumentGroups().front();
        const bool isSkipped = isLarge(convention.firstArgumentOffset());
        foreach (const auto &location, group) {
            if (!isSkipped || location != group.back()) add(location);
        }
    }
    if (floats) {
        foreach (const auto &location, convention.argumentGroups().back()) add(location);
    }
    for (std::size_t i = 0; i < usedSlots.size(); ++i) {
        if (usedSlots[i]) continue;
        const auto size = convention.argumentAlignment();
        const MemoryLocation ignored(MemoryDomain::STACK, convention.firstArgumentOffset() + i * size, size);
        // Large arguments have a larger alignment, too.
        if (i % 2 == 0 || !isLarge(ignored.endAddr())) add(ignored);
    }
}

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
    const auto known = id2knownFunction_.find(calleeId);
    const auto *knownFunction = known == id2knownFunction_.end() ? nullptr : &known->second;
    if ((jniCall && jniCall->complete) || (knownFunction && !knownFunction->variadic)) {
        const auto &knownArguments = knownFunction ? knownFunction->arguments : jniCall->arguments;
        auto &args = id2arguments_[calleeId];
        if (args == knownArguments) return false;
        args = knownArguments;
        return true;
    }

    const bool unknownBody = hasUnknownBody(calleeId);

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

    const bool variadic = knownFunction || variadic_.find(calleeId) != variadic_.end();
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

    if (knownFunction) {
        // Only look for the variable arguments.
        foreach (const auto &location, knownFunction->arguments) {
            placements.erase(convention->getArgumentLocationCovering(location));
        }
    }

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
        if (!unknownBody && !variadic && !jniCall) addIgnoredArguments(referrers.functions, *convention, arguments, proven);
        arguments = convention->sortArguments(std::move(arguments), proven, unknownBody ? 2 : -1);
    }

    if (knownFunction) arguments = knownFunction->arguments;

    foreach (auto &callAndLocations, extraArguments) {
        auto &callArguments = callAndLocations.second;
        callArguments.insert(callArguments.end(), arguments.begin(), arguments.end());
        if (variadic) {
            // A caller can pass its own argument on in the same register.
            foreach (const auto &group, convention->argumentGroups()) {
                const auto isFound = [&](const MemoryLocation &reg) {
                    return std::any_of(callArguments.begin(), callArguments.end(),
                                       [&](const MemoryLocation &location) { return location.overlaps(reg); });
                };
                auto last = group.size();
                while (last > 0 && !isFound(group[last - 1])) --last;
                for (std::size_t i = 0; i < last; ++i) {
                    if (!isFound(group[i]) && isPossibleArgument(callAndLocations.first, group[i])) {
                        callArguments.push_back(group[i]);
                    }
                }
            }
        }
        callArguments = convention->sortArguments(std::move(callArguments));
        callArguments.erase(
            std::remove_if(callArguments.begin(), callArguments.end(),
                [&](const MemoryLocation &location) {
                    return nc::contains(arguments, location);
                }),
            callArguments.end());
    }

    foreach (const auto *call, referrers.calls) {
        if (auto formatted = getFormattedArguments(call, calleeId)) extraArguments[call] = std::move(*formatted);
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

bool SignatureAnalyzer::addUsedReturnValue(const CalleeId &calleeId, const MemoryLocation &location) {
    auto &usedLocation = usedReturnValues_[calleeId];
    if (usedLocation.overlaps(location)) return false;
    usedLocation = location;

    std::vector<CalleeId> queue(1, calleeId);
    while (!queue.empty()) {
        const auto id = queue.back();
        queue.pop_back();
        foreach (const auto *function, nc::find(id2referrers_, id).functions) {
            const auto &dataflow = *dataflows_.at(function);
            foreach (const auto *ret, nc::find(function2returns_, function)) {
                foreach (const auto &locationAndTerm, hooks_.getReturnHook(ret)->speculativeReturnValueTerms()) {
                    if (!locationAndTerm.first.overlaps(location)) continue;
                    foreach (const auto &chunk, dataflow.getDefinitions(locationAndTerm.second).chunks()) {
                        foreach (const Term *definition, chunk.definitions()) {
                            const auto returnedId = nc::find(speculativeReturnValueTerm2calleeId_, definition);
                            if (returnedId && !usedReturnValues_[returnedId].overlaps(location)) {
                                usedReturnValues_[returnedId] = location;
                                queue.push_back(returnedId);
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}

bool SignatureAnalyzer::isLeftover(const Jump *jump, const MemoryLocation &location) {
    const auto *function = jump->basicBlock()->function();
    const auto &dataflow = *dataflows_.at(function);
    const auto &reads = function2entryValues_[function].reads();

    foreach (const auto &locationAndTerm, hooks_.getReturnHook(jump)->speculativeReturnValueTerms()) {
        if (!locationAndTerm.first.overlaps(location)) continue;

        const auto hasEntryValue = [&](const Term *term) {
            return std::any_of(reads.begin(), reads.end(), [&](const EntryValues::Read &read) {
                return read.first == term && read.second.overlaps(location);
            });
        };
        if (!hasEntryValue(locationAndTerm.second)) return false;
        foreach (const auto &chunk, dataflow.getDefinitions(locationAndTerm.second).chunks()) {
            foreach (const Term *definition, chunk.definitions()) {
                if (!nc::contains(speculativeReturnValueTerm2calleeId_, definition)) return false;
            }
        }

        // The function can return zero when the argument itself is zero.
        foreach (const auto *basicBlock, function->basicBlocks()) {
            const auto *check = basicBlock->getJump();
            if (!check || !check->condition()) continue;
            const auto *condition = check->condition();
            while (const auto *unary = condition->asUnaryOperator()) condition = unary->operand();
            const auto *comparison = condition->asBinaryOperator();
            if (comparison && comparison->operatorKind() == BinaryOperator::EQUAL &&
                hasEntryValue(comparison->left()) && comparison->right()->asConstant()) return false;
        }
        return true;
    }
    return false;
}

bool SignatureAnalyzer::isMovedAddress(const Jump *jump, const MemoryLocation &location) {
    const auto *function = jump->basicBlock()->function();
    const auto &dataflow = *dataflows_.at(function);
    auto &uses = *function2uses_.at(function);

    bool moved = false;
    foreach (const auto &locationAndTerm, hooks_.getReturnHook(jump)->speculativeReturnValueTerms()) {
        if (!locationAndTerm.first.overlaps(location)) continue;

        foreach (const auto &chunk, dataflow.getDefinitions(locationAndTerm.second).chunks()) {
            foreach (const Term *definition, chunk.definitions()) {
                const auto *statement = definition->statement();
                // The hooks define the arguments.
                if (!statement || !statement->instruction()) continue;

                const auto *assignment = statement->asAssignment();
                const auto *sum = assignment && assignment->left() == definition ? assignment->right()->asBinaryOperator() : nullptr;
                if (!sum || (sum->operatorKind() != BinaryOperator::ADD && sum->operatorKind() != BinaryOperator::SUB)) return false;
                if (dataflow.getMemoryLocation(sum->left()) != dataflow.getMemoryLocation(definition)) return false;
                if (!dataflow.getValue(sum->right())->abstractValue().isConcrete()) return false;

                // The same instruction must access the memory there.
                bool accessed = false;
                foreach (const auto *other, statement->basicBlock()->statements()) {
                    if (other->instruction() != statement->instruction() || other == statement) continue;
                    const auto *access = other->asAssignment();
                    if (!access) continue;
                    const auto *source = access->right();
                    while (const auto *unary = source->asUnaryOperator()) source = unary->operand();
                    accessed = accessed || source->asDereference() || access->left()->asDereference();
                }
                if (!accessed) return false;
                moved = moved || !uses.getUses(definition).empty();
            }
        }
    }
    return moved;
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
    const auto known = id2knownFunction_.find(calleeId);
    if (known != id2knownFunction_.end()) {
        auto location = known->second.returnValue;
        // Callers can copy the whole register that contains an int.
        foreach (auto call, nc::find(id2referrers_, calleeId).calls) {
            foreach (const auto &used, getUsedReturnValueLocations(call)) {
                if (location && used.covers(location)) location = used;
            }
        }
        const bool changed = id2returnValue_[calleeId] != location;
        id2returnValue_[calleeId] = location;
        return changed;
    }
    if (calleeId.entryAddress() && !jniMethods_.empty()) {
        const auto method = nc::find(jniMethods_, *calleeId.entryAddress());
        if (method && !method->returnKind().isNull()) {
            const auto location = ArmJni::getReturnValueLocation(*convention, method->returnKind());
            if (location || method->returnKind() == 'V') {
                bool changed = id2returnValue_[calleeId] != location;
                if (location && addUsedReturnValue(calleeId, location)) changed = true;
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


    const bool usedByCallers = !placements.empty();
    if (placements.empty()) {
        foreach (auto function, referrers.functions) {
            foreach (auto ret, nc::find(function2returns_, function)) {
                foreach (const auto &memoryLocation, getUnusedReturnValueLocations(ret)) {
                    if (isLeftover(ret, memoryLocation)) continue;
                    auto &placement = placements[convention->getReturnValueLocationCovering(memoryLocation)];
                    ++placement.votes;
                    placement.location = MemoryLocation::merge(placement.location, memoryLocation);
                }
            }
        }
    }

    // The compiler would have removed a number that nobody needs. An address
    // that moves over an array can stay in its register.
    if (!usedByCallers && placements.size() > 1) {
        for (auto it = placements.begin(); it != placements.end() && placements.size() > 1;) {
            bool moved = false, other = false;
            foreach (auto function, referrers.functions) {
                foreach (auto ret, nc::find(function2returns_, function)) {
                    (isMovedAddress(ret, it->second.location) ? moved : other) = true;
                }
            }
            it = moved && !other ? placements.erase(it) : std::next(it);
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
    const bool newlyUsed = usedByCallers && addUsedReturnValue(calleeId, returnValueLocation);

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

    // A function that only writes the lower half of the register returns int,
    // unless a caller shows something else.
    id2returnKind_.erase(calleeId);
    if (returnValueLocation.size() == 64 && !usedByCallers && !convention->returnValueExtensions().empty() &&
        returnValueLocation == convention->returnValueLocations().front()) {
        BitSize size = 0;
        QChar kind = QLatin1Char(LibraryFunctions::UNSIGNED);
        foreach (auto function, referrers.functions) {
            foreach (auto ret, nc::find(function2returns_, function)) {
                size = std::max(size, getReturnedSize(ret, returnValueLocation, true));
                const auto *term = hooks_.getReturnHook(ret)->speculativeReturnValueTerms().front().second;
                foreach (const auto &chunk, dataflows_.at(function)->getDefinitions(term).chunks()) {
                    foreach (const Term *definition, chunk.definitions()) {
                        const auto returned = id2knownFunction_.find(nc::find(speculativeReturnValueTerm2calleeId_, definition));
                        if (returned != id2knownFunction_.end() && returned->second.kinds[0] == QLatin1Char(LibraryFunctions::INT)) {
                            kind = QLatin1Char(LibraryFunctions::INT);
                        }
                    }
                }
            }
        }
        if (size != 0 && size <= 32) {
            returnValueLocation = returnValueLocation.resized(32);
            id2returnKind_[calleeId] = kind;
        }
    }

    auto &oldReturnValueLocation = id2returnValue_[calleeId];
    if (oldReturnValueLocation != returnValueLocation) {
        oldReturnValueLocation = returnValueLocation;
        return true;
    } else {
        return newlyUsed;
    }
}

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
        auto callArguments = nc::find(id2arguments_, calleeId);
        const auto &extraArguments = nc::find(call2extraArguments_, call);
        callArguments.insert(callArguments.end(), extraArguments.begin(), extraArguments.end());
        if (callArguments.empty()) {
            continue;
        }

        auto callHook = hooks_.getCallHook(call);
        auto fixer = StackOffsetFixer(callHook->stackPointer(), dataflow);
        auto &reachingDefinitions = dataflow.getDefinitions(callHook->snapshotStatement());

        const auto &provenArguments = nc::find(id2provenArguments_, calleeId);
        foreach (auto memoryLocation, callArguments) {
            // The format string tells which arguments the call has.
            const bool proven = nc::contains(provenArguments, memoryLocation) ||
                                (nc::contains(call2format_, call) && nc::contains(extraArguments, memoryLocation));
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

namespace {

bool isPartOf(const Term *term, const Term *whole) {
    if (term == whole) return true;
    bool result = false;
    whole->callOnChildren([&](const Term *child) { result = result || isPartOf(term, child); });
    return result;
}

} // anonymous namespace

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
                bool used = false, onlyAddress = dataflow.getValue(term)->isStackOffset(), stores = false;
                foreach (const auto &use, uses.getUses(term)) {
                    if (intersect(use.term(), use.location()) && !isDeadFlag(use.term(), uses)) {
                        used = true;
                        // The function can fill a structure and pass its address.
                        const auto *assignment = use.term()->statement()->asAssignment();
                        const auto *target = assignment ? assignment->left()->asDereference() : nullptr;
                        const bool isStore = target && isPartOf(use.term(), target->address());
                        stores = stores || isStore;
                        onlyAddress = onlyAddress && isStore;
                    }
                }
                if (!used || (onlyAddress && stores)) {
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
    const auto calleeId = getCalleeId(call, *dataflows_.at(function));
    const bool known = nc::contains(id2knownFunction_, calleeId);

    foreach (const auto &locationAndTerm, callHook->speculativeReturnValueTerms()) {
        MemoryLocation usedPart;

        foreach (const auto &use, uses.getUses(locationAndTerm.second)) {
            // A register can still have the result of the last call when a
            // function without a result returns. The body of the called
            // function is better evidence than a result that nobody uses.
            if (const auto returningId = nc::find(speculativeReturnValueTerm2calleeId_, use.term())) {
                if (!nc::find(usedReturnValues_, returningId).overlaps(use.location()) &&
                    (known || !hasUnknownBody(calleeId))) continue;
            }
            usedPart.merge(intersect(use.term(), use.location()));
        }
        // The result can be an argument of the next call. Only trust what the
        // next function certainly reads: other arguments are guesses that
        // come from results like this one.
        foreach (const auto &next, nc::find(returnValueTerm2nextCalls_, locationAndTerm.second)) {
            const auto nextId = getCalleeId(next.first, *dataflows_.at(function));
            const bool isCertain = nc::contains(id2knownFunction_, nextId) || getJniCall(nextId);
            const auto &proven = hasUnknownBody(nextId) ? std::vector<MemoryLocation>() : nc::find(id2provenArguments_, nextId);
            foreach (const auto &argument, nc::find(id2arguments_, nextId)) {
                if (isCertain || nc::contains(proven, argument)) usedPart.merge(MemoryLocation::intersect(argument, next.second));
            }
            if (nc::contains(call2format_, next.first)) {
                foreach (const auto &argument, nc::find(call2extraArguments_, next.first)) {
                    usedPart.merge(MemoryLocation::intersect(argument, next.second));
                }
            }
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
    if (!written.front()) return false;

    const auto &entryReads = function2entryValues_[function].reads();
    if (std::find(written.begin(), written.end(), false) == written.end()) {
        // There is no free register, except when the function moves the first
        // argument to another one. It only does this to prepare the result.
        const bool isFree = std::any_of(entryReads.begin(), entryReads.end(), [&](const EntryValues::Read &read) {
            const auto *assignment = read.first->statement() ? read.first->statement()->asAssignment() : nullptr;
            if (!assignment || assignment->right() != read.first || !read.second.overlaps(location)) return false;
            const auto &target = dataflow.getMemoryLocation(assignment->left());
            return std::any_of(convention->scratchRegisters().begin(), convention->scratchRegisters().end(),
                [&](const MemoryLocation &reg) { return reg.overlaps(target); });
        });
        if (!isFree) return false;
    }

    // A value computed from the first argument can stay in its register, and
    // an argument of a call has to be there.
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
 * Bits of a floating-point register are printed as a constant if they are known,
 * and the register is not live then. The instruction that reads it still uses it.
 * Compilers keep the constants of a loop in the first registers.
 */
bool isLiveTransfer(const Term *term, const dflow::Dataflow &dataflow, const liveness::Liveness &liveness) {
    const auto *assignment = term->statement() ? term->statement()->asAssignment() : nullptr;
    if (!assignment || !liveness.isLive(assignment->left())) return false;

    bool found = false;
    std::function<void(const Term *)> visit = [&](const Term *parent) {
        const auto *transfer = parent->asUnaryOperator();
        if (transfer && transfer->operatorKind() == UnaryOperator::FLOAT_TO_BITS && transfer->operand() == term) {
            found = dataflow.getValue(transfer)->abstractValue().isConcrete();
        }
        if (!found) parent->callOnChildren(visit);
    };
    visit(assignment->right());
    return found;
}

} // anonymous namespace

namespace {

/**
 * \return True if the term is a part of a floating-point calculation whose
 *         result replaces the given definition in the same register.
 */
bool isAccumulation(const Term *use, const Term *definition, const dflow::Dataflow &dataflow) {
    const auto *assignment = use->statement() ? use->statement()->asAssignment() : nullptr;
    if (!assignment || dataflow.getMemoryLocation(assignment->left()) != dataflow.getMemoryLocation(definition)) return false;

    const auto *source = assignment->right();
    while (const auto *unary = source->asUnaryOperator()) {
        if (unary->operatorKind() != UnaryOperator::FLOAT_TO_BITS && unary->operatorKind() != UnaryOperator::FLOAT_VALUE) break;
        source = unary->operand();
    }
    const auto *binary = source->asBinaryOperator();
    return binary && binary->operatorKind() >= BinaryOperator::FLOAT_ADD && binary->operatorKind() <= BinaryOperator::FLOAT_FMA;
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
                        // A sum in a loop is only used for the next sum.
                        if (isAccumulation(use.term(), definition, dataflow)) continue;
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

BitSize SignatureAnalyzer::getReturnedSize(const Jump *jump, const MemoryLocation &location, bool exact) {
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
                    } else if (constant && constant->value().value() <= 0xffffffff && !exact) {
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
    const auto known = id2knownFunction_.find(calleeId);
    if (known != id2knownFunction_.end()) {
        functionSignature->setKinds(known->second.kinds);
        if (known->second.variadic) functionSignature->setVariadic();
    } else if (nc::contains(id2returnKind_, calleeId)) {
        functionSignature->setKinds(QString(id2returnKind_[calleeId]));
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

        if (const auto *jniCall = getJniCall(calleeId)) {
            callSignature->setComment(jniCall->comment);
        }

        callSignature->arguments() = functionSignature->arguments();
        callSignature->setKinds(functionSignature->kinds());
        const auto format = call2format_.find(call);
        if (format != call2format_.end() &&
            nc::find(call2extraArguments_, call).size() == static_cast<std::size_t>(format->second.size())) {
            auto kinds = functionSignature->kinds();
            const auto named = static_cast<int>(functionSignature->arguments().size()) + 1;
            kinds = kinds.leftJustified(named, QLatin1Char(LibraryFunctions::UNKNOWN));
            callSignature->setKinds(kinds + format->second);
        }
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

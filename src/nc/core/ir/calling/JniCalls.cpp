/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "JniCalls.h"

#include <algorithm>
#include <climits>

#include <nc/common/CancellationToken.h>
#include <nc/common/Foreach.h>
#include <nc/common/Range.h>

#include <nc/core/image/Image.h>
#include <nc/core/image/Reader.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/CFG.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/dflow/Dataflow.h>
#include <nc/core/ir/dflow/Dataflows.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/dflow/Value.h>

#include "ArmJni.h"
#include "CallHook.h"
#include "Convention.h"
#include "Conventions.h"
#include "EntryValues.h"
#include "Hooks.h"
#include "ReturnHook.h"

namespace nc { namespace core { namespace ir { namespace calling {

namespace {

/**
 * A function in the table. The first letter of the signature is the kind of
 * the return value, the others are the kinds of the parameters after the
 * interface pointer: pointer or reference, Member, Int or smaller, J (long),
 * Float, Double, and a dot for a variable number of arguments.
 */
struct Entry {
    const char *name;
    const char *signature;
};

// JNI specification, chapters 4 and 5, in the order of <jni.h>. The first
// function follows four and three reserved entries, respectively.
const std::size_t firstEnvironmentEntry = 4, firstMachineEntry = 3;

const Entry environment[] = {
    {"GetVersion", "I"}, {"DefineClass", "LLLLI"}, {"FindClass", "LL"}, {"FromReflectedMethod", "ML"},
    {"FromReflectedField", "ML"}, {"ToReflectedMethod", "LLMI"}, {"GetSuperclass", "LL"}, {"IsAssignableFrom", "ILL"},
    {"ToReflectedField", "LLMI"}, {"Throw", "IL"}, {"ThrowNew", "ILL"}, {"ExceptionOccurred", "L"},
    {"ExceptionDescribe", "V"}, {"ExceptionClear", "V"}, {"FatalError", "VL"}, {"PushLocalFrame", "II"},
    {"PopLocalFrame", "LL"}, {"NewGlobalRef", "LL"}, {"DeleteGlobalRef", "VL"}, {"DeleteLocalRef", "VL"},
    {"IsSameObject", "ILL"}, {"NewLocalRef", "LL"}, {"EnsureLocalCapacity", "II"}, {"AllocObject", "LL"},
    {"NewObject", "LLM."}, {"NewObjectV", "LLML"}, {"NewObjectA", "LLML"}, {"GetObjectClass", "LL"},
    {"IsInstanceOf", "ILL"}, {"GetMethodID", "MLLL"}, {"CallObjectMethod", "LLM."}, {"CallObjectMethodV", "LLML"},
    {"CallObjectMethodA", "LLML"}, {"CallBooleanMethod", "ILM."}, {"CallBooleanMethodV", "ILML"},
    {"CallBooleanMethodA", "ILML"}, {"CallByteMethod", "ILM."}, {"CallByteMethodV", "ILML"},
    {"CallByteMethodA", "ILML"}, {"CallCharMethod", "ILM."}, {"CallCharMethodV", "ILML"}, {"CallCharMethodA", "ILML"},
    {"CallShortMethod", "ILM."}, {"CallShortMethodV", "ILML"}, {"CallShortMethodA", "ILML"},
    {"CallIntMethod", "ILM."}, {"CallIntMethodV", "ILML"}, {"CallIntMethodA", "ILML"}, {"CallLongMethod", "JLM."},
    {"CallLongMethodV", "JLML"}, {"CallLongMethodA", "JLML"}, {"CallFloatMethod", "FLM."},
    {"CallFloatMethodV", "FLML"}, {"CallFloatMethodA", "FLML"}, {"CallDoubleMethod", "DLM."},
    {"CallDoubleMethodV", "DLML"}, {"CallDoubleMethodA", "DLML"}, {"CallVoidMethod", "VLM."},
    {"CallVoidMethodV", "VLML"}, {"CallVoidMethodA", "VLML"}, {"CallNonvirtualObjectMethod", "LLLM."},
    {"CallNonvirtualObjectMethodV", "LLLML"}, {"CallNonvirtualObjectMethodA", "LLLML"},
    {"CallNonvirtualBooleanMethod", "ILLM."}, {"CallNonvirtualBooleanMethodV", "ILLML"},
    {"CallNonvirtualBooleanMethodA", "ILLML"}, {"CallNonvirtualByteMethod", "ILLM."},
    {"CallNonvirtualByteMethodV", "ILLML"}, {"CallNonvirtualByteMethodA", "ILLML"},
    {"CallNonvirtualCharMethod", "ILLM."}, {"CallNonvirtualCharMethodV", "ILLML"},
    {"CallNonvirtualCharMethodA", "ILLML"}, {"CallNonvirtualShortMethod", "ILLM."},
    {"CallNonvirtualShortMethodV", "ILLML"}, {"CallNonvirtualShortMethodA", "ILLML"},
    {"CallNonvirtualIntMethod", "ILLM."}, {"CallNonvirtualIntMethodV", "ILLML"},
    {"CallNonvirtualIntMethodA", "ILLML"}, {"CallNonvirtualLongMethod", "JLLM."},
    {"CallNonvirtualLongMethodV", "JLLML"}, {"CallNonvirtualLongMethodA", "JLLML"},
    {"CallNonvirtualFloatMethod", "FLLM."}, {"CallNonvirtualFloatMethodV", "FLLML"},
    {"CallNonvirtualFloatMethodA", "FLLML"}, {"CallNonvirtualDoubleMethod", "DLLM."},
    {"CallNonvirtualDoubleMethodV", "DLLML"}, {"CallNonvirtualDoubleMethodA", "DLLML"},
    {"CallNonvirtualVoidMethod", "VLLM."}, {"CallNonvirtualVoidMethodV", "VLLML"},
    {"CallNonvirtualVoidMethodA", "VLLML"}, {"GetFieldID", "MLLL"}, {"GetObjectField", "LLM"},
    {"GetBooleanField", "ILM"}, {"GetByteField", "ILM"}, {"GetCharField", "ILM"}, {"GetShortField", "ILM"},
    {"GetIntField", "ILM"}, {"GetLongField", "JLM"}, {"GetFloatField", "FLM"}, {"GetDoubleField", "DLM"},
    {"SetObjectField", "VLML"}, {"SetBooleanField", "VLMI"}, {"SetByteField", "VLMI"}, {"SetCharField", "VLMI"},
    {"SetShortField", "VLMI"}, {"SetIntField", "VLMI"}, {"SetLongField", "VLMJ"}, {"SetFloatField", "VLMF"},
    {"SetDoubleField", "VLMD"}, {"GetStaticMethodID", "MLLL"}, {"CallStaticObjectMethod", "LLM."},
    {"CallStaticObjectMethodV", "LLML"}, {"CallStaticObjectMethodA", "LLML"}, {"CallStaticBooleanMethod", "ILM."},
    {"CallStaticBooleanMethodV", "ILML"}, {"CallStaticBooleanMethodA", "ILML"}, {"CallStaticByteMethod", "ILM."},
    {"CallStaticByteMethodV", "ILML"}, {"CallStaticByteMethodA", "ILML"}, {"CallStaticCharMethod", "ILM."},
    {"CallStaticCharMethodV", "ILML"}, {"CallStaticCharMethodA", "ILML"}, {"CallStaticShortMethod", "ILM."},
    {"CallStaticShortMethodV", "ILML"}, {"CallStaticShortMethodA", "ILML"}, {"CallStaticIntMethod", "ILM."},
    {"CallStaticIntMethodV", "ILML"}, {"CallStaticIntMethodA", "ILML"}, {"CallStaticLongMethod", "JLM."},
    {"CallStaticLongMethodV", "JLML"}, {"CallStaticLongMethodA", "JLML"}, {"CallStaticFloatMethod", "FLM."},
    {"CallStaticFloatMethodV", "FLML"}, {"CallStaticFloatMethodA", "FLML"}, {"CallStaticDoubleMethod", "DLM."},
    {"CallStaticDoubleMethodV", "DLML"}, {"CallStaticDoubleMethodA", "DLML"}, {"CallStaticVoidMethod", "VLM."},
    {"CallStaticVoidMethodV", "VLML"}, {"CallStaticVoidMethodA", "VLML"}, {"GetStaticFieldID", "MLLL"},
    {"GetStaticObjectField", "LLM"}, {"GetStaticBooleanField", "ILM"}, {"GetStaticByteField", "ILM"},
    {"GetStaticCharField", "ILM"}, {"GetStaticShortField", "ILM"}, {"GetStaticIntField", "ILM"},
    {"GetStaticLongField", "JLM"}, {"GetStaticFloatField", "FLM"}, {"GetStaticDoubleField", "DLM"},
    {"SetStaticObjectField", "VLML"}, {"SetStaticBooleanField", "VLMI"}, {"SetStaticByteField", "VLMI"},
    {"SetStaticCharField", "VLMI"}, {"SetStaticShortField", "VLMI"}, {"SetStaticIntField", "VLMI"},
    {"SetStaticLongField", "VLMJ"}, {"SetStaticFloatField", "VLMF"}, {"SetStaticDoubleField", "VLMD"},
    {"NewString", "LLI"}, {"GetStringLength", "IL"}, {"GetStringChars", "LLL"}, {"ReleaseStringChars", "VLL"},
    {"NewStringUTF", "LL"}, {"GetStringUTFLength", "IL"}, {"GetStringUTFChars", "LLL"},
    {"ReleaseStringUTFChars", "VLL"}, {"GetArrayLength", "IL"}, {"NewObjectArray", "LILL"},
    {"GetObjectArrayElement", "LLI"}, {"SetObjectArrayElement", "VLIL"}, {"NewBooleanArray", "LI"},
    {"NewByteArray", "LI"}, {"NewCharArray", "LI"}, {"NewShortArray", "LI"}, {"NewIntArray", "LI"},
    {"NewLongArray", "LI"}, {"NewFloatArray", "LI"}, {"NewDoubleArray", "LI"}, {"GetBooleanArrayElements", "LLL"},
    {"GetByteArrayElements", "LLL"}, {"GetCharArrayElements", "LLL"}, {"GetShortArrayElements", "LLL"},
    {"GetIntArrayElements", "LLL"}, {"GetLongArrayElements", "LLL"}, {"GetFloatArrayElements", "LLL"},
    {"GetDoubleArrayElements", "LLL"}, {"ReleaseBooleanArrayElements", "VLLI"}, {"ReleaseByteArrayElements", "VLLI"},
    {"ReleaseCharArrayElements", "VLLI"}, {"ReleaseShortArrayElements", "VLLI"}, {"ReleaseIntArrayElements", "VLLI"},
    {"ReleaseLongArrayElements", "VLLI"}, {"ReleaseFloatArrayElements", "VLLI"},
    {"ReleaseDoubleArrayElements", "VLLI"}, {"GetBooleanArrayRegion", "VLIIL"}, {"GetByteArrayRegion", "VLIIL"},
    {"GetCharArrayRegion", "VLIIL"}, {"GetShortArrayRegion", "VLIIL"}, {"GetIntArrayRegion", "VLIIL"},
    {"GetLongArrayRegion", "VLIIL"}, {"GetFloatArrayRegion", "VLIIL"}, {"GetDoubleArrayRegion", "VLIIL"},
    {"SetBooleanArrayRegion", "VLIIL"}, {"SetByteArrayRegion", "VLIIL"}, {"SetCharArrayRegion", "VLIIL"},
    {"SetShortArrayRegion", "VLIIL"}, {"SetIntArrayRegion", "VLIIL"}, {"SetLongArrayRegion", "VLIIL"},
    {"SetFloatArrayRegion", "VLIIL"}, {"SetDoubleArrayRegion", "VLIIL"}, {"RegisterNatives", "ILLI"},
    {"UnregisterNatives", "IL"}, {"MonitorEnter", "IL"}, {"MonitorExit", "IL"}, {"GetJavaVM", "IL"},
    {"GetStringRegion", "VLIIL"}, {"GetStringUTFRegion", "VLIIL"}, {"GetPrimitiveArrayCritical", "LLL"},
    {"ReleasePrimitiveArrayCritical", "VLLI"}, {"GetStringCritical", "LLL"}, {"ReleaseStringCritical", "VLL"},
    {"NewWeakGlobalRef", "LL"}, {"DeleteWeakGlobalRef", "VL"}, {"ExceptionCheck", "I"},
    {"NewDirectByteBuffer", "LLJ"}, {"GetDirectBufferAddress", "LL"}, {"GetDirectBufferCapacity", "JL"},
    {"GetObjectRefType", "IL"}
};

const Entry machine[] = {
    {"DestroyJavaVM", "I"}, {"AttachCurrentThread", "ILL"}, {"DetachCurrentThread", "I"}, {"GetEnv", "ILI"},
    {"AttachCurrentThreadAsDaemon", "ILL"}
};

const Entry *getEntry(bool environment, ConstantValue index) {
    const auto first = environment ? firstEnvironmentEntry : firstMachineEntry;
    const auto count = environment ? sizeof(::nc::core::ir::calling::environment) / sizeof(Entry)
                                   : sizeof(machine) / sizeof(Entry);
    if (index < first || index - first >= count) return nullptr;
    return (environment ? ::nc::core::ir::calling::environment : machine) + (index - first);
}

bool isNamed(const Entry *entry, std::initializer_list<const char *> names) {
    return entry && std::any_of(names.begin(), names.end(),
                                [&](const char *name) { return QLatin1String(entry->name) == QLatin1String(name); });
}

bool isZero(const Term *term) {
    return term->asConstant() && term->asConstant()->value().value() == 0;
}

/**
 * Computes where the arguments are, according to AAPCS64 and the base variant
 * of AAPCS. JNI uses the latter for armeabi-v7a, too.
 */
bool getLayout(const Convention &convention, const QString &kinds, std::vector<MemoryLocation> &result) {
    const auto &groups = convention.argumentGroups();
    const auto &general = groups.front();
    const bool a64 = general.front().size() == 64;
    if (a64 && groups.size() < 2) return false;

    std::size_t integer = 1, vector = 0;
    BitAddr stack = convention.firstArgumentOffset();
    result.push_back(general.front());
    foreach (auto kind, kinds) {
        const bool floating = kind == 'F' || kind == 'D';
        const bool wide = kind == 'J' || kind == 'D';
        const BitSize size = wide || (a64 && (kind == 'L' || kind == 'M')) ? 64 : 32;
        if (a64 && floating && vector < groups[1].size()) {
            result.push_back(groups[1][vector++].resized(size));
        } else if (a64 && !floating && integer < general.size()) {
            result.push_back(general[integer++].resized(size));
        } else if (a64) {
            result.push_back(MemoryLocation(MemoryDomain::STACK, stack, size));
            stack += 64;
        } else {
            // Wide arguments take an even pair. After the first argument
            // on the stack, the remaining registers stay unused.
            if (wide && integer % 2) ++integer;
            if (integer + wide < general.size()) {
                result.push_back(general[integer].resized(size));
                integer += 1 + wide;
            } else {
                integer = general.size();
                if (wide && stack % 64) stack += 32;
                result.push_back(MemoryLocation(MemoryDomain::STACK, stack, size));
                stack += size;
            }
        }
    }
    return true;
}

} // anonymous namespace

void JniCalls::Value::merge(const Value &that) {
    if (kind == NOTHING) {
        *this = that;
    } else if (that.kind != NOTHING && *this != that) {
        *this = UNKNOWN;
    }
}

JniCalls::JniCalls(const image::Image *image, const dflow::Dataflows &dataflows, const Hooks &hooks,
                   const boost::unordered_map<const Function *, EntryValues> &entryValues):
    image_(image), dataflows_(dataflows), hooks_(hooks), entryValues_(entryValues)
{}

JniCalls::Value JniCalls::evaluate(const Term *term) {
    auto i = values_.find(term);
    if (i != values_.end()) return i->second;

    // A pointer that depends on its own table is not one of ours.
    if (!visiting_.insert(term).second) return Value::UNKNOWN;
    const auto result = run(std::vector<const Term *>(1, term), Value());
    visiting_.erase(term);
    return values_[term] = result;
}

JniCalls::Value JniCalls::run(std::vector<const Term *> worklist, Value result) {
    boost::unordered_set<const Term *> visited;
    while (!worklist.empty() && result.kind != Value::UNKNOWN) {
        const auto *term = worklist.back();
        worklist.pop_back();
        if (visited.insert(term).second) step(term, worklist, result);
    }
    return result;
}

void JniCalls::step(const Term *term, std::vector<const Term *> &worklist, Value &result) {
    if (isZero(term)) return;

    if (const auto *binary = term->asBinaryOperator()) {
        const bool sum = binary->operatorKind() == BinaryOperator::ADD;
        // A64 encodes MOV as ORR with XZR.
        if (sum || binary->operatorKind() == BinaryOperator::OR) {
            if (isZero(binary->left())) return worklist.push_back(binary->right());
            if (isZero(binary->right())) return worklist.push_back(binary->left());
        }
        if (sum && binary->right()->asConstant()) {
            auto base = evaluate(binary->left());
            if (base.kind == Value::ENVIRONMENT_TABLE || base.kind == Value::MACHINE_TABLE) {
                base.index += binary->right()->asConstant()->value().value();
                return result.merge(base);
            }
        }
        return result.merge(Value::UNKNOWN);
    }

    const auto *access = term->asMemoryLocationAccess();
    const auto *dereference = term->asDereference();
    if (!access && !dereference) return result.merge(Value::UNKNOWN);

    const auto *function = term->statement()->basicBlock()->function();
    const auto &dataflow = *dataflows_.at(function);
    if (const auto &location = dataflow.getMemoryLocation(term)) {
        const auto &definitions = dataflow.getDefinitions(term);
        if (!definitions.empty()) return addDefinitions(definitions, location, worklist, result);

        if (location.domain() == MemoryDomain::STACK) {
            // Without an initializer, only the callee writes to the variable.
            Value received;
            foreach (const auto &pointerAndEscape, dataflow.escapes()) {
                if (pointerAndEscape.second.offset * CHAR_BIT == location.addr()) {
                    received.merge(getReceivedValue(nc::find(pointer2call_, pointerAndEscape.first)));
                }
            }
            return result.merge(received.kind == Value::NOTHING ? Value(Value::UNKNOWN) : received);
        }
        if (location.domain() == MemoryDomain::MEMORY) {
            if (location.addr() % CHAR_BIT == 0) {
                const auto global = nc::find(globals_, location.addr() / CHAR_BIT);
                if (global.isUseful()) return result.merge(global);
            }
            return result.merge(Value::UNKNOWN);
        }
        if (access) return result.merge(getEntryValue(function, location));
    }
    if (!dereference) return result.merge(Value::UNKNOWN);

    const auto address = evaluate(dereference->address());
    const auto width = static_cast<ConstantValue>(term->size() / CHAR_BIT);
    switch (address.kind) {
        case Value::ENVIRONMENT:
            return result.merge(Value::ENVIRONMENT_TABLE);
        case Value::MACHINE:
            return result.merge(Value::MACHINE_TABLE);
        case Value::ENVIRONMENT_TABLE:
        case Value::MACHINE_TABLE:
            if (address.index % width == 0) {
                return result.merge(Value(address.kind == Value::ENVIRONMENT_TABLE ? Value::ENVIRONMENT_FUNCTION
                                                                                   : Value::MACHINE_FUNCTION,
                                          address.index / width));
            }
            break;
        default:
            break;
    }
    result.merge(Value::UNKNOWN);
}

void JniCalls::addDefinitions(const dflow::ReachingDefinitions &definitions, const MemoryLocation &location,
                              std::vector<const Term *> &worklist, Value &result) {
    // Only exact copies of a whole pointer count.
    if (definitions.chunks().size() != 1 || definitions.chunks().front().location() != location) {
        return result.merge(Value::UNKNOWN);
    }
    foreach (const auto *definition, definitions.chunks().front().definitions()) {
        if (!definition->isWrite()) {
            result.merge(getReceivedValue(nc::find(pointer2call_, definition)));
        } else if (const auto *call = nc::find(returnValue2call_, definition)) {
            result.merge(getReturnValue(call));
        } else if (definition->source() && definition->size() == location.size()) {
            worklist.push_back(definition->source());
        } else {
            result.merge(Value::UNKNOWN);
        }
    }
}

JniCalls::Value JniCalls::getEntryValue(const Function *function, const MemoryLocation &location) const {
    const auto id = getCalleeId(function);
    const auto *convention = hooks_.conventions().getConvention(id);
    if (!convention || convention->argumentGroups().empty() || !id.entryAddress()) return Value::UNKNOWN;

    const auto &general = convention->argumentGroups().front();
    const auto i = std::find(general.begin(), general.end(), location) - general.begin();
    if (i == static_cast<std::ptrdiff_t>(general.size())) return Value::UNKNOWN;

    const auto key = std::make_pair(*id.entryAddress(), static_cast<int>(i));
    auto result = nc::find(fixed_, key);
    if (!result.isUseful()) result = nc::find(parameters_, key);
    return result.isUseful() ? result : Value(Value::PARAMETER, i);
}

JniCalls::Value JniCalls::getArgument(const Call *call, std::size_t index) {
    const auto *function = call->basicBlock()->function();
    const auto &dataflow = *dataflows_.at(function);
    const auto *hook = hooks_.getCallHook(call);
    const auto *convention = hooks_.conventions().getConvention(getCalleeId(call, dataflow));
    if (!hook || !hook->snapshotStatement() || !convention || convention->argumentGroups().empty() ||
        index >= convention->argumentGroups().front().size()) return Value::UNKNOWN;

    const auto &location = convention->argumentGroups().front()[index];
    auto entryValues = entryValues_.find(function);
    if (entryValues != entryValues_.end() && !entryValues->second.isAvailable(call, location)) return Value::UNKNOWN;

    const auto definitions = dataflow.getDefinitions(hook->snapshotStatement()).projected(location);
    if (definitions.empty()) return getEntryValue(function, location);

    std::vector<const Term *> worklist;
    Value result;
    addDefinitions(definitions, location, worklist, result);
    return run(std::move(worklist), result);
}

JniCalls::Value JniCalls::getReturnValue(const Call *call) {
    const auto function = resolve(call);
    if (function.kind == Value::ENVIRONMENT_FUNCTION) {
        const auto *entry = getEntry(true, function.index);
        const bool member = isNamed(entry, {"GetMethodID", "GetStaticMethodID", "GetFieldID", "GetStaticFieldID"});
        return member ? Value(Value::MEMBER, 0, call) : Value(Value::UNKNOWN);
    }
    const auto id = getCalleeId(call, *dataflows_.at(call->basicBlock()->function()));
    const auto result = id.entryAddress() ? nc::find(returns_, *id.entryAddress()) : Value();
    return result.isUseful() ? result : Value(Value::UNKNOWN);
}

JniCalls::Value JniCalls::getReceivedValue(const Call *call) {
    // Other callees can replace the value, but not the type of the variable.
    if (!call) return Value::NOTHING;
    const auto function = resolve(call);
    if (function.kind == Value::MACHINE_FUNCTION) {
        const auto *entry = getEntry(false, function.index);
        if (isNamed(entry, {"GetEnv", "AttachCurrentThread", "AttachCurrentThreadAsDaemon"})) return Value::ENVIRONMENT;
    } else if (function.kind == Value::ENVIRONMENT_FUNCTION) {
        if (isNamed(getEntry(true, function.index), {"GetJavaVM"})) return Value::MACHINE;
    }
    return Value::NOTHING;
}

bool JniCalls::isAfterOpaqueCode(const Call *call) {
    // Such code can change registers without a trace in the dataflow.
    const auto *function = call->basicBlock()->function();
    auto i = opaque_.find(function);
    if (i == opaque_.end()) {
        i = opaque_.emplace(function, boost::unordered_set<const Statement *>()).first;
        std::vector<const BasicBlock *> worklist;
        const CFG cfg(function->basicBlocks());
        boost::unordered_set<const BasicBlock *> visited;
        foreach (const auto *basicBlock, function->basicBlocks()) {
            bool opaque = false;
            foreach (const auto *statement, basicBlock->statements()) {
                if (const auto *assembly = statement->as<InlineAssembly>()) {
                    opaque = opaque || assembly->role() == InlineAssembly::Role::Opaque;
                } else if (opaque && statement->asCall()) {
                    i->second.insert(statement);
                }
            }
            if (opaque) {
                const auto &successors = cfg.getSuccessors(basicBlock);
                worklist.insert(worklist.end(), successors.begin(), successors.end());
            }
        }
        while (!worklist.empty()) {
            const auto *basicBlock = worklist.back();
            worklist.pop_back();
            if (!visited.insert(basicBlock).second) continue;
            foreach (const auto *statement, basicBlock->statements()) {
                if (statement->asCall()) i->second.insert(statement);
            }
            const auto &successors = cfg.getSuccessors(basicBlock);
            worklist.insert(worklist.end(), successors.begin(), successors.end());
        }
    }
    return nc::contains(i->second, static_cast<const Statement *>(call));
}

JniCalls::Value JniCalls::resolve(const Call *call) {
    auto i = functions_.find(call);
    if (i != functions_.end()) return i->second;
    functions_[call] = Value::UNKNOWN; // A call cannot yield its own function.

    auto function = evaluate(call->target());
    const bool environment = function.kind == Value::ENVIRONMENT_FUNCTION;
    // The interface pointer is always the first argument as well.
    if ((!environment && function.kind != Value::MACHINE_FUNCTION) || !getEntry(environment, function.index) ||
        getArgument(call, 0).kind != (environment ? Value::ENVIRONMENT : Value::MACHINE) || isAfterOpaqueCode(call)) {
        function = Value::UNKNOWN;
    }
    return functions_[call] = function;
}

boost::optional<ByteAddr> JniCalls::getAddress(const Call *call, std::size_t index) {
    const auto &dataflow = *dataflows_.at(call->basicBlock()->function());
    const auto *convention = hooks_.conventions().getConvention(getCalleeId(call, dataflow));
    const auto &location = convention->argumentGroups().front()[index];
    const auto definitions = dataflow.getDefinitions(hooks_.getCallHook(call)->snapshotStatement()).projected(location);
    if (definitions.chunks().size() != 1 || definitions.chunks().front().location() != location ||
        definitions.chunks().front().definitions().size() != 1) return boost::none;

    const auto &value = dataflow.getValue(definitions.chunks().front().definitions().front())->abstractValue();
    if (!value.isConcrete()) return boost::none;
    return static_cast<ByteAddr>(value.asConcrete().value());
}

QString JniCalls::getString(const Call *call, std::size_t index) {
    const auto address = getAddress(call, index);
    if (!image_ || !address) return QString();

    const auto result = image::Reader(image_).readAsciizString(*address, 1024);
    // The text becomes a part of a comment.
    const bool valid = std::all_of(result.begin(), result.end(), [](QChar c) {
        return c.isLetterOrNumber() || QStringLiteral("_$<>()[;/-").contains(c);
    });
    return valid ? result : QString();
}

JniCalls::TableCall JniCalls::describe(const Call *call, const Value &function) {
    const bool environment = function.kind == Value::ENVIRONMENT_FUNCTION;
    const auto *entry = getEntry(environment, function.index);
    const auto &convention = *hooks_.conventions().getConvention(
        getCalleeId(call, *dataflows_.at(call->basicBlock()->function())));

    TableCall result;
    result.comment = QStringLiteral("%1[%2] %3").arg(environment ? "JNIEnv" : "JavaVM").arg(function.index)
        .arg(QLatin1String(entry->name));
    const auto returnKind = QLatin1Char(entry->signature[0]);
    result.returnsValue = returnKind != 'V';
    result.returnValue = ArmJni::getReturnValueLocation(convention, returnKind);

    QString kinds = QLatin1String(entry->signature + 1), member, type;
    const int index = kinds.indexOf('M');
    if (index >= 0) {
        const auto value = getArgument(call, index + 1);
        if (value.kind == Value::MEMBER) {
            member = getString(value.origin, 2);
            type = getString(value.origin, 3);
            const bool method = type.startsWith('(');
            if (!member.isEmpty() && !type.isEmpty()) {
                result.comment += QStringLiteral(" %1%2%3").arg(member).arg(method ? "" : ":").arg(type);
            }
        }
    }
    result.complete = !kinds.endsWith('.');
    if (!result.complete) {
        kinds.chop(1);
        QString parameters;
        if (type.startsWith('(') && ArmJni::parseParameters(type.mid(1, type.indexOf(')') - 1), parameters)) {
            // C promotes small integers and floats.
            foreach (auto kind, parameters) {
                kinds += kind == 'L' || kind == 'J' ? kind : kind == 'F' || kind == 'D' ? QChar('D') : QChar('I');
            }
            result.complete = true;
        }
    }
    if (!getLayout(convention, kinds, result.arguments)) {
        result.arguments.clear();
        result.complete = false;
    }
    return result;
}

boost::unordered_map<const Call *, JniCalls::TableCall> JniCalls::analyze(const CancellationToken &canceled) {
    boost::unordered_map<const Call *, TableCall> result;
    if (fixed_.empty()) return result;

    struct DirectCall {
        const Call *call;
        ByteAddr callee;
        std::size_t arguments;
    };
    std::vector<const Call *> indirectCalls;
    std::vector<DirectCall> directCalls;
    std::vector<std::pair<ByteAddr, const Term *>> stores;
    std::vector<std::pair<ByteAddr, const Term *>> returnTerms;

    boost::unordered_set<ByteAddr> entries;
    foreach (const auto &functionAndDataflow, dataflows_) {
        const auto id = getCalleeId(functionAndDataflow.first);
        if (id.entryAddress()) entries.insert(*id.entryAddress());
    }
    foreach (const auto &functionAndDataflow, dataflows_) {
        const auto *function = functionAndDataflow.first;
        const auto &dataflow = *functionAndDataflow.second;
        const auto functionId = getCalleeId(function);
        foreach (const auto *basicBlock, function->basicBlocks()) {
            const Call *lastCall = nullptr;
            foreach (const auto *statement, basicBlock->statements()) {
                if (const auto *call = statement->asCall()) {
                    lastCall = nullptr;
                    const auto id = getCalleeId(call, dataflow);
                    const auto *convention = hooks_.conventions().getConvention(id);
                    if (!convention || convention->argumentGroups().empty() || !hooks_.getCallHook(call)) continue;
                    const auto &general = convention->argumentGroups().front();
                    if (general.size() < 4 || (general.front().size() != 32 && general.front().size() != 64)) continue;
                    lastCall = call;
                    if (!id.entryAddress()) {
                        indirectCalls.push_back(call);
                    } else if (nc::contains(entries, *id.entryAddress())) {
                        directCalls.push_back(DirectCall{call, *id.entryAddress(), general.size()});
                    }
                    foreach (const auto &locationAndTerm, hooks_.getCallHook(call)->speculativeReturnValueTerms()) {
                        if (locationAndTerm.first == general.front()) returnValue2call_[locationAndTerm.second] = call;
                    }
                } else if (const auto *touch = statement->asTouch()) {
                    // The hook of a call follows it. All pointers that a
                    // function of the interface fills in are second arguments.
                    if (lastCall && touch->accessType() == Term::MAY_WRITE) {
                        const auto id = getCalleeId(lastCall, dataflow);
                        const auto &general = hooks_.conventions().getConvention(id)->argumentGroups().front();
                        const auto &location = dataflow.getMemoryLocation(touch->term());
                        if (location == general[1]) pointer2call_[touch->term()] = lastCall;
                    }
                } else if (const auto *assignment = statement->asAssignment()) {
                    const auto &location = dataflow.getMemoryLocation(assignment->left());
                    if (assignment->left()->asDereference() && location && location.domain() == MemoryDomain::MEMORY &&
                        location.addr() % CHAR_BIT == 0) {
                        stores.push_back(std::make_pair(location.addr() / CHAR_BIT, assignment->right()));
                    }
                } else if (const auto *jump = statement->asJump()) {
                    const auto *convention = hooks_.conventions().getConvention(functionId);
                    const auto *hook = dflow::isReturn(jump, dataflow) ? hooks_.getReturnHook(jump) : nullptr;
                    if (!functionId.entryAddress() || !hook || !convention || convention->argumentGroups().empty()) {
                        continue;
                    }
                    foreach (const auto &locationAndTerm, hook->speculativeReturnValueTerms()) {
                        if (locationAndTerm.first == convention->argumentGroups().front().front()) {
                            returnTerms.push_back(std::make_pair(*functionId.entryAddress(), locationAndTerm.second));
                        }
                    }
                }
            }
        }
    }

    // Every round can only learn more pointers.
    for (int round = 0; round < 12; ++round) {
        canceled.poll();
        values_.clear();
        functions_.clear();

        Parameters parameters;
        foreach (const auto &directCall, directCalls) {
            const auto caller = getCalleeId(directCall.call->basicBlock()->function());
            for (std::size_t i = 0; i < directCall.arguments; ++i) {
                auto value = getArgument(directCall.call, i);
                // Recursion passes the same pointer on.
                if (value == Value(Value::PARAMETER, i) && caller.entryAddress() &&
                    *caller.entryAddress() == directCall.callee) continue;
                if (!value.isUseful()) value = value.kind == Value::NOTHING ? Value() : Value(Value::UNKNOWN);
                parameters[std::make_pair(directCall.callee, static_cast<int>(i))].merge(value);
            }
        }
        std::map<ByteAddr, Value> globals, returns;
        foreach (const auto &store, stores) {
            globals[store.first].merge(evaluate(store.second));
        }
        foreach (const auto *call, indirectCalls) {
            // An interface function can also write to a global variable.
            const auto received = getReceivedValue(call);
            if (received.kind == Value::NOTHING) continue;
            if (const auto address = getAddress(call, 1)) globals[*address].merge(received);
        }
        foreach (const auto &addressAndTerm, returnTerms) {
            returns[addressAndTerm.first].merge(evaluate(addressAndTerm.second));
        }

        const bool changed = parameters != parameters_ || globals != globals_ || returns != returns_;
        parameters_ = std::move(parameters);
        globals_ = std::move(globals);
        returns_ = std::move(returns);
        if (!changed) break;
    }

    values_.clear();
    functions_.clear();
    foreach (const auto *call, indirectCalls) {
        const auto function = resolve(call);
        if (function.kind != Value::UNKNOWN) result.emplace(call, describe(call, function));
    }
    return result;
}

}}}} // namespace nc::core::ir::calling

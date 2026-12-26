/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <vector>

#include <QCoreApplication>

#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <nc/common/CancellationToken.h>
#include <nc/common/LogToken.h>

#include <nc/core/ir/MemoryLocation.h>

#include "ArmJni.h"
#include "JniCalls.h"
#include "EntryValues.h"
#include "CalleeId.h"

namespace nc {

namespace core {

namespace arch {
    class Architecture;
}

namespace ir {

class Call;
class Functions;
class Jump;
class Term;

namespace dflow {
    class Dataflows;
    class Uses;
}

namespace liveness {
    class Livenesses;
}

namespace calling {

class FunctionSignature;
class Hooks;
class Signatures;
class ReturnHook;

/**
 * This class reconstructs signatures of functions.
 */
class SignatureAnalyzer {
    Q_DECLARE_TR_FUNCTIONS(SignatureAnalyzer)

    Signatures &signatures_;
    const dflow::Dataflows &dataflows_;
    const Hooks &hooks_;
    const liveness::Livenesses &livenesses_;
    const CancellationToken &canceled_;
    const LogToken &log_;
    const arch::Architecture *architecture_;

    struct Referrers {
        std::vector<const Function *> functions;
        std::vector<const Call *> calls;
        std::vector<const Jump *> returns;
    };

    /** Mapping from a callee id to the functions, calls, and returns with this id. */
    boost::unordered_map<CalleeId, Referrers> id2referrers_;

    /** All callee ids. A callee precedes its callers whenever possible. */
    std::vector<CalleeId> calleeIds_;

    /** Mapping from a function to the list of calls in it.*/
    boost::unordered_map<const Function *, std::vector<const Call *>> function2calls_;

    /** Mapping from a function to the list of returns in it.*/
    boost::unordered_map<const Function *, std::vector<const Jump *>> function2returns_;

    /** Mapping of terms that represent potential return values in the hooks to callee ids. */
    boost::unordered_map<const Term *, CalleeId> speculativeReturnValueTerm2calleeId_;

    /** Mapping from the terms for the other result registers in a hook to the term for the first one. */
    boost::unordered_map<const Term *, const Term *> extensionTerm2returnValueTerm_;

    /** Mapping from a potential return value to the calls it can reach as an argument. */
    boost::unordered_map<const Term *, std::vector<std::pair<const Call *, MemoryLocation>>> returnValueTerm2nextCalls_;

    /** Mapping from a function to the term use information for this function. */
    boost::unordered_map<const Function *, std::unique_ptr<dflow::Uses>> function2uses_;

    /** Mapping from a function to the places where argument registers keep their values from the entry. */
    boost::unordered_map<const Function *, EntryValues> function2entryValues_;

    /** Mapping from a variadic function to the registers it only saves for va_arg. */
    boost::unordered_map<const Function *, std::vector<MemoryLocation>> function2savedRegisters_;

    /** Mapping from a callee id to those of its formal arguments that the function certainly reads. */
    boost::unordered_map<CalleeId, std::vector<MemoryLocation>> id2provenArguments_;

    /** Callees that accept a variable number of arguments. */
    boost::unordered_set<CalleeId> variadic_;

    /** Numbers of named arguments of a variadic function. */
    struct NamedArguments {
        std::size_t general; ///< Those passed in general-purpose registers.
        std::size_t floating; ///< Those passed in floating-point registers.
        bool known; ///< The function is known by its name, not by its code.
    };

    /** A function with a known prototype. */
    struct KnownFunction {
        QString kinds; ///< Kinds of the return value and the named arguments. See LibraryFunctions.
        std::vector<MemoryLocation> arguments; ///< Locations of the named arguments.
        MemoryLocation returnValue; ///< Location of the return value. Invalid if there is none.
        bool variadic; ///< The function accepts more arguments.
    };

    /** Mapping from the id of a library function to its prototype. */
    boost::unordered_map<CalleeId, KnownFunction> id2knownFunction_;

    /** Mapping from a variadic callee to the numbers of its named arguments. */
    boost::unordered_map<CalleeId, NamedArguments> id2namedArguments_;

    /** Mapping from a call with a format string to the kinds of its variable arguments. */
    boost::unordered_map<const Call *, QString> call2format_;

    /** Mapping from a callee id to the list of its formal arguments. */
    boost::unordered_map<CalleeId, std::vector<MemoryLocation>> id2arguments_;

    void addArmJniMethod(ByteAddr address, const ArmJni &method);

    /** Validated ARM JNI exports. A conflicting alias disables the hint. */
    boost::unordered_map<ByteAddr, boost::optional<ArmJni>> jniMethods_;

    /** Functions whose first argument is a JavaVM pointer. */
    std::vector<ByteAddr> jniMachineUsers_;

    /** Functions of C++ wrappers whose first argument is a JNIEnv pointer. */
    std::vector<ByteAddr> jniEnvironmentUsers_;

    /** JNIEnv and JavaVM calls proven at individual indirect call sites. */
    boost::unordered_map<const Call *, JniCalls::TableCall> jniCalls_;

    /** Mapping from a call to the list of factual arguments not included into the list of
     *  formal arguments of the respective callee id. */
    boost::unordered_map<const Call *, std::vector<MemoryLocation>> call2extraArguments_;

    /** Mapping from a callee id to the estimated return value location. */
    boost::unordered_map<CalleeId, MemoryLocation> id2returnValue_;

    /**
     * Kinds of the results that seem to be narrower than the register. If a
     * function clears the rest of the register, it can also return a wide
     * unsigned number. Only an unsigned result has the right value in both cases.
     */
    boost::unordered_map<CalleeId, QChar> id2returnKind_;

    /** Results that a caller uses, and does not only pass on by its own return. */
    boost::unordered_map<CalleeId, MemoryLocation> usedReturnValues_;

public:
    /**
     * Constructor.
     *
     * \param signatures An object where to store reconstructed signatures.
     * \param dataflows Dataflows.
     * \param hooks Hooks manager.
     * \param livenesses Livenesses.
     * \param canceled Cancellation token.
     * \param log Log token.
     */
    SignatureAnalyzer(Signatures &signatures, const dflow::Dataflows &dataflows, const Hooks &hooks,
                      const liveness::Livenesses &livenesses, const CancellationToken &canceled, const LogToken &log);

    /**
     * Destructor.
     */
    ~SignatureAnalyzer();

    void addArmJniSymbol(const image::Symbol *symbol);

    /**
     * Adds a function that the program registers as a native method.
     *
     * \param[in] address      Address of the function.
     * \param[in] descriptor   Descriptor of the Java method.
     */
    void addArmJniMethod(ByteAddr address, const QString &descriptor);

    /**
     * Reconstructs all signatures.
     *
     * \param[in] image Image to read constant strings from. Can be nullptr.
     */
    void analyze(const image::Image *image = nullptr);

private:
    /**
     * Precomputes various useful mappings.
     */
    void computeMappings();

    /**
     * Resolves calls through the function tables of JNIEnv and JavaVM.
     *
     * \param[in] image Image to read constant strings from. Can be nullptr.
     */
    void computeJniCalls(const image::Image *image);

    /**
     * \param[in] calleeId Valid callee id.
     *
     * \return JNI function that all the calls with this id call, or nullptr.
     */
    const JniCalls::TableCall *getJniCall(const CalleeId &calleeId) const;

    /**
     * Computes the order in which signatures are reconstructed.
     */
    void computeOrder();

    /**
     * Precomputes uses information.
     */
    void computeUses();

    /**
     * Computes locations of arguments for all functions.
     */
    void computeArgumentsAndReturnValues();

    /**
     * Recomputes arguments of the function with the given callee id
     * by looking at the function's body and calls to it.
     *
     * \param[in] calleeId Valid callee id.
     *
     * \return True if the arguments have changed, false otherwise.
     */
    bool computeArguments(const CalleeId &calleeId);

    /**
     * Recomputes the return value of the function with the given callee id
     * by looking at the call and return sites.
     *
     * \param[in] calleeId Valid callee id.
     *
     * \return True if the return value has changed, false otherwise.
     */
    bool computeReturnValue(const CalleeId &calleeId);

    /**
     * Finds argument registers that the function only saves to its stack frame
     * without reading them back. This is how variadic functions begin.
     *
     * \param[in] function      Valid pointer to a function.
     * \param[in] convention    Calling convention of the function.
     *
     * \return The saved registers, or an empty list if the function is not variadic.
     */
    std::vector<MemoryLocation> getSavedRegisters(const Function *function, const Convention &convention);

    /**
     * Finds argument registers that a function stores only because it saves
     * the state of the processor. Every program that can throw an exception
     * has such a function.
     *
     * \param[in] function      Valid pointer to a function.
     * \param[in] convention    Calling convention of the function.
     *
     * \return The saved registers, or an empty list if this is an ordinary function.
     */
    std::vector<MemoryLocation> getSavedState(const Function *function, const Convention &convention);

    /**
     * Remembers that callers use the result of a function. The results of
     * other functions that it returns are then used too.
     *
     * \param calleeId  Valid callee id.
     * \param location  Location of the return value.
     *
     * \return True if this was not known before.
     */
    bool addUsedReturnValue(const CalleeId &calleeId, const MemoryLocation &location);

    /**
     * \param jump      Valid pointer to a return.
     * \param location  Location of a potential return value.
     *
     * \return True if the register only has leftovers at the return: the
     *         argument on one path, and results of ignored calls on others.
     */
    bool isLeftover(const Jump *jump, const MemoryLocation &location);

    /**
     * \param[in] jump Valid pointer to a return.
     * \param[in] location Valid memory location of a possible return value.
     *
     * \return True if the location only has an address there that the function
     *         moves over an array, as the instructions with write-back do.
     */
    bool isMovedAddress(const Jump *jump, const MemoryLocation &location);

    /**
     * \param calleeId Valid callee id.
     *
     * \return True if there is no function with this id, or only an import stub.
     */
    bool hasUnknownBody(const CalleeId &calleeId) const;

    /**
     * Finds calls of functions with known prototypes.
     *
     * \param image Pointer to the image with the names of functions. Can be NULL.
     */
    void computeKnownFunctions(const image::Image *image);

    /**
     * Finds calls with constant format strings.
     *
     * \param image Pointer to the image with the names of functions and the strings. Can be NULL.
     */
    void computeFormats(const image::Image *image);

    /**
     * \param call          Valid pointer to a call with a format string.
     * \param calleeId      Id of the called function.
     *
     * \return Locations of the variable arguments in the order of the format
     *         string, or nothing if the call does not set all of them.
     */
    boost::optional<std::vector<MemoryLocation>> getFormattedArguments(const Call *call, const CalleeId &calleeId);

    /**
     * \param[in] term Valid pointer to a term that reads memory.
     * \param[in] uses Uses of the terms of the function.
     *
     * \return True if the term is loaded to a place that nobody reads. POP
     *         with an arbitrary register is the shortest way to free stack space.
     */
    bool isUnusedLoad(const Term *term, const dflow::Uses &uses);

    /**
     * \param[in] function Valid pointer to a function.
     *
     * \return Memory locations in the function that are read in the function,
     *         but whose value is not defined before it is read. The flag is
     *         false if only a guess about a call shows the read.
     */
    std::vector<std::pair<MemoryLocation, bool>> getUndefinedUses(const Function *function);

    /**
     * Adds the parameters that a function ignores before one on the stack.
     * The first arguments are in registers, so all of these must be in use.
     *
     * \param[in] functions Functions with the same address.
     * \param[in] convention Calling convention of the functions.
     * \param[in,out] arguments Memory locations of the arguments.
     * \param[in,out] proven Those of the arguments that certainly exist.
     */
    void addIgnoredArguments(const std::vector<const Function *> &functions, const Convention &convention,
                             std::vector<MemoryLocation> &arguments, std::vector<MemoryLocation> &proven);

    /**
     * \param[in] call     Valid pointer to a call.
     * \param[in] location Location of an argument register.
     *
     * \return True if the register can contain an argument of the call: either
     *         an argument of the calling function, or a value computed by it.
     */
    bool isPossibleArgument(const Call *call, const MemoryLocation &location);

    /**
     * \param[in] call Valid pointer to a call statement.
     *
     * \return Memory locations that are defined before the call, but never used.
     *         Stack offsets are fixed up in accordance to the reaching stack pointer value.
     */
    std::vector<MemoryLocation> getUnusedDefines(const Call *call);

    /**
     * \param[in] call Valid pointer to a call statement.
     *
     * \return List of memory locations within the locations where the
     *         return value can be passed, which are read after the call.
     */
    std::vector<MemoryLocation> getUsedReturnValueLocations(const Call *call);

    /**
     * \param[in] jump Valid pointer to a return jump.
     *
     * \return List of memory locations within the locations where the
     *         return value can be passed, which are written before the
     *         return and never read.
     */
    std::vector<MemoryLocation> getUnusedReturnValueLocations(const Jump *jump);

    /**
     * \param[in] jump      Valid pointer to a return jump.
     * \param[in] location  Lowest bits of a register with the return value.
     * \param[in] exact     Whether zero that is written to the whole register is a wide value.
     *
     * \return Number of bits that the function computes for this register.
     */
    BitSize getReturnedSize(const Jump *jump, const MemoryLocation &location, bool exact = false);

    /**
     * \param[in] function   Valid pointer to a function.
     * \param[in] definition Valid pointer to a term that writes to the return register.
     * \param[in] location   Memory location of the return register.
     *
     * \return True if the function prepares its result there. Otherwise, a
     *         compiler would have used another register, because some are free.
     */
    bool isPreparedResult(const Function *function, const Term *definition, const MemoryLocation &location);

    /**
     * \param definition    Write to the register after the first return value location.
     * \param lower         The first return value location.
     * \param dataflow      Dataflow information of the function.
     * \param uses          Uses of terms in the function.
     *
     * \return True if the otherwise unused value is a part of the return value.
     */
    bool isUpperHalf(const Term *definition, const MemoryLocation &lower, const dflow::Dataflow &dataflow,
                     const dflow::Uses &uses);

    /**
     * \param term Valid pointer to a term.
     * \param memoryLocation Valid memory location.
     *
     * \return memoryLocation, if term is not a speculative return term.
     *         If it is, then the intersection of the currently assumed return
     *         value location and memoryLocation is returned.
     */
    MemoryLocation intersect(const Term *term, const MemoryLocation &memoryLocation);

    /**
     * Computes and sets signatures for all callee ids.
     */
    void computeSignatures();

    /**
     * Reconstructs the signatures of the functions and calls
     * with the given callee id.
     *
     * \param calleeId Valid callee id.
     */
    void computeSignatures(const CalleeId &calleeId);
};

} // namespace calling
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

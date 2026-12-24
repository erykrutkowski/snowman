/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <map>
#include <utility>
#include <vector>

#include <boost/optional.hpp>
#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>
#include <QString>

#include <nc/common/Types.h>

#include <nc/core/ir/MemoryLocation.h>
#include <nc/core/ir/dflow/ReachingDefinitions.h>

namespace nc {

class CancellationToken;

namespace core {

namespace image { class Image; }

namespace ir {

class Call;
class Function;
class Statement;
class Term;

namespace dflow {
    class Dataflow;
    class Dataflows;
}

namespace calling {

class Convention;
class EntryValues;
class Hooks;

/**
 * Resolves calls through the function tables of the Java Native Interface.
 *
 * A displacement alone says nothing, since every C++ object has a table too.
 * Therefore the analysis starts from the functions that get a JNIEnv or
 * JavaVM pointer by definition and follows it: through copies, the stack
 * frame, global variables, parameters and return values, and through the
 * calls that yield another such pointer.
 */
class JniCalls {
public:
    /** A call with a known function. */
    struct TableCall {
        QString comment;                        ///< Name of the function.
        std::vector<MemoryLocation> arguments;  ///< Locations of the arguments.
        bool complete;                          ///< Whether these are all the arguments.
        bool returnsValue;                      ///< Whether the function returns something.
        MemoryLocation returnValue;             ///< Location of the return value, if the convention has it.

        bool operator==(const TableCall &that) const {
            return comment == that.comment && arguments == that.arguments && complete == that.complete &&
                   returnsValue == that.returnsValue && returnValue == that.returnValue;
        }
    };

    /**
     * \param[in] image         Image to read strings from. Can be nullptr.
     * \param[in] dataflows     Dataflow information for all functions.
     * \param[in] hooks         Hooks at the calls and returns.
     * \param[in] entryValues   Registers that keep their values from the entry.
     */
    JniCalls(const image::Image *image, const dflow::Dataflows &dataflows, const Hooks &hooks,
             const boost::unordered_map<const Function *, EntryValues> &entryValues);

    /** Declares that the first parameter of the function is a JNIEnv pointer. */
    void addEnvironment(ByteAddr function) { fixed_[std::make_pair(function, 0)] = Value(Value::ENVIRONMENT); }

    /** Declares that the first parameter of the function is a JavaVM pointer. */
    void addMachine(ByteAddr function) { fixed_[std::make_pair(function, 0)] = Value(Value::MACHINE); }

    /** \return All calls whose function is certain. */
    boost::unordered_map<const Call *, TableCall> analyze(const CancellationToken &canceled);

private:
    /** What is known about a value. */
    struct Value {
        enum Kind {
            NOTHING,            ///< No value has been seen yet, or only null pointers.
            UNKNOWN,            ///< Different or irrelevant values.
            PARAMETER,          ///< Unknown parameter with the given index.
            ENVIRONMENT,        ///< JNIEnv *.
            MACHINE,            ///< JavaVM *.
            ENVIRONMENT_TABLE,  ///< Address in the table of JNIEnv, index is the offset.
            MACHINE_TABLE,      ///< Address in the table of JavaVM, index is the offset.
            ENVIRONMENT_FUNCTION,
            MACHINE_FUNCTION,
            MEMBER              ///< jmethodID or jfieldID, yielded by the given call.
        } kind;
        ConstantValue index;
        const Call *origin;

        Value(Kind kind = NOTHING, ConstantValue index = 0, const Call *origin = nullptr):
            kind(kind), index(index), origin(origin) {}

        bool operator==(const Value &that) const {
            return kind == that.kind && index == that.index && origin == that.origin;
        }
        bool operator!=(const Value &that) const { return !(*this == that); }

        void merge(const Value &that);
        bool isUseful() const { return kind == ENVIRONMENT || kind == MACHINE || kind == MEMBER; }
    };

    typedef std::map<std::pair<ByteAddr, int>, Value> Parameters;

    Value evaluate(const Term *term);
    void step(const Term *term, std::vector<const Term *> &worklist, Value &result);
    void addDefinitions(const dflow::ReachingDefinitions &definitions, const MemoryLocation &location,
                        std::vector<const Term *> &worklist, Value &result);
    Value run(std::vector<const Term *> worklist, Value result);
    Value getEntryValue(const Function *function, const MemoryLocation &location) const;
    Value getArgument(const Call *call, std::size_t index);
    Value getReturnValue(const Call *call);

    /** \return Pointer that the call stores where its second argument points to, or NOTHING. */
    Value getReceivedValue(const Call *call);

    boost::optional<ByteAddr> getAddress(const Call *call, std::size_t index);
    QString getString(const Call *call, std::size_t index);

    /** \return Function that the call certainly calls, or UNKNOWN. */
    Value resolve(const Call *call);
    TableCall describe(const Call *call, const Value &function);
    bool isAfterOpaqueCode(const Call *call);

    const image::Image *image_;
    const dflow::Dataflows &dataflows_;
    const Hooks &hooks_;
    const boost::unordered_map<const Function *, EntryValues> &entryValues_;

    boost::unordered_map<const Term *, const Call *> returnValue2call_;
    boost::unordered_map<const Term *, const Call *> pointer2call_;
    boost::unordered_map<const Function *, boost::unordered_set<const Statement *>> opaque_;

    Parameters fixed_;                      ///< Parameters known by definition.
    Parameters parameters_;                 ///< Parameters, considering all calls.
    std::map<ByteAddr, Value> globals_;     ///< Global variables, considering all assignments.
    std::map<ByteAddr, Value> returns_;     ///< Return values of functions.

    boost::unordered_map<const Term *, Value> values_;
    boost::unordered_map<const Call *, Value> functions_;
    boost::unordered_set<const Term *> visiting_;
};

}}}} // namespace nc::core::ir::calling

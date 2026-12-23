/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <vector>

#include <boost/optional.hpp>
#include <QString>

#include <nc/core/ir/MemoryLocation.h>

namespace nc { namespace core {
namespace image { class Symbol; }
namespace ir {
class Call;
class Statement;
namespace dflow { class Dataflow; }
namespace calling {

class Convention;

/** Hints from a defined JNI export. The suffix never encodes a return type. */
class ArmJni {
    QString descriptor_;
    QString kinds_; // One letter per argument. Objects and arrays both use L.
    bool overloaded_ = false;
    std::vector<std::size_t> floatArguments_;

public:
    struct TableCall {
        QString comment;
        std::vector<MemoryLocation> arguments;
    };

    static boost::optional<ArmJni> parse(const image::Symbol *symbol);

    /** Resolve a fixed-arity JNIEnv call from the incoming environment pointer. */
    static boost::optional<TableCall> tableCall(const Call *call, const Statement *snapshot,
        const Convention &abi, const dflow::Dataflow &flow);

    bool sameLayout(const ArmJni &other) const {
        return overloaded_ == other.overloaded_ && kinds_ == other.kinds_;
    }

    const QString &descriptor() const { return descriptor_; }

    const std::vector<std::size_t> &floatArguments() const { return floatArguments_; }

    /** Return false to retain normal inference when the evidence conflicts. */
    bool recover(const Convention &abi, const std::vector<MemoryLocation> &reads,
                 std::vector<MemoryLocation> &arguments);
};

}}}} // namespace nc::core::ir::calling

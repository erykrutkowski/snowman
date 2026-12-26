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
namespace calling {

class Convention;

/** Hints from a defined JNI export. The suffix never encodes a return type. */
class ArmJni {
    QString descriptor_;
    QString kinds_; // One letter per argument. Objects and arrays both use L.
    bool overloaded_ = false;
    std::vector<std::size_t> floatArguments_;
    QChar returnKind_; // Null if unknown.

public:
    static boost::optional<ArmJni> parse(const image::Symbol *symbol);

    /**
     * \param[in]  signature   Parameter descriptors, without the parentheses.
     * \param[out] kinds       One letter per parameter.
     *
     * \return False if the text is not a valid list of descriptors.
     */
    static bool parseParameters(const QString &signature, QString &kinds);

    /** Parses a complete method descriptor, such as (I[B)V. */
    static boost::optional<ArmJni> fromDescriptor(const QString &descriptor);

    /**
     * \param[in] convention   Calling convention.
     * \param[in] kind         Letter for the type of the return value.
     *
     * \return Location of the return value, or an invalid one if there is none
     *         or the convention does not describe it.
     */
    static MemoryLocation getReturnValueLocation(const Convention &convention, QChar kind);

    /**
     * Computes where the arguments are, according to AAPCS64 and the base variant
     * of AAPCS. JNI uses the latter for armeabi-v7a, too.
     *
     * \param[in]  convention   Calling convention.
     * \param[in]  kinds        One letter per argument.
     * \param[out] result       Locations of the arguments.
     *
     * \return False if the convention does not describe all of them.
     */
    static bool getLayout(const Convention &convention, const QString &kinds, std::vector<MemoryLocation> &result);

    /** Letter for the type of the return value. Null if it is unknown. */
    QChar returnKind() const { return returnKind_; }

    bool sameLayout(const ArmJni &other) const {
        return overloaded_ == other.overloaded_ && kinds_ == other.kinds_ && returnKind_ == other.returnKind_;
    }

    const QString &descriptor() const { return descriptor_; }

    const std::vector<std::size_t> &floatArguments() const { return floatArguments_; }

    /** Return false to retain normal inference when the evidence conflicts. */
    bool recover(const Convention &abi, const std::vector<MemoryLocation> &reads,
                 std::vector<MemoryLocation> &arguments);
};

}}}} // namespace nc::core::ir::calling

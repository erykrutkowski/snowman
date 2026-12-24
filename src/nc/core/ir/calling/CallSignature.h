/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <memory>
#include <vector>
#include <QString>

#include <nc/core/ir/Term.h>

namespace nc {
namespace core {
namespace ir {
namespace calling {

/**
 * Signature of a function: arguments, return value, name.
 */
class CallSignature {
    QString comment_; ///< Optional identification of an indirect callee.
    std::vector<std::shared_ptr<const Term>> arguments_; ///< Terms representing the arguments.
    QString kinds_; ///< Kinds of the return value and the first arguments, if a prototype is known.
    std::shared_ptr<const Term> returnValue_; ///< Terms representing the return value.

public:
    const QString &comment() const { return comment_; }
    void setComment(const QString &comment) { comment_ = comment; }

    /**
     * \return List of terms representing the arguments.
     */
    std::vector<std::shared_ptr<const Term>> &arguments() { return arguments_; }

    /**
     * \return List of terms representing the arguments.
     */
    const std::vector<std::shared_ptr<const Term>> &arguments() const { return arguments_; }

    /**
     * \return Letters of LibraryFunctions for the return value and for the
     *         first arguments. Empty if the prototype is unknown.
     */
    const QString &kinds() const { return kinds_; }
    void setKinds(const QString &kinds) { kinds_ = kinds; }

    /**
     * \return Pointer to the term containing the return value. Can be nullptr.
     */
    const std::shared_ptr<const Term> &returnValue() const { return returnValue_; }

    /**
     * Sets the pointer to the term representing the return value.
     *
     * \param term Valid pointer to the term.
     */
    void setReturnValue(std::shared_ptr<const Term> term) { returnValue_ = std::move(term); }
};

} // namespace calling
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */


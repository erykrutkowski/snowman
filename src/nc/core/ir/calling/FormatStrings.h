/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <boost/optional.hpp>

#include <QString>

namespace nc {
namespace core {
namespace ir {
namespace calling {

/**
 * Knowledge about format strings of the C library. The string tells which
 * variable arguments a call passes, and in which registers.
 */
class FormatStrings {
public:
    /** The place of a format string among the arguments of a function. */
    struct Function {
        std::size_t formatIndex; ///< Index of the argument with the format string. The variable arguments follow.
        bool scans; ///< The function stores the values through pointers.
    };

    /**
     * \param name Name of a function.
     *
     * \return The place of its format string, if this is a known function.
     */
    static boost::optional<Function> getFunction(const QString &name);

    /**
     * \param format Format string.
     * \param scans  The string belongs to a function of the scanf family.
     *
     * \return The kinds of the variable arguments in their order, after the
     *         default argument promotions, or nothing if the string is not a
     *         valid format. See LibraryFunctions for the letters.
     */
    static boost::optional<QString> parse(const QString &format, bool scans);
};

}}}} // namespace nc::core::ir::calling

/* vim:set et sts=4 sw=4: */

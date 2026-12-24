/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <QString>

namespace nc {
namespace core {
namespace ir {
namespace calling {

/**
 * Prototypes of common functions of the C and C++ run-time libraries, zlib,
 * and Android. Their names tell more than the registers around the calls: a
 * call at the end of a function often has an unrelated value in X0.
 */
class LibraryFunctions {
public:
    /** Letters in a prototype. */
    enum Kind {
        UNKNOWN = '?',      ///< Not a part of prototypes: nothing is known about the value.
        VOID = 'v',         ///< No return value.
        INT = 'i',          ///< int and shorter signed types.
        UNSIGNED = 'u',     ///< unsigned int and shorter unsigned types.
        LONG = 'l',         ///< Signed type of the size of a pointer: long, ssize_t.
        SIZE = 'z',         ///< Unsigned type of the size of a pointer: unsigned long, size_t.
        LONG_LONG = 'q',    ///< Signed 64-bit type.
        UNSIGNED_LONG_LONG = 'Q', ///< Unsigned 64-bit type.
        POINTER = 'p',      ///< Pointer to anything.
        FLOAT = 'f',        ///< float.
        DOUBLE = 'd',       ///< double.
        LONG_DOUBLE = 'D',  ///< long double.
        VARIADIC = '.'      ///< More arguments can follow.
    };

    /**
     * \param name Name of a function.
     *
     * \return The kind of the return value followed by the kinds of the
     *         arguments, or an empty string if the function is unknown.
     */
    static QString getPrototype(const QString &name);
};

}}}} // namespace nc::core::ir::calling

/* vim:set et sts=4 sw=4: */

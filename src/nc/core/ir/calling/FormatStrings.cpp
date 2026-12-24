/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "FormatStrings.h"

#include <cstring>

#include "LibraryFunctions.h"

namespace nc {
namespace core {
namespace ir {
namespace calling {

boost::optional<FormatStrings::Function> FormatStrings::getFunction(const QString &name) {
    static const struct {
        const char *name;
        std::size_t formatIndex;
        bool scans;
    } functions[] = {
        {"printf", 0, false},         {"fprintf", 1, false},        {"dprintf", 1, false},
        {"sprintf", 1, false},        {"snprintf", 2, false},       {"asprintf", 1, false},
        {"syslog", 1, false},         {"__printf_chk", 1, false},   {"__fprintf_chk", 2, false},
        {"__sprintf_chk", 3, false},  {"__snprintf_chk", 4, false}, {"__asprintf_chk", 2, false},
        {"__syslog_chk", 2, false},   {"scanf", 0, true},           {"fscanf", 1, true},
        {"sscanf", 1, true},          {"__isoc99_scanf", 0, true},  {"__isoc99_fscanf", 1, true},
        {"__isoc99_sscanf", 1, true}, {"__isoc23_scanf", 0, true},  {"__isoc23_fscanf", 1, true},
        {"__isoc23_sscanf", 1, true}, {"__android_log_print", 2, false}, {"__android_log_assert", 2, false}
    };
    for (const auto &function : functions) {
        if (name == QLatin1String(function.name)) return Function{function.formatIndex, function.scans};
    }
    return boost::none;
}

boost::optional<QString> FormatStrings::parse(const QString &format, bool scans) {
    QString result;
    int i = 0;
    const auto next = [&]() { return i < format.size() ? format[i].toLatin1() : '\0'; };
    const auto skip = [&](const char *characters) {
        while (next() && std::strchr(characters, next())) ++i;
    };
    const auto skipNumber = [&]() {
        if (!scans && next() == '*') {
            result += QLatin1Char(LibraryFunctions::INT);
            ++i;
        } else {
            skip("0123456789");
        }
    };

    while (i < format.size()) {
        if (format[i++] != QLatin1Char('%')) continue;
        if (next() == '%') {
            ++i;
            continue;
        }
        const bool suppressed = scans && next() == '*';
        if (suppressed) ++i;
        if (!scans) skip("-+ #0'");
        skipNumber();
        // A number with a dollar sign selects an argument. This is rare.
        if (next() == '$') return boost::none;
        if (!scans && next() == '.') {
            ++i;
            skipNumber();
        }

        char length = 0;
        while (next() && std::strchr("hlqjztL", next())) {
            length = (length == 'l' && next() == 'l') ? 'q' : next();
            ++i;
        }
        const char conversion = next();
        if (!conversion) return boost::none;
        ++i;

        char kind;
        if (std::strchr("diouxXbB", conversion)) {
            const bool isSigned = conversion == 'd' || conversion == 'i';
            if (length == 'q' || length == 'j' || length == 'L') {
                kind = isSigned ? LibraryFunctions::LONG_LONG : LibraryFunctions::UNSIGNED_LONG_LONG;
            } else if (length == 'l' || length == 'z' || length == 't') {
                kind = isSigned ? LibraryFunctions::LONG : LibraryFunctions::SIZE;
            } else {
                kind = isSigned ? LibraryFunctions::INT : LibraryFunctions::UNSIGNED;
            }
        } else if (std::strchr("aAeEfFgG", conversion)) {
            kind = length == 'L' ? LibraryFunctions::LONG_DOUBLE : LibraryFunctions::DOUBLE;
        } else if (conversion == 'c' || conversion == 'C') {
            kind = LibraryFunctions::INT;
        } else if (conversion == 's' || conversion == 'S' || conversion == 'p' || conversion == 'n') {
            kind = LibraryFunctions::POINTER;
        } else if (conversion == 'm' && !scans) {
            continue; // The text of errno.
        } else if (conversion == '[' && scans) {
            kind = LibraryFunctions::POINTER;
            if (next() == '^') ++i;
            if (next() == ']') ++i;
            while (next() && next() != ']') ++i;
            if (!next()) return boost::none;
            ++i;
        } else {
            return boost::none;
        }
        if (!suppressed) result += QLatin1Char(scans ? char(LibraryFunctions::POINTER) : kind);
    }
    return result;
}

}}}} // namespace nc::core::ir::calling

/* vim:set et sts=4 sw=4: */

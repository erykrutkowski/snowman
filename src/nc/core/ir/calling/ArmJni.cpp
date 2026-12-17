/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmJni.h"

#include <algorithm>
#include <nc/core/image/Section.h>
#include <nc/core/image/Symbol.h>
#include "Convention.h"

namespace nc { namespace core { namespace ir { namespace calling {

namespace {

// Decode escapes before looking for the overload separator. In particular
// "__1" can separate a class from a method whose first character is '_'.
QString unescape(const QString &name) {
    QString result;
    for (int i = 5; i < name.size(); ++i) {
        const auto c = name.at(i);
        if (c != '_') {
            if (!c.isLetterOrNumber() || c.unicode() > 127) return {};
            result += c;
        } else if (i + 1 == name.size() || !name.at(i + 1).isDigit()) {
            result += '/';
        } else {
            switch (name.at(++i).unicode()) {
                case '1': result += '_'; break;
                case '2': result += ';'; break;
                case '3': result += '['; break;
                case '0': {
                    if (name.size() - i <= 4) return {};
                    unsigned value = 0;
                    for (int n = 0; n < 4; ++n) {
                        auto digit = name.at(++i).toLower().unicode();
                        if (digit >= '0' && digit <= '9') value = value * 16 + digit - '0';
                        else if (digit >= 'a' && digit <= 'f') value = value * 16 + digit - 'a' + 10;
                        else return {};
                    }
                    QChar escaped(static_cast<ushort>(value));
                    if (escaped != '$' && !(value > 127 && escaped.isLetterOrNumber())) return {};
                    result += escaped;
                    break;
                }
                default: return {};
            }
        }
    }
    return result;
}

bool validPath(const QString &path) {
    bool first = true;
    for (auto c : path) {
        if (c == '/') {
            if (first) return false;
            first = true;
        } else {
            if ((first && c.isDigit()) || !(c.isLetterOrNumber() || c == '_' || c == '$')) return false;
            first = false;
        }
    }
    return !first;
}

} // namespace

boost::optional<ArmJni> ArmJni::parse(const image::Symbol *symbol) {
    if (symbol->type() != image::SymbolType::FUNCTION || !symbol->value() ||
        !symbol->section() || !symbol->section()->isExecutable() ||
        !symbol->section()->containsAddress(*symbol->value()) ||
        !symbol->name().startsWith(QLatin1String("Java_"))) return boost::none;

    const auto decoded = unescape(symbol->name());
    const int split = decoded.indexOf(QLatin1String("//"));
    const auto path = decoded.left(split);
    if (!path.contains('/') || !validPath(path)) return boost::none;

    ArmJni result;
    if (split < 0) return result;
    result.overloaded_ = true;
    result.descriptor_ = decoded.mid(split + 2);
    const auto &signature = result.descriptor_;
    int parameterUnits = 0;
    for (int i = 0; i < signature.size();) {
        const int start = i;
        while (i < signature.size() && signature.at(i) == '[') ++i;
        if (i == signature.size() || i - start > 255) return boost::none;
        const bool array = i != start;
        const auto kind = signature.at(i++);
        if (kind == 'L') {
            const int end = signature.indexOf(';', i);
            if (end < 0 || !validPath(signature.mid(i, end - i))) return boost::none;
            i = end + 1;
        } else if (!QStringLiteral("ZBCSIJFD").contains(kind)) {
            return boost::none;
        }
        parameterUnits += !array && (kind == 'J' || kind == 'D') ? 2 : 1;
        if (parameterUnits > 255) return boost::none;
        result.kinds_ += array ? QChar('L') : kind;
    }
    return result;
}

bool ArmJni::recover(const Convention &abi, const std::vector<MemoryLocation> &reads,
                     std::vector<MemoryLocation> &arguments) {
    floatArguments_.clear();
    const auto &groups = abi.argumentGroups();
    if (groups.empty() || groups.front().size() < 4 || reads.empty()) return false;
    const auto &core = groups.front();
    const bool a64 = core.front().size() == 64;

    // A skipped register before a live argument is still an ABI slot.
    // Count only inputs observed in the callee, never speculative call writes.
    std::size_t used = 0;
    for (const auto &read : reads) {
        for (std::size_t i = 0; i < core.size(); ++i) {
            if (read.overlaps(core[i])) used = std::max(used, i + 1);
        }
    }
    auto positional = [&]() {
        if (used <= 2) return false;
        for (std::size_t i = 0; i < used; ++i) {
            if (std::none_of(arguments.begin(), arguments.end(),
                    [&](MemoryLocation arg) { return arg.overlaps(core[i]); })) {
                arguments.push_back(core[i]);
            }
        }
        arguments = abi.sortArguments(std::move(arguments));
        return true;
    };
    if (!overloaded_) return positional();

    // Only the base ARM32 convention and AAPCS64 are modeled here.
    // An FP-only A64 signature is ambiguous with @CriticalNative. Recover
    // the FP positions common to both layouts without inventing a prefix.
    if ((!a64 && groups.size() != 1) || (a64 && groups.size() != 2)) return positional();
    const bool fpParameters = a64 && !kinds_.isEmpty() &&
        std::all_of(kinds_.begin(), kinds_.end(), [](QChar k) { return k == 'D' || k == 'F'; });
    const bool usesStack = std::any_of(reads.begin(), reads.end(),
        [](MemoryLocation loc) { return loc.domain() == MemoryDomain::STACK; });
    if (used <= 2 && !fpParameters && !usesStack) return false;
    const bool fpOnly = fpParameters && !used;

    std::vector<MemoryLocation> layout;
    if (!fpOnly) layout = {core[0], core[1]};
    std::size_t integer = 2, fp = 0;
    BitAddr stack = abi.firstArgumentOffset();
    for (auto kind : kinds_) {
        const bool wide = kind == 'D' || kind == 'J';
        const auto bits = wide || (a64 && kind == 'L') ? 64 : 32;
        if (a64 && (kind == 'D' || kind == 'F')) {
            if (fp == groups[1].size()) return positional();
            layout.push_back(groups[1][fp++].resized(bits));
        } else if (integer >= core.size()) {
            // Recover only observed, consecutive stack slots. AAPCS32
            // double-word stack alignment requires a separate check.
            if (!usesStack || (!a64 && wide)) return positional();
            layout.emplace_back(MemoryDomain::STACK, stack, bits);
            stack += abi.argumentAlignment();
        } else if (!a64 && wide) {
            // Independent low/high reads still need their two ABI slots.
            // Combine them only when we observed a wide transfer.
            const auto pair = core[integer].resized(64);
            if (!abi.isArgumentPair(pair) || std::find(reads.begin(), reads.end(), pair) == reads.end())
                return positional();
            layout.push_back(pair);
            integer += 2;
        } else {
            layout.push_back(core[integer++].resized(bits));
        }
    }

    // Conflicting widths, extra inputs or reads of only half a pair are
    // evidence against this layout. Preserve the normal inferred signature.
    for (const auto &arg : arguments) {
        if (std::find(layout.begin(), layout.end(), arg) == layout.end()) return false;
    }
    // A primitive-only method reading e.g. W2 may also be a prefix-free
    // method using its third parameter. Do not invent trailing registers.
    if (!kinds_.contains('L') && !layout.empty() &&
        std::find(reads.begin(), reads.end(), layout.back()) == reads.end()) return positional();
    for (const auto &location : layout) {
        if (location.domain() == MemoryDomain::STACK &&
            std::find(reads.begin(), reads.end(), location) == reads.end()) return positional();
    }
    for (int i = 0; i < kinds_.size(); ++i) {
        if (kinds_.at(i) == 'F' || kinds_.at(i) == 'D') floatArguments_.push_back(i + (fpOnly ? 0 : 2));
    }
    arguments = std::move(layout);
    return true;
}

}}}} // namespace nc::core::ir::calling

/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmJni.h"

#include <algorithm>
#include <climits>
#include <nc/core/arch/Instruction.h>
#include <nc/core/image/Section.h>
#include <nc/core/image/Symbol.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/dflow/Dataflow.h>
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

bool ArmJni::parseParameters(const QString &signature, QString &kinds) {
    int parameterUnits = 0;
    for (int i = 0; i < signature.size();) {
        const int start = i;
        while (i < signature.size() && signature.at(i) == '[') ++i;
        if (i == signature.size() || i - start > 255) return false;
        const bool array = i != start;
        const auto kind = signature.at(i++);
        if (kind == 'L') {
            const int end = signature.indexOf(';', i);
            if (end < 0 || !validPath(signature.mid(i, end - i))) return false;
            i = end + 1;
        } else if (!QStringLiteral("ZBCSIJFD").contains(kind)) {
            return false;
        }
        parameterUnits += !array && (kind == 'J' || kind == 'D') ? 2 : 1;
        if (parameterUnits > 255) return false;
        kinds += array ? QChar('L') : kind;
    }
    return true;
}

boost::optional<ArmJni> ArmJni::fromDescriptor(const QString &descriptor) {
    const int end = descriptor.indexOf(')');
    if (!descriptor.startsWith('(') || end < 0) return boost::none;

    ArmJni result;
    result.overloaded_ = true;
    result.descriptor_ = descriptor.mid(1, end - 1);
    const auto type = descriptor.mid(end + 1);
    QString returnKinds;
    if (type != QLatin1String("V") && (!parseParameters(type, returnKinds) || returnKinds.size() != 1)) return boost::none;
    if (!parseParameters(result.descriptor_, result.kinds_)) return boost::none;
    result.returnKind_ = returnKinds.isEmpty() ? QChar('V') : returnKinds.at(0);
    return result;
}

MemoryLocation ArmJni::getReturnValueLocation(const Convention &convention, QChar kind) {
    const auto &groups = convention.argumentGroups();
    if (kind.isNull() || kind == 'V' || groups.empty() || groups.front().empty()) return MemoryLocation();

    const bool a64 = groups.front().front().size() == 64;
    const bool wide = kind == 'J' || kind == 'D';
    if (a64 && (kind == 'F' || kind == 'D')) {
        return groups.size() > 1 ? groups[1].front().resized(wide ? 64 : 32) : MemoryLocation();
    }
    // AArch32 returns 64 bits in R0:R1.
    return groups.front().front().resized(wide || (a64 && (kind == 'L' || kind == 'M')) ? 64 : 32);
}

bool ArmJni::getLayout(const Convention &convention, const QString &kinds, std::vector<MemoryLocation> &result) {
    const auto &groups = convention.argumentGroups();
    if (groups.empty() || groups.front().empty()) return false;
    const auto &general = groups.front();
    const bool a64 = general.front().size() == 64;
    if (a64 && groups.size() < 2) return false;

    std::size_t integer = 0, vector = 0;
    BitAddr stack = convention.firstArgumentOffset();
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
    if (!parseParameters(result.descriptor_, result.kinds_)) return boost::none;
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

    const auto isRead = [&](const MemoryLocation &location) {
        return std::any_of(reads.begin(), reads.end(), [&](MemoryLocation read) { return read.overlaps(location); });
    };
    std::vector<MemoryLocation> layout;
    std::vector<std::size_t> floats; // Indices in the layout.
    if (!fpOnly) layout = {core[0], core[1]};
    std::size_t integer = 2, fp = 0;
    BitAddr stack = abi.firstArgumentOffset();
    for (auto kind : kinds_) {
        const bool wide = kind == 'D' || kind == 'J';
        const bool floating = kind == 'D' || kind == 'F';
        const auto bits = wide || (a64 && kind == 'L') ? 64 : 32;
        MemoryLocation location;
        if (a64 && floating) {
            if (fp == groups[1].size()) return positional();
            location = groups[1][fp++].resized(bits);
        } else {
            // AAPCS32 aligns wide arguments, both in registers and on the
            // stack. The register that it skips contains nothing.
            if (!a64 && wide && integer % 2) ++integer;
            if (integer + (!a64 && wide) < core.size()) {
                location = core[integer].resized(bits);
                integer += !a64 && wide ? 2 : 1;
            } else {
                integer = core.size();
                if (!a64 && wide) stack = (stack + 63) / 64 * 64;
                location = MemoryLocation(MemoryDomain::STACK, stack, bits);
                stack += a64 ? abi.argumentAlignment() : bits;
            }
        }
        if (!a64 && wide && isRead(location) && std::find(reads.begin(), reads.end(), location) == reads.end()) {
            // Independent low/high reads still need their two ABI slots.
            // Combine them only when we observed a wide transfer.
            layout.push_back(location.resized(32));
            layout.push_back(location.shifted(32).resized(32));
            continue;
        }
        if (floating) floats.push_back(layout.size());
        layout.push_back(location);
    }

    // Unlike registers, unused arguments on the stack leave no trace.
    // Recover them only in front of an observed one.
    while (!layout.empty() && layout.back().domain() == MemoryDomain::STACK && !isRead(layout.back())) layout.pop_back();

    // Conflicting widths and extra inputs are evidence against this layout.
    // Preserve the normal inferred signature.
    for (const auto &arg : arguments) {
        if (std::find(layout.begin(), layout.end(), arg) == layout.end()) return false;
    }
    // A primitive-only method reading e.g. W2 may also be a prefix-free
    // method using its third parameter. Do not invent trailing registers.
    if (!kinds_.contains('L') && !layout.empty() && !isRead(layout.back())) return positional();
    for (auto index : floats) {
        if (index < layout.size()) floatArguments_.push_back(index);
    }
    arguments = std::move(layout);
    return true;
}

}}}} // namespace nc::core::ir::calling

/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "NameGenerator.h"

#include <nc/common/Foreach.h>
#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/Registers.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Relocation.h>
#include <nc/core/image/Section.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/MemoryLocation.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/calling/ArmJni.h>
#include <nc/core/ir/calling/CalleeId.h>
#include <nc/core/mangling/Demangler.h>

namespace nc {
namespace core {
namespace ir {
namespace cgen {

NameAndComment NameGenerator::getFunctionName(const calling::CalleeId &calleeId) const {
    if (calleeId.entryAddress()) {
        return getFunctionName(*calleeId.entryAddress());
    } else if (calleeId.function()) {
        return getFunctionName(calleeId.function());
    }

    return NameAndComment();
}

NameAndComment NameGenerator::getFunctionName(const Function *function) const {
    if (auto entry = function->entry()) {
        if (const auto &address = entry->address()) {
            return getFunctionName(*address);
        }
    }
    return tr("fun_noaddr_%1").arg(function->serial());
}

namespace {

/** Whether a symbol only marks a change between ARM code, Thumb code and data. */
bool isMappingSymbol(const image::Image &image, const image::Symbol *symbol) {
    const auto &name = symbol->name();
    return symbol->type() == image::SymbolType::NOTYPE && name.size() >= 2 && name[0] == '$' &&
           QString("adtx").contains(name[1]) && (name.size() == 2 || name[2] == '.') &&
           (image.platform().architecture()->name().startsWith(QLatin1String("arm")) ||
            image.platform().architecture()->name() == QLatin1String("aarch64"));
}

} // anonymous namespace

NameAndComment NameGenerator::getFunctionName(ByteAddr addr) const {
    auto symbol = image_.getSymbol(addr);
    if (symbol && !isMappingSymbol(image_, symbol)) {
        if (auto result = getFunctionName(symbol)) {
            return result;
        }
    }
    return tr("fun_%1").arg(addr, 0, 16);
}

NameAndComment NameGenerator::getFunctionName(const image::Symbol *symbol) const {
    assert(symbol != nullptr);

    QString name = cleanName(symbol->name());
    QString comment;

    if (name != symbol->name()) {
        comment += symbol->name();
        comment += '\n';
    }

    const auto &arch = image_.platform().architecture()->name();
    if (arch == QLatin1String("arm-le") || arch == QLatin1String("aarch64")) {
        auto method = calling::ArmJni::parse(symbol);
        if (method && !method->descriptor().isEmpty()) {
            comment += tr("JNI parameter descriptor (%1)\n").arg(method->descriptor());
        }
        if (symbol->value()) {
            const auto methods = image_.nativeMethods().equal_range(*symbol->value());
            for (auto i = methods.first; i != methods.second; ++i) {
                comment += tr("Registered as native method %1%2\n").arg(i->second.name).arg(i->second.descriptor);
            }
        }
    }

    auto demangledName = image_.demangler()->demangle(symbol->name());
    if (demangledName.contains('(')) {
        comment += demangledName;
        comment += '\n';
    }

    return NameAndComment(std::move(name), comment.trimmed());
}

NameAndComment NameGenerator::getGlobalVariableName(const MemoryLocation &memoryLocation) const {
    if (auto reg = image_.platform().architecture()->registers()->getRegister(memoryLocation)) {
        return reg->lowercaseName();
    }

    if (memoryLocation.domain() == MemoryDomain::MEMORY && (memoryLocation.addr() % CHAR_BIT == 0)) {
        return getGlobalVariableName(memoryLocation.addr() / CHAR_BIT);
    }

    return NameAndComment();
}

NameAndComment NameGenerator::getGlobalVariableName(ByteAddr addr) const {
    if (auto relocation = image_.getRelocation(addr)) {
        if (auto result = getFunctionName(relocation->symbol())) {
            return result;
        }
    }
    if (auto symbol = image_.getSymbol(addr)) {
        // Many places have the same marker, so use the address.
        if (isMappingSymbol(image_, symbol)) {
            return tr("g%1").arg(addr, 0, 16);
        }
        if (auto result = getGlobalVariableName(symbol)) {
            return result;
        }
    }
    return tr("g%1").arg(addr, 0, 16);
}

NameAndComment NameGenerator::getGlobalVariableName(const image::Symbol *symbol) const {
    assert(symbol != nullptr);

    auto name = cleanName(symbol->name());
    if (name == symbol->name()) {
        return name;
    } else {
        return NameAndComment(name, symbol->name());
    }
}

NameAndComment NameGenerator::getLocalVariableName(const MemoryLocation &memoryLocation, std::size_t serial) const {
    QString name;

    if (auto reg = image_.platform().architecture()->registers()->getRegister(memoryLocation)) {
        name = reg->lowercaseName();
        assert(!name.isEmpty());

        if (name[name.size() - 1].isDigit()) {
            name.append('_');
        }
    } else {
        name = tr("v");
    }

    return tr("%1%2").arg(name).arg(serial);
}

NameAndComment NameGenerator::getArgumentName(const Term *term, std::size_t serial) const {
    if (auto access = term->asMemoryLocationAccess()) {
        if (auto reg = image_.platform().architecture()->registers()->getRegister(access->memoryLocation())) {
            return reg->lowercaseName();
        }
    }
    return tr("a%1").arg(serial);
}

QString NameGenerator::cleanName(const QString &name) {
    QString result;
    result.reserve(name.size());

    bool skipped = true;
    foreach (QChar c, name) {
        if (c.isLetterOrNumber() || c == '_') {
            if (result.isEmpty() && c.isNumber()) {
                result += '_';
            }
            result += c;
            skipped = false;
        } else if (!skipped) {
            result += '_';
            skipped = true;
        }
    }

    return result;
}

}}}} // namespace nc::core::ir::cgen

/* vim:set et sts=4 sw=4: */

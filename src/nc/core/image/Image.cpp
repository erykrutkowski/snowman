/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

//
// SmartDec decompiler - SmartDec is a native code to C/C++ decompiler
// Copyright (C) 2015 Alexander Chernov, Katerina Troshina, Yegor Derevenets,
// Alexander Fokin, Sergey Levin, Leonid Tsvetkov
//
// This file is part of SmartDec decompiler.
//
// SmartDec decompiler is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// SmartDec decompiler is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with SmartDec decompiler.  If not, see <http://www.gnu.org/licenses/>.
//

#include "Image.h"

#include <climits>
#include <iterator>

#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/image/Image.h>
#include <nc/core/ir/MemoryDomain.h>
#include <nc/core/mangling/DefaultDemangler.h>

#include "Reader.h"
#include "Relocation.h"
#include "Section.h"

namespace nc { namespace core { namespace image {

Image::Image():
    demangler_(new mangling::DefaultDemangler())
{}

Image::~Image() {}

void Image::addSection(std::unique_ptr<Section> section) {
    assert(section != nullptr);
    sections_.push_back(std::move(section));
}

const Section *Image::getSectionContainingAddress(ByteAddr addr) const {
    foreach (auto section, sections()) {
        if (section->isAllocated() && section->containsAddress(addr)) {
            return section;
        }
    }
    return nullptr;
}

const Section *Image::getSectionByName(const QString &name) const {
    foreach (auto section, sections()) {
        if (section->name() == name) {
            return section;
        }
    }
    return nullptr;
}

ByteSize Image::readBytes(ByteAddr addr, void *buf, ByteSize size) const {
    if (const Section *section = getSectionContainingAddress(addr)) {
        return section->readBytes(addr, buf, size);
    } else {
        return 0;
    }
}

const Symbol *Image::addSymbol(std::unique_ptr<Symbol> symbol) {
    auto result = symbol.get();

    symbols_.push_back(std::move(symbol));

    // An undefined symbol usually has a zero value. It is not a symbol of
    // the code or data at address zero.
    if (result->value() && (*result->value() || result->section())) {
        // Several symbols can have the same value. Prefer names of functions
        // and data to section names and ARM mapping symbols such as $a.
        auto rank = [](const Symbol *symbol) {
            if (symbol->name().isEmpty() || symbol->type() == SymbolType::SECTION) return 0;
            if (symbol->type() == SymbolType::FUNCTION) return 4;
            if (symbol->type() == SymbolType::OBJECT) return 3;
            return symbol->name().startsWith('$') ? 1 : 2;
        };
        auto &current = value2symbol_[*result->value()];
        if (!current || rank(result) >= rank(current)) current = result;
    }

    return result;
}

const Symbol *Image::getSymbol(ConstantValue value) const {
    return nc::find(value2symbol_, value);
}

const Relocation *Image::addRelocation(std::unique_ptr<Relocation> relocation) {
    auto result = relocation.get();

    relocations_.push_back(std::move(relocation));
    address2relocation_[result->address()] = result;

    return result;
}

const Relocation *Image::getRelocation(ByteAddr address) const {
    return nc::find(address2relocation_, address);
}

boost::optional<ConstantValue> Image::readConstant(ByteAddr address, ByteSize size) const {
    if (size <= 0 || size > static_cast<ByteSize>(sizeof(ConstantValue)) || !platform().architecture()) return boost::none;

    if (nc::contains(resolvedAddresses_, address)) {
        if (size * CHAR_BIT != platform().architecture()->bitness()) return boost::none;
        return static_cast<ConstantValue>(nc::find(resolvedAddresses_, address));
    }

    const auto *section = getSectionContainingAddress(address);
    if (!section || !section->isAllocated() || !section->isReadable() || section->isWritable() || section->isBss() ||
        size > section->endAddr() - address) return boost::none;

    // A relocation can start anywhere inside or slightly before the value.
    for (ByteAddr i = address - static_cast<ByteSize>(sizeof(ConstantValue)) + 1; i < address + size; ++i) {
        const auto *relocation = getRelocation(i);
        if (relocation && i + relocation->size() > address) return boost::none;
    }
    return Reader(this).readInt<ConstantValue>(address, size,
        platform().architecture()->getByteOrder(ir::MemoryDomain::MEMORY));
}

void Image::addStub(ByteAddr begin, ByteAddr end, const boost::optional<ByteAddr> &target) {
    assert(begin < end);
    stubs_[begin] = Stub{end, target};
}

bool Image::isStub(ByteAddr address) const {
    auto next = stubs_.upper_bound(address);
    return next != stubs_.begin() && address < std::prev(next)->second.end;
}

ByteAddr Image::skipStub(ByteAddr address) const {
    auto stub = stubs_.find(address);
    return stub != stubs_.end() && stub->second.target ? *stub->second.target : address;
}

const Image::ExceptionHandler *Image::getExceptionHandler(ByteAddr address) const {
    auto next = exceptionHandlers_.upper_bound(address);
    if (next == exceptionHandlers_.begin()) return nullptr;
    const auto &handler = std::prev(next)->second;
    return address < handler.end ? &handler : nullptr;
}

void Image::setDemangler(std::unique_ptr<mangling::Demangler> demangler) {
    assert(demangler != nullptr);

    demangler_ = std::move(demangler);
}

}}} // namespace nc::core::image

/* vim:set et sts=4 sw=4: */

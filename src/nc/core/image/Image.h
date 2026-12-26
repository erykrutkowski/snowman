/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

/* * SmartDec decompiler - SmartDec is a native code to C/C++ decompiler
 * Copyright (C) 2015 Alexander Chernov, Katerina Troshina, Yegor Derevenets,
 * Alexander Fokin, Sergey Levin, Leonid Tsvetkov
 *
 * This file is part of SmartDec decompiler.
 *
 * SmartDec decompiler is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * SmartDec decompiler is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with SmartDec decompiler.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <nc/config.h>

#include <map>
#include <memory>
#include <vector>

#include <boost/optional.hpp>
#include <boost/unordered_map.hpp>
#include <boost/unordered_set.hpp>

#include <QString>

#include "ByteSource.h"
#include "Platform.h"
#include "Symbol.h"

namespace nc { namespace core {

namespace arch {
    class Architecture;
}

namespace mangling {
    class Demangler;
}

namespace image {

class Section;
class Relocation;

/**
 * An executable image.
 */
class Image: public ByteSource {
    Platform platform_;
    std::vector<std::unique_ptr<Section>> sections_; ///< The list of sections.
    std::vector<std::unique_ptr<Symbol>> symbols_; ///< The list of symbols.
    boost::unordered_map<ConstantValue, Symbol *> value2symbol_; ///< Mapping from value to the symbol with this value.
    std::vector<std::unique_ptr<Relocation>> relocations_; ///< The list of relocations.
    boost::unordered_map<ByteAddr, Relocation *> address2relocation_; ///< Mapping from an address to the relocation with this address.
    std::unique_ptr<mangling::Demangler> demangler_; ///< Demangler.
    boost::optional<ByteAddr> entrypoint_; ///< Entrypoint of image.
    boost::unordered_map<ByteAddr, ByteAddr> resolvedAddresses_; ///< Constant pointers filled in by the dynamic linker.

    /** Code of an import stub and the function in this image that it calls, if any. */
    struct Stub {
        ByteAddr end;
        boost::optional<ByteAddr> target;
    };
    std::map<ByteAddr, Stub> stubs_; ///< Import stubs by their start address.

    std::map<ByteAddr, ByteAddr> functionRanges_; ///< Ends of functions by their start address.
    boost::unordered_set<ByteAddr> functionParts_; ///< Start addresses of ranges that belong to another function.

public:
    /** Code that runs if a call in the given range throws an exception. */
    struct ExceptionHandler {
        ByteAddr end;       ///< End of the range with the calls.
        ByteAddr address;   ///< Address of the handler.
        bool isCatching;    ///< False if the handler only destroys local objects.
    };

private:
    std::map<ByteAddr, ExceptionHandler> exceptionHandlers_; ///< Handlers by the start of the range with the calls.

public:
    /** Java method that a program implements by registering a function. */
    struct NativeMethod {
        QString name;       ///< Name of the method.
        QString descriptor; ///< Descriptor with the types of the parameters and of the result.
    };

private:
    std::multimap<ByteAddr, NativeMethod> nativeMethods_; ///< Registered native methods by the function's address.

public:
    /**
     * Constructor.
     */
    Image();

    /**
     * Destructor.
     */
    ~Image();

    /**
     * \return The platform of the image.
     */
    Platform &platform() { return platform_; }

    /**
     * \return The platform of the image.
     */
    const Platform &platform() const { return platform_; }

    /**
     * Adds a new section.
     *
     * \param section Valid pointer to the section.
     */
    void addSection(std::unique_ptr<Section> section);

    /**
     * \return List of all sections.
     */
    const std::vector<Section *> &sections() {
        return reinterpret_cast<const std::vector<Section *> &>(sections_);
    }

    /**
     * \return List of all sections.
     */
    const std::vector<const Section *> &sections() const {
        return reinterpret_cast<const std::vector<const Section *> &>(sections_);
    }

    /**
     * \param[in] addr Linear address.
     *
     * \return A valid pointer to allocated section containing given
     *         virtual address or nullptr if there is no such section.
     */
    const Section *getSectionContainingAddress(ByteAddr addr) const;

    /**
     * \param[in] name Section name.
     *
     * \return Valid pointer to a section with the given name,
     *         nullptr if there is no such section.
     */
    const Section *getSectionByName(const QString &name) const;

    /**
     * Reads a sequence of bytes from the section containing
     * the given address and allocated during program execution.
     */
    ByteSize readBytes(ByteAddr addr, void *buf, ByteSize size) const override;

    /**
     * Adds a symbol.
     *
     * \param symbol Valid pointer to the symbol.
     *
     * \return Pointer to the added symbol.
     */
    const Symbol *addSymbol(std::unique_ptr<Symbol> symbol);

    /**
     * \return List of all symbols.
     */
    const std::vector<const Symbol *> &symbols() const {
        return reinterpret_cast<const std::vector<const Symbol *> &>(symbols_);
    }

    /**
     * Finds a symbol with a given type and value.
     *
     * \param value Value of the symbol.
     *
     * \return Pointer to a symbol with the given value. Can be nullptr.
     */
    const Symbol *getSymbol(ConstantValue value) const;

    /**
     * Adds an information about relocation.
     *
     * \param relocation Valid pointer to a relocation information.
     *
     * \return Pointer to the added relocation.
     */
    const Relocation *addRelocation(std::unique_ptr<Relocation> relocation);

    /**
     * \param address Virtual address.
     *
     * \return Pointer to a relocation for this address. Can be nullptr.
     */
    const Relocation *getRelocation(ByteAddr address) const;

    /**
     * \return Valid pointer to a demangler.
     */
    const mangling::Demangler *demangler() const { return demangler_.get(); }

    /**
     * Sets the demangler.
     *
     * \param demangler Valid pointer to the new demangler.
     */
    void setDemangler(std::unique_ptr<mangling::Demangler> demangler);

    /**
     * Sets the entry point address.
     *
     * \param address The entry point address.
     */
    void setEntryPoint(ByteAddr address) { entrypoint_ = address; }

    /**
     * \return Address of the entry point.
     */
    const boost::optional<ByteAddr> &entrypoint() const { return entrypoint_; }

    /**
     * Records a pointer that the dynamic linker sets once and for all,
     * for example a slot of the global offset table.
     *
     * \param address   Address of the pointer.
     * \param value     Address the pointer contains at run time.
     */
    void setResolvedAddress(ByteAddr address, ByteAddr value) { resolvedAddresses_[address] = value; }

    /**
     * \param address   Virtual address.
     * \param size      Size of the value in bytes, up to eight.
     *
     * \return The value in memory if the program cannot change it.
     */
    boost::optional<ConstantValue> readConstant(ByteAddr address, ByteSize size) const;

    /**
     * Records a stub that only jumps to an imported function.
     *
     * \param begin     Address of the first byte of the stub.
     * \param end       Address after the last byte of the stub.
     * \param target    Address of the function if this image defines it.
     */
    void addStub(ByteAddr begin, ByteAddr end, const boost::optional<ByteAddr> &target);

    /**
     * \param address   Virtual address.
     *
     * \return True if the address belongs to an import stub.
     */
    bool isStub(ByteAddr address) const;

    /**
     * \param address   Address of a function.
     *
     * \return Address of the function in this image that a stub at the given
     *         address calls, or the given address if there is no such stub.
     */
    ByteAddr skipStub(ByteAddr address) const;

    /**
     * Records the extent of a function that is known from unwinding tables.
     *
     * \param begin     Address of the first byte of the function.
     * \param end       Address after the last byte of the function.
     * \param isPart    Whether this is a separate part of another function.
     */
    void addFunctionRange(ByteAddr begin, ByteAddr end, bool isPart = false) {
        functionRanges_.insert(std::make_pair(begin, end));
        if (isPart) functionParts_.insert(begin);
    }

    /**
     * \param address   Start address of a function range.
     *
     * \return True if this range is a separate part of another function.
     */
    bool isFunctionPart(ByteAddr address) const { return functionParts_.find(address) != functionParts_.end(); }

    /**
     * \return End addresses of functions from unwinding tables by their start address.
     */
    const std::map<ByteAddr, ByteAddr> &functionRanges() const { return functionRanges_; }

    /**
     * Records an exception handler.
     *
     * \param begin         Start of the range with calls that can throw.
     * \param end           End of this range.
     * \param handler       Address of the handler.
     * \param isCatching    False if the handler only destroys local objects.
     */
    void addExceptionHandler(ByteAddr begin, ByteAddr end, ByteAddr handler, bool isCatching) {
        exceptionHandlers_.insert(std::make_pair(begin, ExceptionHandler{end, handler, isCatching}));
    }

    /**
     * \return Exception handlers by the start of the range with calls that can throw.
     */
    const std::map<ByteAddr, ExceptionHandler> &exceptionHandlers() const { return exceptionHandlers_; }

    /**
     * \param address   Address of a call.
     *
     * \return Pointer to the handler of exceptions thrown by the call. Can be nullptr.
     */
    const ExceptionHandler *getExceptionHandler(ByteAddr address) const;

    /**
     * Records a function that the program registers as a native Java method.
     *
     * \param function  Address of the function.
     * \param method    The method.
     */
    void addNativeMethod(ByteAddr function, NativeMethod method) {
        nativeMethods_.insert(std::make_pair(function, std::move(method)));
    }

    /**
     * \return Registered native methods by the address of the function.
     */
    const std::multimap<ByteAddr, NativeMethod> &nativeMethods() const { return nativeMethods_; }
};

}}} // namespace nc::core::image

/* vim:set et sts=4 sw=4: */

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

#include "CodeGenerator.h"

#include <nc/common/CancellationToken.h>
#include <nc/common/Foreach.h>
#include <nc/common/Range.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Reader.h>
#include <nc/core/image/Relocation.h>
#include <nc/core/image/Section.h>
#include <nc/core/image/Symbol.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Functions.h>
#include <nc/core/ir/Jump.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/calling/Hooks.h>
#include <nc/core/ir/calling/Signatures.h>
#include <nc/core/ir/dflow/Dataflows.h>
#include <nc/core/ir/dflow/Utils.h>
#include <nc/core/ir/dflow/Value.h>
#include <nc/core/ir/misc/PatternRecognition.h>
#include <nc/core/ir/types/Type.h>
#include <nc/core/ir/types/Types.h>
#include <nc/core/ir/vars/Variable.h>
#include <nc/core/likec/FunctionDefinition.h>
#include <nc/core/likec/FloatingConstant.h>
#include <nc/core/likec/FunctionIdentifier.h>
#include <nc/core/likec/InitializerList.h>
#include <nc/core/likec/IntegerConstant.h>
#include <nc/core/likec/String.h>
#include <nc/core/likec/StructType.h>
#include <nc/core/likec/StructTypeDeclaration.h>
#include <nc/core/likec/Tree.h>
#include <nc/core/likec/Typecast.h>

#include "DefinitionGenerator.h"
#include "NameGenerator.h"

namespace nc {
namespace core {
namespace ir {
namespace cgen {

void CodeGenerator::makeCompilationUnit() {
    tree().setPointerSize(image().platform().architecture()->bitness());
    tree().setIntSize(image().platform().intSize());
    tree().setRoot(std::make_unique<likec::CompilationUnit>());

    foreach (const Function *function, functions().list()) {
        makeFunctionDefinition(function);
        cancellationToken().poll();
    }

    fillConstantTables();
    tree().rewriteRoot();
}

const likec::Type *CodeGenerator::makeType(const types::Type *typeTraits) {
    assert(!typeTraits || typeTraits->findSet() == typeTraits);

    if (!typeTraits) {
        return tree().makeVoidType();
    } else if (typeTraits->isPointer()) {
        if (std::find(typeCreationStack_.begin(), typeCreationStack_.end(), typeTraits) != typeCreationStack_.end()) {
            /* Circular dependency. */
            return tree().makePointerType(typeTraits->size(), tree().makeVoidType());
#ifdef NC_STRUCT_RECOVERY
        } else if (const likec::Type *structuralType = makeStructuralType(typeTraits)) {
            return tree().makePointerType(typeTraits->size(), structuralType);
#endif
        } else {
            typeCreationStack_.push_back(typeTraits);
            const likec::Type *pointee = makeType(typeTraits->pointee());
            typeCreationStack_.pop_back();

            return tree().makePointerType(typeTraits->size(), pointee);
        }
    } else if (typeTraits->isFloat() && !typeTraits->isInteger()) {
        return tree().makeFloatType(typeTraits->size());
    } else {
        return tree().makeIntegerType(typeTraits->size(), typeTraits->isUnsigned());
    }
}

#ifdef NC_STRUCT_RECOVERY
const likec::StructType *CodeGenerator::makeStructuralType(const types::Type *typeTraits) {
    assert(typeTraits->findSet() == typeTraits);

    if (!typeTraits->isPointer()) {
        return nullptr;
    }

    if (typeTraits->offsets().size() < 2) {
        return nullptr;
    }

    auto i = traits2structType_.find(typeTraits);
    if (i != traits2structType_.end()) {
        return i->second;
    }

    bool isStruct = false;
    foreach (auto offset, typeTraits->offsets()) {
        ByteSize offsetValue = offset.first;
        const types::Type *offsetType = offset.second->findSet();

        if (offsetValue > 0 && offsetType == typeTraits) {
            break;
        }

        if (offsetValue > 0 && offsetType->pointee() && offsetType->pointee()->size()) {
            isStruct = true;
            break;
        }
    }
    if (!isStruct) {
        return nullptr;
    }

    auto typeDeclaration = std::make_unique<likec::StructTypeDeclaration>(QString("s%1").arg(traits2structType_.size()));

    likec::StructType *type = typeDeclaration->type();
    traits2structType_[typeTraits] = type;

    foreach (auto offset, typeTraits->offsets()) {
        ByteSize offsetValue = offset.first;
        const types::Type *offsetType = offset.second->findSet();

        if (offsetValue > 0 && offsetType == typeTraits) {
            break;
        }

        if (offsetValue >= 0 && offsetType->pointee() && offsetType->pointee()->size()) {
            // An access to a part of the previous member is not a member.
            if (offsetValue < type->size() / CHAR_BIT) {
                continue;
            }
            if (offsetValue > type->size() / CHAR_BIT) {
                typeDeclaration->type()->addMember(std::make_unique<likec::MemberDeclaration>(
                    QString("pad%1").arg(offsetValue),
                    tree_.makeArrayType(tree_.makeIntegerType(CHAR_BIT, false), offsetValue - type->size() / CHAR_BIT)));
            }
            const auto *memberType = makeType(offsetType->pointee());
            const ByteSize memberSize = memberType->size() / CHAR_BIT;
            if (memberSize && !memberType->isStructure() && offsetValue % std::min(memberSize, ByteSize(8))) {
                typeDeclaration->type()->setPacked(true);
            }
            typeDeclaration->type()->addMember(std::make_unique<likec::MemberDeclaration>(
                QString("f%1").arg(offsetValue, 0, 16), memberType));
        }
    }

    tree().root()->addDeclaration(std::move(typeDeclaration));

    return type;
}
#endif

const likec::Type *CodeGenerator::makeVariableType(const vars::Variable *variable) {
    assert(variable != nullptr);

    foreach (auto termAndLocation, variable->termsAndLocations()) {
        if (termAndLocation.location == variable->memoryLocation()) {
            return makeType(types().getType(termAndLocation.term));
        }
    }

    return tree().makeIntegerType(variable->memoryLocation().size(), true);
}

const likec::Type *CodeGenerator::makePrototypeType(const Term *term) {
    assert(term != nullptr);

    const auto *type = makeType(types().getType(term));
    const auto *access = term->asMemoryLocationAccess();
    if (!access || (type->size() != 32 && type->size() != 64)) return type;

    switch (image().platform().architecture()->getRegisterClass(access->memoryLocation())) {
        case arch::Architecture::INTEGER_REGISTER:
            return type->isFloat() ? tree().makeIntegerType(type->size(), true) : type;
        case arch::Architecture::FLOAT_REGISTER:
            return type->isFloat() ? type : tree().makeFloatType(type->size());
        case arch::Architecture::ANY_REGISTER:
            break;
    }
    return type;
}

likec::VariableDeclaration *CodeGenerator::makeGlobalVariableDeclaration(const vars::Variable *variable) {
    assert(variable != nullptr);
    assert(variable->isGlobal());

    if (auto result = nc::find(variableDeclarations_, variable)) {
        return result;
    } else {
        auto type = makeVariableType(variable);
        auto initialValue = makeInitialValue(variable->memoryLocation(), type);
        auto nameAndComment = nameGenerator().getGlobalVariableName(variable->memoryLocation());

        auto declaration = std::make_unique<likec::VariableDeclaration>(
            std::move(nameAndComment.name()),
            type,
            std::move(initialValue));
        declaration->setComment(std::move(nameAndComment.comment()));

        result = declaration.get();
        tree().root()->addDeclaration(std::move(declaration));
        variableDeclarations_[variable] = result;

        return result;
    }
}

namespace {

/** Whether an address belongs to a table for the linker or unwinder. */
bool isLinkerTable(const image::Image &image, ByteAddr address) {
    const auto *section = image.getSectionContainingAddress(address);
    if (!section) return false;
    const auto &name = section->name();
    static const char *const tables[] = {".dynsym", ".dynstr", ".hash", ".interp", ".ARM.exidx", ".ARM.extab"};
    static const char *const prefixes[] = {".gnu.hash", ".gnu.version", ".rel.", ".rela.", ".relr.", ".note", ".eh_frame"};
    for (const char *table : tables) {
        if (name == QLatin1String(table)) return true;
    }
    for (const char *prefix : prefixes) {
        if (name.startsWith(QLatin1String(prefix))) return true;
    }
    return false;
}

} // anonymous namespace

std::unique_ptr<likec::Expression> CodeGenerator::makeKnownAddress(ConstantValue value, bool isPointer) {
#ifdef NC_PREFER_FUNCTIONS_TO_CONSTANTS
    if (auto section = image().getSectionContainingAddress(value)) {
        if (section->isCode()) {
            // Bit 0 of a pointer to an ARM function selects Thumb state.
            auto address = static_cast<ByteAddr>(value);
            auto end = section->endAddr();
            if ((address & 1) && section->codeMode(address - 1, end) == image::CodeMode::Thumb) --address;
            if (auto functionDeclaration = makeFunctionDeclaration(address)) {
                return std::make_unique<likec::FunctionIdentifier>(functionDeclaration);
            }
        }
    }
#endif

#ifdef NC_PREFER_CSTRINGS_TO_CONSTANTS
    // Shared libraries start at address zero, so any small number is also
    // the address of a symbol name or a hash bucket. Code never refers to
    // these tables. An address computed as an integer must also start a
    // string, not point into the middle of one.
    auto startsString = [&]() {
        const auto previous = image::Reader(&image()).readInt<uint8_t>(value - 1, 1, ByteOrder::LittleEndian);
        return !previous || *previous == 0;
    };
    if (!isLinkerTable(image(), value) && !jumpTables().count(value) && (isPointer || startsString())) {
        auto isAscii = [](const QString &string) -> bool {
            foreach (QChar c, string) {
                if (c >= 0x80 || (c < 0x20 && c != '\r' && c != '\n' && c != '\t')) {
                    return false;
                }
            }
            return true;
        };

        QString string = image::Reader(&image()).readAsciizString(value, 1024);

        if (!string.isEmpty() && isAscii(string)) {
            return std::make_unique<likec::String>(string);
        }
    }
#endif

    return nullptr;
}

const std::set<ByteAddr> &CodeGenerator::jumpTables() {
    if (!jumpTables_) {
        jumpTables_ = std::set<ByteAddr>();
        foreach (const auto &functionAndDataflow, dataflows()) {
            foreach (const auto *basicBlock, functionAndDataflow.first->basicBlocks()) {
                const auto *jump = basicBlock->getJump();
                if (!jump || !jump->thenTarget().table() || !jump->thenTarget().address()) continue;
                if (const auto access = misc::recognizeJumpTableAccess(jump->thenTarget().address(), *functionAndDataflow.second)) {
                    jumpTables_->insert(access.entry.base());
                }
            }
        }
    }
    return *jumpTables_;
}

const std::set<ByteAddr> &CodeGenerator::dataAddresses() {
    if (dataAddresses_.empty()) {
        const bool isAArch64 = image().platform().architecture()->name() == QLatin1String("aarch64");
        // The address of a page is only a part of an address.
        const ByteAddr pageMask = 0xfff;
        foreach (const auto &functionAndDataflow, dataflows()) {
            foreach (const auto &termAndValue, functionAndDataflow.second->term2value()) {
                const auto &value = termAndValue.second->abstractValue();
                const auto *term = termAndValue.first;
                if (value.size() != tree().pointerSize() || !value.isConcrete() || !(term->isRead() || term->isWrite())) continue;
                const auto address = static_cast<ByteAddr>(value.asConcrete().value());
                if (!(address & pageMask) || dataAddresses_.count(address) || !image().getSectionContainingAddress(address) ||
                    (isAArch64 && !dflow::mayBeAddress(term, *functionAndDataflow.second))) continue;
                dataAddresses_.insert(address);
            }
        }
        foreach (const auto *symbol, image().symbols()) {
            if (symbol->value()) dataAddresses_.insert(static_cast<ByteAddr>(*symbol->value()));
        }
        dataAddresses_.insert(0);
    }
    return dataAddresses_;
}

likec::VariableDeclaration *CodeGenerator::makeConstantTable(ByteAddr address, const likec::Type *elementType,
                                                             const boost::optional<ByteSize> &size) {
    assert(elementType != nullptr);

    /* Nobody reads a longer listing. */
    const std::size_t maxLength = 1024;

    const auto *section = image().getSectionContainingAddress(address);
    if (!section || isLinkerTable(image(), address)) return nullptr;

    // Another object starts at the next address that the program uses.
    const auto next = dataAddresses().upper_bound(address);
    ByteSize available = section->endAddr() - address;
    if (next != dataAddresses().end()) available = std::min(available, *next - address);
    if (size) available = std::min(available, *size);

    auto i = constantTables_.find(address);
    if (i == constantTables_.end()) {
        const ByteSize elementSize = elementType->size() / CHAR_BIT;
        if (available < elementSize || !image().readConstant(address, elementSize) ||
            static_cast<std::size_t>(available / elementSize) > maxLength) return nullptr;

        if (elementType->size() == tree().pointerSize() && !elementType->isFloat()) {
            const auto first = makeKnownAddress(*image().readConstant(address, elementSize), true);
            if (first && first->is<likec::String>()) {
                elementType = tree().makePointerType(tree().makeIntegerType(CHAR_BIT, false));
            }
        }

        auto nameAndComment = nameGenerator().getGlobalVariableName(address);
        auto declaration = std::make_unique<likec::VariableDeclaration>(
            std::move(nameAndComment.name()), tree().makeArrayType(elementType, 1));
        declaration->setComment(std::move(nameAndComment.comment()));
        i = constantTables_.insert(std::make_pair(address, declaration.get())).first;
        tree().root()->addDeclaration(std::move(declaration));
    }

    // Different accesses can prove different sizes.
    auto *declaration = i->second;
    const auto *type = declaration->type()->as<likec::PointerType>()->as<likec::ArrayType>();
    const ByteSize elementSize = type->elementType()->size() / CHAR_BIT;
    auto length = type->length();
    while (length < maxLength && static_cast<ByteSize>(length) * elementSize < available &&
           image().readConstant(address + length * elementSize, elementSize)) ++length;
    if (length != type->length()) declaration->setType(tree().makeArrayType(type->elementType(), length));
    return declaration;
}

void CodeGenerator::fillConstantTables() {
    foreach (const auto &addressAndDeclaration, constantTables_) {
        auto *declaration = addressAndDeclaration.second;
        const auto *type = declaration->type()->as<likec::PointerType>()->as<likec::ArrayType>();
        const ByteSize elementSize = type->elementType()->size() / CHAR_BIT;

        std::vector<ConstantValue> values;
        for (std::size_t i = 0; i < type->length(); ++i) {
            const auto value = image().readConstant(addressAndDeclaration.first + i * elementSize, elementSize);
            assert(value);
            values.push_back(*value);
        }

        // A table of pointers contains nothing else.
        std::vector<std::unique_ptr<likec::Expression>> pointers;
        if (type->elementType()->size() == tree().pointerSize() && !type->elementType()->isFloat()) {
            foreach (ConstantValue value, values) {
                auto pointer = value ? makeKnownAddress(value, true) : std::make_unique<likec::IntegerConstant>(
                    SizedValue(tree().pointerSize(), 0), tree().makeIntegerType(tree().pointerSize(), true));
                if (!pointer) break;
                pointers.push_back(std::move(pointer));
            }
            const bool strings = std::any_of(pointers.begin(), pointers.end(),
                [](const std::unique_ptr<likec::Expression> &pointer) { return !pointer->is<likec::IntegerConstant>(); });
            if (pointers.size() != values.size() || !strings) pointers.clear();
        }

        auto list = std::make_unique<likec::InitializerList>(type);
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (!pointers.empty()) {
                const bool isNull = pointers[i]->is<likec::IntegerConstant>();
                list->addElement(isNull ? std::move(pointers[i]) : std::make_unique<likec::Typecast>(
                    likec::Typecast::REINTERPRET_CAST, type->elementType(), std::move(pointers[i])));
            } else {
                list->addElement(makeInitialValue(MemoryLocation(MemoryDomain::MEMORY,
                    (addressAndDeclaration.first + i * elementSize) * CHAR_BIT, type->elementType()->size()), type->elementType()));
            }
        }
        declaration->initialValue() = std::move(list);
        declaration->setConstant(!type->elementType()->isPointer());
    }
}

std::unique_ptr<likec::Expression> CodeGenerator::makeInitialValue(const MemoryLocation &memoryLocation, const likec::Type *type) {
    assert(memoryLocation);
    assert(type != nullptr);

    if (memoryLocation.domain() == MemoryDomain::MEMORY &&
        memoryLocation.addr() % CHAR_BIT == 0 &&
        memoryLocation.size() % CHAR_BIT == 0 &&
        type->isScalar())
    {
        ByteAddr addr = memoryLocation.addr() / CHAR_BIT;
        ByteSize size = memoryLocation.size() / CHAR_BIT;

        if (auto value = image::Reader(&image()).readInt<ConstantValue>(
                addr, size, image().platform().architecture()->getByteOrder(MemoryDomain::MEMORY))) {
            if (auto integerType = type->as<likec::IntegerType>()) {
                return std::make_unique<likec::IntegerConstant>(*value, integerType);
            } else if (type->isFloat() && (type->size() == 32 || type->size() == 64)) {
                return std::make_unique<likec::FloatingConstant>(SizedValue(type->size(), *value),
                                                                type->as<likec::FloatType>());
            } else {
                return std::make_unique<likec::Typecast>(
                    likec::Typecast::REINTERPRET_CAST,
                    type,
                    std::make_unique<likec::IntegerConstant>(*value, tree().makeIntegerType(type->size(), true)));
            }
        }
    }

    return nullptr;
}

likec::FunctionDeclaration *CodeGenerator::makeFunctionDeclaration(ByteAddr addr) {
    auto signature = signatures().getSignature(addr).get();
    if (!signature) {
        return nullptr;
    }

    if (auto declaration = nc::find(signature2declaration_, signature)) {
        return declaration;
    }

    DeclarationGenerator generator(*this, calling::EntryAddress(addr), signature);
    tree().root()->addDeclaration(generator.createDeclaration());
    return generator.declaration();
}

likec::FunctionDefinition *CodeGenerator::makeFunctionDefinition(const Function *function) {
    DefinitionGenerator generator(*this, function, cancellationToken());
    tree().root()->addDeclaration(generator.createDefinition());
    return generator.definition();
}

void CodeGenerator::setFunctionDeclaration(const calling::FunctionSignature *signature, likec::FunctionDeclaration *declaration) {
    assert(signature != nullptr);
    assert(declaration != nullptr);

    auto &currentDeclaration = signature2declaration_[signature];
    if (currentDeclaration == nullptr) {
        currentDeclaration = declaration;
    } else {
        declaration->setFirstDeclaration(currentDeclaration);
    }
}

} // namespace cgen
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

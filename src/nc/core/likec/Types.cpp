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

#include "Types.h"

#include <QTextStream>

#include "FunctionPointerType.h"
#include "StructTypeDeclaration.h"

namespace nc {
namespace core {
namespace likec {

void printDeclarator(QTextStream &out, const Type *type, const std::function<void()> &name) {
    if (const auto *pointer = type->as<PointerType>()) {
        if (const auto *array = pointer->as<ArrayType>()) {
            printDeclarator(out, array->elementType(), [&] {
                if (name) {
                    name();
                }
                out << '[' << array->length() << ']';
            });
        } else {
            const auto *pointee = pointer->pointeeType()->as<PointerType>();
            const bool group = pointee && pointee->is<ArrayType>();
            printDeclarator(out, pointer->pointeeType(), [&] {
                out << (group ? "(*" : "*");
                if (name) {
                    name();
                }
                if (group) {
                    out << ')';
                }
            });
        }
    } else if (const auto *function = type->as<FunctionPointerType>()) {
        printDeclarator(out, function->returnType(), [&] {
            out << "(*";
            if (name) {
                name();
            }
            out << ")(";
            bool comma = false;
            for (const auto *argument : function->argumentTypes()) {
                if (comma) {
                    out << ", ";
                }
                printDeclarator(out, argument);
                comma = true;
            }
            if (function->variadic()) {
                out << (comma ? ", ..." : "...");
            }
            out << ')';
        });
    } else {
        out << *type;
        if (name) {
            out << ' ';
            name();
        }
    }
}

void ErroneousType::print(QTextStream &out) const {
    out << "<erroneous type>";
}

void VoidType::print(QTextStream &out) const {
    out << "void";
}

void IntegerType::print(QTextStream &out) const {
    if (size() == 8) {
        if (isUnsigned()) {
            out << "unsigned";
        } else {
            out << "signed";
        }
        out << " char";
    } else {
        if (isUnsigned()) {
            out << 'u';
        }
        out << "int" << size() << "_t";
    }
}

void FloatType::print(QTextStream &out) const {
    if (size() == 32) out << "float";
    else if (size() == 64) out << "double";
    else out << "float" << size();
}

void PointerType::print(QTextStream &out) const {
    printDeclarator(out, this);
}

void ArrayType::print(QTextStream &out) const {
    printDeclarator(out, this);
}

void StructType::print(QTextStream &out) const {
    out << "struct " << typeDeclaration_->identifier();
}

} // namespace likec
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

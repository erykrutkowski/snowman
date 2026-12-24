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

#include <nc/common/Types.h>

#include "ArrayAccess.h"

namespace nc {
namespace core {
namespace ir {

class BasicBlock;
class Jump;
class Term;

namespace dflow {
    class Dataflow;
}

namespace misc {

class BoundsCheck;

/**
 * Computation of a jump address from a table entry:
 *
 *     target = base + (extend(table[index]) << shift)
 *
 * Absolute tables have a zero base and store complete addresses.
 */
struct JumpTableAccess {
    ArrayAccess entry;          ///< Address of the table entry.
    ConstantValue base = 0;     ///< Address added to every entry.
    SmallBitSize entrySize = 0; ///< Size of an entry in bits.
    SmallBitSize shift = 0;     ///< Left shift applied to an extended entry.
    bool isSigned = false;      ///< Whether a narrow entry is sign-extended.
    bool relative = false;      ///< Whether entries are offsets from the base.

    operator const void*() const { return entry; }
};

/**
 * Parses an expression of the form [base + stride * index], with constant base and stride.
 *
 * \param[in] term      Valid pointer to a term.
 * \param[in] dataflow  Dataflow information.
 *
 * \returns Valid indexing expression if the term has a form like [a+b*x].
 *          Otherwise, an invalid descriptors is returned.
 */
ArrayAccess recognizeArrayAccess(const Term *term, const dflow::Dataflow &dataflow);

/**
 * Parses a jump of the form "if (index <= maxValue) then goto ifPassed else goto ifFailed",
 * with constant maxValue.
 *
 * \param[in] jump      Valid pointer to a jump.
 * \param[in] ifPassed  Valid pointer to the basic block getting control if the bounds check passes.
 * \param[in] dataflow  Dataflow information.
 *
 * \return Valid bounds check description if the jump implements a check like "x <= c".
 *         Otherwise, an invalid descriptor is returned.
 */
BoundsCheck recognizeBoundsCheck(const Jump *jump, const BasicBlock *ifPassed, const dflow::Dataflow &dataflow);

/**
 * Parses the address of an indirect jump through a table of absolute
 * addresses or of offsets from a constant base.
 *
 * \param[in] target    Valid pointer to the term representing a jump address.
 * \param[in] dataflow  Dataflow information.
 *
 * \return Description of the access, invalid if the term has another form.
 */
JumpTableAccess recognizeJumpTableAccess(const Term *target, const dflow::Dataflow &dataflow);

/**
 * \param[in] jump      Valid pointer to a jump.
 * \param[in] dataflow  Dataflow information.
 *
 * \return The basic block to which a jump through a table always goes because
 *         its index is a known value. Otherwise, nullptr.
 */
const BasicBlock *getOnlyTableTarget(const Jump *jump, const dflow::Dataflow &dataflow);

/**
 * \param[in] first     Valid pointer to a term.
 * \param[in] second    Valid pointer to a term.
 * \param[in] dataflow  Dataflow information.
 *
 * \return True if both terms are copies of the same value, perhaps with a
 *         different number of leading zero bits.
 */
bool isSameIndex(const Term *first, const Term *second, const dflow::Dataflow &dataflow);

}}}} // namespace nc::core::ir::misc

/* vim:set et sts=4 sw=4: */

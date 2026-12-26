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

#include "Dataflow.h"

#include <climits>
#include <iterator>

#include <nc/common/Foreach.h>

#include "Value.h"

namespace nc {
namespace core {
namespace ir {
namespace dflow {

Dataflow::Dataflow() {}

Dataflow::~Dataflow() {}

Value *Dataflow::getValue(const Term *term) {
    assert(term != nullptr);

    if (auto source = term->source()) {
        term = source;
    }

    auto &result = term2value_[term];
    if (!result) {
        result.reset(new Value(term->size()));
    }
    return result.get();
}

const Value *Dataflow::getValue(const Term *term) const {
    return const_cast<Dataflow *>(this)->getValue(term);
}

bool Dataflow::isInFrameObject(const MemoryLocation &memoryLocation) const {
    if (frameObjects_.empty() || !memoryLocation || memoryLocation.domain() != MemoryDomain::STACK) return false;

    // The objects are ordered and do not overlap. Find the first one that
    // ends after the beginning of the location.
    foreach (const auto &object, frameObjects_) {
        if (object.second * CHAR_BIT > memoryLocation.addr()) return object.first * CHAR_BIT < memoryLocation.endAddr();
    }
    return false;
}

boost::optional<ByteSize> Dataflow::getPointedFrameObject(const Term *term) const {
    if (frameObjects_.empty()) return boost::none;
    const auto *value = getValue(term);
    if (!value->isStackOffset()) return boost::none;

    auto i = frameObjects_.upper_bound(value->stackOffset());
    if (i == frameObjects_.begin() || std::prev(i)->second < value->stackOffset()) return boost::none;
    return std::prev(i)->first;
}

bool Dataflow::isSharedVariableAddress(const Term *term) const {
    if (!term->isRead()) return false;
    if (getPointedFrameObject(term)) return true;
    if (sharedVariables_.empty()) return false;
    const auto *value = getValue(term);
    return value->isStackOffset() && sharedVariables_.count(value->stackOffset());
}

} // namespace dflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

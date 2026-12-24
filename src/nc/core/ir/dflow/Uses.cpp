/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Uses.h"

#include <algorithm>

#include <nc/common/Foreach.h>

#include <nc/core/ir/Term.h>

#include "Dataflow.h"

namespace nc {
namespace core {
namespace ir {
namespace dflow {

Uses::Uses(const Dataflow &dataflow) {
    foreach (auto &termAndDefinitions, dataflow.term2definitions()) {
        foreach (const auto &chunk, termAndDefinitions.second.chunks()) {
            foreach (const Term *definition, chunk.definitions()) {
                if (!definition->isWrite()) continue;
                term2uses_[definition].push_back(Use(chunk.location(), termAndDefinitions.first));
            }
        }
    }
    foreach (const auto &termAndEscape, dataflow.escapes()) {
        foreach (const auto &definition, termAndEscape.second.definitions) {
            term2uses_[definition.second].push_back(Use(definition.first, termAndEscape.first));
        }
    }
    foreach (auto &termAndUses, term2uses_) {
        std::sort(termAndUses.second.begin(), termAndUses.second.end(), [](const Use &a, const Use &b) {
            return a.term() != b.term() ? TermLess()(a.term(), b.term()) : a.location() < b.location();
        });
    }
}

} // namespace dflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

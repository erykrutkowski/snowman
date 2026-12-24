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

#include "VariableAnalyzer.h"

#include <algorithm>
#include <climits>
#include <map>

#include <boost/unordered_map.hpp>

#include <nc/common/DisjointSet.h>
#include <nc/common/Foreach.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Architecture.h>
#include <nc/core/ir/Term.h>
#include <nc/core/ir/dflow/Dataflow.h>
#include <nc/core/ir/dflow/Dataflows.h>

#include "Variables.h"

namespace nc {
namespace core {
namespace ir {
namespace vars {

namespace {

class TermSet;
class TermSet: public DisjointSet<TermSet> {};

} // anonymous namespace

void VariableAnalyzer::analyze() {
    std::vector<Variable::TermAndLocation> globalMemoryAccesses;

    /*
     * Reconstruct local variables.
     */
    foreach (const auto &functionAndDataflow, dataflows_) {
        const auto &dataflow = *functionAndDataflow.second;

        std::map<const Term *, std::unique_ptr<TermSet>, TermLess> term2set;
        std::map<const Term *, MemoryLocation, TermLess> frameAccesses;

        /*
         * Make a set for each read or write term which has a memory location.
         */
        foreach (const auto &termAndLocation, dataflow.term2location()) {
            const auto &term = termAndLocation.first;
            const auto &location = termAndLocation.second;

            if ((term->isRead() || term->isWrite()) && location) {
                if (architecture_->isGlobalMemory(location)) {
                    globalMemoryAccesses.push_back(Variable::TermAndLocation(term, location));
                } else if (dataflow.isInFrameObject(location)) {
                    frameAccesses[term] = location;
                } else {
                    term2set[term] = std::make_unique<TermSet>();
                }
            }
        }

        /*
         * Join sets of definitions and uses.
         */
        foreach (auto &pair, term2set) {
            auto term = pair.first;

            if (term->isRead()) {
                auto termSet = pair.second.get();

                foreach (const auto &chunk, dataflow.getDefinitions(term).chunks()) {
                    foreach (const Term *def, chunk.definitions()) {
                        if (!def->isWrite()) continue;
                        assert(dataflow.getMemoryLocation(term).overlaps(dataflow.getMemoryLocation(def)));
                        termSet->unionSet(term2set[def].get());
                    }
                }
            }
        }

        /*
         * There is only one variable at an address that a pointer refers to.
         */
        std::map<BitAddr, TermSet *> sharedVariables;
        foreach (auto &pair, term2set) {
            const auto &location = dataflow.getMemoryLocation(pair.first);
            if (location.domain() == MemoryDomain::STACK && location.addr() % CHAR_BIT == 0 &&
                dataflow.sharedVariables().count(location.addr() / CHAR_BIT)) {
                auto &termSet = sharedVariables[location.addr()];
                if (termSet) termSet->unionSet(pair.second.get());
                else termSet = pair.second.get();
            }
        }

        /*
         * Compute the terms belonging to each set.
         */
        boost::unordered_map<TermSet *, std::size_t> set2index;
        std::vector<std::vector<Variable::TermAndLocation>> termsAndLocationsOfSets;
        foreach (auto &termAndSet, term2set) {
            const Term *term = termAndSet.first;
            TermSet *set = termAndSet.second->findSet();

            auto index = set2index.emplace(set, termsAndLocationsOfSets.size());
            if (index.second) termsAndLocationsOfSets.emplace_back();
            termsAndLocationsOfSets[index.first->second].push_back(
                Variable::TermAndLocation(term, dataflow.getMemoryLocation(term)));
        }

        /*
         * Create arrays and structures in the stack frame.
         */
        foreach (const auto &object, dataflow.frameObjects()) {
            const MemoryLocation location(MemoryDomain::STACK, object.first * CHAR_BIT, (object.second - object.first) * CHAR_BIT);
            std::vector<Variable::TermAndLocation> accesses;
            foreach (const auto &access, frameAccesses) {
                if (location.covers(access.second)) accesses.push_back(Variable::TermAndLocation(access.first, access.second));
            }
            variables_.addFrameObject(functionAndDataflow.first, object.first,
                std::make_unique<Variable>(Variable::LOCAL, std::move(accesses), location, true));
        }

        /*
         * Create local variables.
         */
        foreach (auto &termsAndLocations, termsAndLocationsOfSets) {
            variables_.addVariable(std::make_unique<Variable>(Variable::LOCAL, std::move(termsAndLocations)));
        }
    }

    /*
     * Reconstruct global variables.
     */
    if (!globalMemoryAccesses.empty()) {
        std::sort(globalMemoryAccesses.begin(), globalMemoryAccesses.end(),
            [](const Variable::TermAndLocation &a, const Variable::TermAndLocation &b) {
                if (a.location < b.location) return true;
                if (b.location < a.location) return false;
                return TermLess()(a.term, b.term);
            });

        auto begin = globalMemoryAccesses.begin();
        auto end = globalMemoryAccesses.end();

        MemoryLocation variableLocation = begin->location;

        for (auto i = std::next(begin); i != end; ++i) {
            if (!variableLocation.overlaps(i->location)) {
                variables_.addVariable(std::make_unique<Variable>(Variable::GLOBAL,
                    std::vector<Variable::TermAndLocation>(begin, i), variableLocation));
                begin = i;
                variableLocation = i->location;
            } else {
                variableLocation = MemoryLocation::merge(variableLocation, i->location);
            }
        }

        variables_.addVariable(std::make_unique<Variable>(Variable::GLOBAL,
            std::vector<Variable::TermAndLocation>(begin, end), variableLocation));
    }
}

} // namespace vars
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

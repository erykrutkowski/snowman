/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <nc/core/ir/FunctionMap.h>

#include "Graph.h"

namespace nc {
namespace core {
namespace ir {

namespace cflow {

/**
 * Mapping from a function to its structural graph.
 */
class Graphs: public FunctionMap<Graph> {};

} // namespace cflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <nc/core/ir/FunctionMap.h>

#include "Dataflow.h"

namespace nc {
namespace core {
namespace ir {

namespace dflow {

/**
 * Mapping from a function to its dataflow information.
 */
class Dataflows: public FunctionMap<Dataflow> {};

} // namespace dflow
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

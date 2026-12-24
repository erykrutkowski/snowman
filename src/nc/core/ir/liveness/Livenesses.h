/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <nc/core/ir/FunctionMap.h>

#include "Liveness.h"

namespace nc {
namespace core {
namespace ir {

namespace liveness {

/**
 * Mapping from a function to its liveness.
 */
class Livenesses: public FunctionMap<Liveness> {};

} // namespace liveness
} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

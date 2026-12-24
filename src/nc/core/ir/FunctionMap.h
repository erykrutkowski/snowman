/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <map>
#include <memory>

#include "Function.h"

namespace nc {
namespace core {
namespace ir {

/**
 * Orders functions by their creation, i.e. in the same way in each run.
 */
struct FunctionLess {
    bool operator()(const Function *a, const Function *b) const { return a->serial() < b->serial(); }
};

/**
 * Results of an analysis for each function.
 *
 * \tparam T Type of the result.
 */
template<class T>
class FunctionMap: public std::map<const Function *, std::unique_ptr<const T>, FunctionLess> {};

} // namespace ir
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

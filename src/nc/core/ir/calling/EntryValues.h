/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <functional>
#include <utility>
#include <vector>

#include <boost/unordered_map.hpp>

#include <nc/core/ir/MemoryLocation.h>

namespace nc {
namespace core {
namespace ir {

class Call;
class Function;
class Term;

namespace dflow {
    class Dataflow;
}

namespace calling {

class Convention;

/**
 * Finds out where an argument register still has its value from the function
 * entry.
 *
 * Reaching definitions alone cannot show this. A register overwritten by a
 * conditional move has just one definition afterwards, and the parameter it
 * would otherwise contain is lost. A call overwrites argument registers
 * without any definition at all.
 */
class EntryValues {
public:
    typedef std::pair<const Term *, MemoryLocation> Read;

    EntryValues() {}

    /**
     * \param[in] function      Valid pointer to a function.
     * \param[in] convention    Calling convention of the function.
     * \param[in] dataflow      Dataflow information for the function.
     * \param[in] preserves     Tells whether the callee certainly leaves a register alone.
     */
    EntryValues(const Function *function, const Convention &convention, const dflow::Dataflow &dataflow,
                const std::function<bool(const Call *, const MemoryLocation &)> &preserves);

    /** Reads of argument registers that can yield a value from the function entry. */
    const std::vector<Read> &reads() const { return reads_; }

    /**
     * \param[in] call          Valid pointer to a call.
     * \param[in] location      Location of an argument register.
     *
     * \return True if the register can still have its value from the entry.
     */
    bool isIntact(const Call *call, const MemoryLocation &location) const;

    /**
     * \param[in] call          Valid pointer to a call.
     * \param[in] location      Location of an argument register.
     *
     * \return False if the register has no meaningful value, because an
     *         earlier call has overwritten it and nothing wrote to it since.
     */
    bool isAvailable(const Call *call, const MemoryLocation &location) const;

private:
    std::vector<Read> reads_;
    boost::unordered_map<const Call *, std::vector<MemoryLocation>> intact_;
    boost::unordered_map<const Call *, std::vector<MemoryLocation>> clobbered_;
};

}}}} // namespace nc::core::ir::calling

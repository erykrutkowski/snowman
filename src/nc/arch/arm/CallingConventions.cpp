/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "CallingConventions.h"

#include <nc/common/make_unique.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>

#include "ArmArchitecture.h"
#include "ArmRegisters.h"

namespace nc {
namespace arch {
namespace arm {

DefaultCallingConvention::DefaultCallingConvention(bool useVfp):
    core::ir::calling::Convention(QLatin1String(useVfp ? "AAPCS-VFP" : "Default"))
{
    setStackPointer(ArmRegisters::sp()->memoryLocation());

    setFirstArgumentOffset(0);
    setArgumentAlignment(32);
    setPushedArguments(false);

    std::vector<core::ir::MemoryLocation> args;
    args.push_back(ArmRegisters::r0()->memoryLocation());
    args.push_back(ArmRegisters::r1()->memoryLocation());
    args.push_back(ArmRegisters::r2()->memoryLocation());
    args.push_back(ArmRegisters::r3()->memoryLocation());
    addArgumentGroup(std::move(args));
    addArgumentPair(ArmRegisters::r0()->memoryLocation().resized(64));
    addArgumentPair(ArmRegisters::r2()->memoryLocation().resized(64));

    addReturnValueLocation(ArmRegisters::r0()->memoryLocation());
    // The run-time library returns a quotient and a remainder in R0 to R3.
    addReturnValueExtension(ArmRegisters::r1()->memoryLocation());
    addReturnValueExtension(ArmRegisters::r2()->memoryLocation());
    addReturnValueExtension(ArmRegisters::r3()->memoryLocation());
    if (useVfp) {
        // S0..S15 and the overlapping even-aligned D0..D7.
        std::vector<core::ir::MemoryLocation> singles;
        for (int i = 0; i < 16; ++i) {
            const auto location = ArmRegisters::getRegister(ArmRegisters::S0 + i)->memoryLocation();
            singles.push_back(location);
            if (i % 2 == 0) addArgumentPair(location.resized(64));
        }
        addArgumentGroup(std::move(singles));
        addReturnValueLocation(ArmRegisters::s0()->memoryLocation());
    }

    addEnterStatement(std::make_unique<core::ir::Assignment>(
        std::make_unique<core::ir::MemoryLocationAccess>(ArmRegisters::lr()->memoryLocation()),
        std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::RETURN_ADDRESS, ArmRegisters::lr()->size())
    ));
}

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmArchitecture.h"

#include <nc/common/make_unique.h>

#include <nc/core/MasterAnalyzer.h>

#include "ArmDisassembler.h"
#include "ArmInstruction.h"
#include "ArmInstructionAnalyzer.h"
#include "ArmRegisters.h"
#include "CallingConventions.h"

namespace nc {
namespace arch {
namespace arm {

ArmArchitecture::ArmArchitecture(ByteOrder byteOrder):
    byteOrder_(byteOrder)
{
    if (byteOrder == ByteOrder::LittleEndian) {
        setName(QLatin1String("arm-le"));
    } else {
        setName(QLatin1String("arm-be"));
    }
    setBitness(32);
    setMaxInstructionSize(ArmInstruction::maxSize());

    setRegisters(ArmRegisters::instance());

    static core::MasterAnalyzer masterAnalyzer;
    setMasterAnalyzer(&masterAnalyzer);

    addCallingConvention(std::make_unique<DefaultCallingConvention>());
    addCallingConvention(std::make_unique<DefaultCallingConvention>(true));
}

ArmArchitecture::~ArmArchitecture() {}

ByteOrder ArmArchitecture::getByteOrder(core::ir::Domain domain) const {
    if (domain == core::ir::MemoryDomain::MEMORY ||
        domain == core::ir::MemoryDomain::STACK)
    {
        return byteOrder_;
    }
    return ByteOrder::LittleEndian;
}

bool ArmArchitecture::isPreservedRegister(const core::ir::MemoryLocation &memoryLocation) const {
    const auto *reg = registers()->getRegister(memoryLocation);
    const QString name = reg ? reg->lowercaseName() : QString();
    bool valid = false;
    const int number = name.mid(1).toInt(&valid);
    if (!valid) return false;
    if (name[0] == QLatin1Char('r')) return number >= 4 && number <= 11;
    return name[0] == QLatin1Char('d') && number >= 8 && number <= 15;
}

std::unique_ptr<core::arch::Disassembler> ArmArchitecture::createDisassembler() const {
    return std::make_unique<ArmDisassembler>(this);
}

std::unique_ptr<core::irgen::InstructionAnalyzer> ArmArchitecture::createInstructionAnalyzer() const {
    return std::make_unique<ArmInstructionAnalyzer>(this);
}

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

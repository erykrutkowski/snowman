/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Arm64Architecture.h"

#include <nc/common/make_unique.h>
#include <nc/core/MasterAnalyzer.h>
#include <nc/core/arch/Disassembler.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/calling/Convention.h>

namespace nc { namespace arch { namespace arm64 {

uint32_t Instruction::encoding() const {
    const auto *b = bytes();
    return b[0] | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
}

// The bundled disassembler prints the older HINT names. Keep the actual
// instructions visible, including the distinction between keys A and B.
const char *Instruction::entryMarker() const {
    switch (encoding()) {
        case 0xd503233f: return "paciasp";
        case 0xd503237f: return "pacibsp";
        case 0xd503241f: return "bti";
        case 0xd503245f: return "bti c";
        case 0xd503249f: return "bti j";
        case 0xd50324df: return "bti jc";
        default: return nullptr;
    }
}

void Instruction::print(QTextStream &out) const {
    if (const char *marker = entryMarker()) {
        out << marker;
    } else if (encoding() == 0xd50323bf) {
        out << "autiasp";
    } else if (encoding() == 0xd50323ff) {
        out << "autibsp";
    } else if (decoded_) {
        CapstoneInstruction::print(out);
    } else if (isCtz()) {
        auto name = [&](unsigned index) -> QString {
            return QString(encoding() >> 31 ? "x" : "w") +
                   (index == 31 ? QString("zr") : QString::number(index));
        };
        out << "ctz " << name(encoding() & 31) << ", " << name((encoding() >> 5) & 31);
    } else {
        out << QString(".inst 0x%1").arg(encoding(), 8, 16, QChar('0'));
    }
}

Registers::Registers() {
#define REGISTER_TABLE <nc/arch/arm64/Arm64RegisterTable.i>
#include <nc/core/arch/RegistersConstructor.i>
}

namespace {

class Decoder final: public core::arch::Disassembler {
    core::arch::Capstone capstone_{CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN};

public:
    explicit Decoder(const Arm64Architecture *architecture): Disassembler(architecture) {}

    std::shared_ptr<core::arch::Instruction> disassembleSingleInstruction(
            ByteAddr pc, const void *buffer, ByteSize size) override {
        if ((pc & 3) || size < 4) {
            return nullptr;
        }
        auto decoded = capstone_.disassemble(pc, buffer, 4, 1);
        // A64 is fixed-width. Keep opaque words visible even when the bundled
        // Capstone revision predates their encoding.
        return std::make_shared<Instruction>(pc, buffer, decoded && decoded->size == 4);
    }
};

// AAPCS64 allocates scalar floating-point and integer arguments independently.
class ScalarConvention final: public core::ir::calling::Convention {
public:
    ScalarConvention(): Convention(QLatin1String("Default")) {
        setStackPointer(Registers::sp()->memoryLocation());
        setFirstArgumentOffset(0);
        setArgumentAlignment(64);
        std::vector<core::ir::MemoryLocation> args;
        for (int i = 0; i < 8; ++i) {
            args.push_back(Registers::getRegister(Registers::X0 + i)->memoryLocation());
        }
        addArgumentGroup(std::move(args));
        std::vector<core::ir::MemoryLocation> floats;
        for (int i = 0; i < 8; ++i) {
            floats.push_back(Registers::getRegister(Registers::D0 + i)->memoryLocation());
        }
        addArgumentGroup(std::move(floats));
        addReturnValueLocation(Registers::x0()->memoryLocation());
        addReturnValueLocation(Registers::d0()->memoryLocation());
        addEnterStatement(std::make_unique<core::ir::Assignment>(
            std::make_unique<core::ir::MemoryLocationAccess>(Registers::x30()->memoryLocation()),
            std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::RETURN_ADDRESS, 64)));
    }
};

} // namespace

Arm64Architecture::Arm64Architecture() {
    setName(QLatin1String("aarch64"));
    setBitness(64);
    setMaxInstructionSize(4);
    setRegisters(Registers::instance());
    static core::MasterAnalyzer analyzer;
    setMasterAnalyzer(&analyzer);
    addCallingConvention(std::make_unique<ScalarConvention>());
}

Arm64Architecture::~Arm64Architecture() = default;

std::unique_ptr<core::arch::Disassembler> Arm64Architecture::createDisassembler() const {
    return std::make_unique<Decoder>(this);
}

std::unique_ptr<core::irgen::InstructionAnalyzer> Arm64Architecture::createInstructionAnalyzer() const {
    return std::make_unique<Analyzer>(this);
}

}}} // namespace nc::arch::arm64

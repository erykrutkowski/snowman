/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/Capstone.h>
#include <nc/core/arch/CapstoneInstruction.h>
#include <nc/core/arch/Registers.h>
#include <nc/core/irgen/InstructionAnalyzer.h>

namespace nc { namespace arch { namespace arm64 {

class Arm64Architecture final: public core::arch::Architecture {
public:
    Arm64Architecture();
    ~Arm64Architecture() override;
    ByteOrder getByteOrder(core::ir::Domain) const override { return ByteOrder::LittleEndian; }
    std::unique_ptr<core::arch::Disassembler> createDisassembler() const override;
    std::unique_ptr<core::irgen::InstructionAnalyzer> createInstructionAnalyzer() const override;
    RegisterClass getRegisterClass(const core::ir::MemoryLocation &memoryLocation) const override;
    bool isPreservedRegister(const core::ir::MemoryLocation &memoryLocation) const override;
};

class Instruction final: public core::arch::CapstoneInstruction<CS_ARCH_ARM64, 4> {
    bool decoded_;

public:
    Instruction(ByteAddr pc, const void *bytes, bool decoded):
        CapstoneInstruction(CS_MODE_LITTLE_ENDIAN, pc, 4, bytes), decoded_(decoded) {}

    // The bundled Capstone predates FEAT_CSSC. Match only CTZ W/X.
    bool isCtz() const { return (encoding() & 0x7ffffc00) == 0x5ac01800; }
    const char *entryMarker() const;
    // AUTIASP, AUTIBSP and XPACLRI.
    bool isAuthentication() const {
        return encoding() == 0xd50323bf || encoding() == 0xd50323ff || encoding() == 0xd50320ff;
    }
    // Branches with pointer authentication, atomic memory operations and
    // LDAPR also came later. NDK libraries select them at run time.
    bool isAuthenticatedBranch() const;
    bool isAtomic() const;
    // Dot products and rounding multiply-accumulate.
    bool isVectorExtension() const;
    bool decoded() const { return decoded_ || isCtz() || isAuthenticatedBranch() || isAtomic() || isVectorExtension(); }
    bool isUnknown() const override;
    uint32_t encoding() const;
    void print(QTextStream &out) const override;
};

class Registers final: public core::arch::StaticRegisters<Registers> {
public:
    Registers();
#define REGISTER_TABLE <nc/arch/arm64/Arm64RegisterTable.i>
#include <nc/core/arch/Registers.i>
};

class Analyzer final: public core::irgen::InstructionAnalyzer {
    const Arm64Architecture *architecture_;

public:
    explicit Analyzer(const Arm64Architecture *architecture): architecture_(architecture) {}

private:
    void doCreateStatements(const core::arch::Instruction *instruction, core::ir::Program *program) override;
};

}}} // namespace nc::arch::arm64

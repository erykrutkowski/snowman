/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <memory>
#include <set>

#include <nc/core/arch/Capstone.h>
#include <nc/core/arch/Disassembler.h>

namespace nc {
namespace arch {
namespace arm {

class ArmArchitecture;

/**
 * Disassembler for ARM architecture.
 *
 * The section's mapping symbols select A32 or T32 for each range.
 */
class ArmDisassembler: public core::arch::Disassembler {
    std::unique_ptr<core::arch::Capstone> capstone_;
    int mode_;
    ByteAddr next_ = -1;

    /**
     * Stripped files have no mapping symbols. Compilers place constants and
     * switch tables after an instruction that does not fall through, and
     * refer to them relative to PC. Remember these references.
     */
    std::set<ByteAddr> literals_; ///< Addresses of 32-bit constants.
    std::set<ByteAddr> targets_;  ///< Targets of forward branches, which are code.
    ByteAddr dataAddr_ = -1;      ///< Address where data can start.
    ByteSize tableSize_ = 0;      ///< Size of the table starting there.
    ByteAddr boundAddr_ = -1;     ///< Address of the last comparison with a constant.
    unsigned boundRegister_ = 0;  ///< Register compared.
    unsigned bound_ = 0;          ///< The constant.

    void setCodeMode(core::image::CodeMode mode) override;
    ByteAddr skipData(ByteAddr pc) override;
    void visitInstruction(const core::arch::Instruction *instruction) override;

public:
    ArmDisassembler(const ArmArchitecture *architecture);

    virtual ~ArmDisassembler();

    std::shared_ptr<core::arch::Instruction> disassembleSingleInstruction(ByteAddr pc, const void *buffer, ByteSize size) override;
};

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

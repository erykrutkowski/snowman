/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <nc/core/arch/CapstoneInstruction.h>

namespace nc {
namespace arch {
namespace arm {

class ArmInstruction final: public core::arch::CapstoneInstruction<CS_ARCH_ARM, 4> {
    // Thumb IT predicates depend on the preceding stream. Preserve just the
    // context-sensitive decode information for printing and later IR passes.
    arm_cc condition_;
    bool updatesFlags_;
    bool it_;
    QString conditionalText_;

public:
    ArmInstruction(int mode, const cs_insn &insn, const void *bytes):
        CapstoneInstruction(mode, insn.address, insn.size, bytes),
        condition_(insn.detail->arm.cc), updatesFlags_(insn.detail->arm.update_flags),
        it_(insn.id == ARM_INS_IT)
    {
        if ((mode & CS_MODE_THUMB) && condition_ != ARM_CC_AL) {
            conditionalText_ = QString::fromLatin1(insn.mnemonic);
            if (*insn.op_str) conditionalText_ += QLatin1Char(' ') + QString::fromLatin1(insn.op_str);
        }
    }

    arm_cc condition() const { return condition_; }
    bool updatesFlags() const { return updatesFlags_; }
    bool isIT() const { return it_; }

    void print(QTextStream &out) const override {
        if (conditionalText_.isEmpty()) CapstoneInstruction::print(out);
        else out << conditionalText_;
    }
};

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

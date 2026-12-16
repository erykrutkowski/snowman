/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmDisassembler.h"

#include <nc/common/make_unique.h>
#include <nc/core/image/Section.h>

#include "ArmArchitecture.h"
#include "ArmInstruction.h"

namespace nc {
namespace arch {
namespace arm {

ArmDisassembler::ArmDisassembler(const ArmArchitecture *architecture):
    core::arch::Disassembler(architecture)
{
    mode_ = CS_MODE_ARM;
    if (architecture->byteOrder() == ByteOrder::LittleEndian) {
        mode_ |= CS_MODE_LITTLE_ENDIAN;
    } else if (architecture->byteOrder() == ByteOrder::BigEndian) {
        mode_ |= CS_MODE_BIG_ENDIAN;
    }
    capstone_ = std::make_unique<core::arch::Capstone>(CS_ARCH_ARM, mode_);
}

ArmDisassembler::~ArmDisassembler() {}

void ArmDisassembler::setCodeMode(core::image::CodeMode mode) {
    mode_ &= ~CS_MODE_THUMB;
    if (mode == core::image::CodeMode::Thumb) mode_ |= CS_MODE_THUMB;
    next_ = -1;
    if (mode != core::image::CodeMode::Thumb) capstone_->setMode(mode_);
}

std::shared_ptr<core::arch::Instruction> ArmDisassembler::disassembleSingleInstruction(ByteAddr pc, const void *buffer, ByteSize size) {
    const bool thumb = mode_ & CS_MODE_THUMB;
    if (pc & (thumb ? 1 : 3)) return nullptr;
    if (thumb && next_ != pc) {
        // A relocation, undecodable word or fresh range terminates IT state.
        capstone_ = std::make_unique<core::arch::Capstone>(CS_ARCH_ARM, mode_);
    }
    if (auto instr = capstone_->disassemble(pc, buffer, size, 1)) {
        next_ = pc + instr->size;
        return std::make_shared<ArmInstruction>(mode_, *instr, buffer);
    }
    return nullptr;
}

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmDisassembler.h"

#include <cstdint>

#include <nc/common/BitTwiddling.h>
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
    dataAddr_ = -1; // A symbol starts here.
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

ByteAddr ArmDisassembler::skipData(ByteAddr pc) {
    if (pc != dataAddr_) return pc;
    auto end = pc + tableSize_;
    tableSize_ = 0;
    targets_.erase(targets_.begin(), targets_.lower_bound(end));
    if (literals_.count(end) && !targets_.count(end)) {
        literals_.erase(literals_.begin(), literals_.upper_bound(end));
        end += 4;
    }
    dataAddr_ = end; // Constants usually follow one another.
    return end;
}

void ArmDisassembler::visitInstruction(const core::arch::Instruction *instruction) {
    const auto pc = instruction->addr();
    const auto end = instruction->endAddr();
    const auto *instr = static_cast<const ArmInstruction *>(instruction);
    const auto *bytes = instr->bytes();
    const bool big = mode_ & CS_MODE_BIG_ENDIAN;
    auto half = [&](int i) -> unsigned {
        return big ? (bytes[i] << 8) | bytes[i + 1] : (bytes[i + 1] << 8) | bytes[i];
    };
    auto addLiteral = [&](unsigned offset, bool add, bool pair) {
        const auto base = (pc + (mode_ & CS_MODE_THUMB ? 4 : 8)) & ~ByteAddr(3);
        const auto address = add ? base + offset : base - offset;
        if (address < end || address % 4) return;
        literals_.insert(address);
        if (pair) literals_.insert(address + 4);
    };
    auto addTarget = [&](std::uint32_t offset, int bits) {
        const ByteAddr target = pc + (mode_ & CS_MODE_THUMB ? 4 : 8) + signExtend<ConstantValue>(offset, bits);
        if (target >= end) targets_.insert(target);
    };
    auto setBound = [&](unsigned reg, unsigned value) {
        boundAddr_ = pc;
        boundRegister_ = reg;
        bound_ = value;
    };
    // A table starts right after the jump. Its size comes from a preceding
    // comparison of the same index.
    auto table = [&](unsigned index, unsigned entrySize) {
        if (boundRegister_ == index && boundAddr_ < pc && pc - boundAddr_ <= 24) {
            tableSize_ = (ByteSize(bound_ + 1) * entrySize + 1) & ~ByteSize(1);
        }
    };

    tableSize_ = 0;
    bool data = false; // Whether data can follow.
    if (mode_ & CS_MODE_THUMB) {
        const auto first = half(0);
        if (instruction->size() == 2) {
            if ((first & 0xf800) == 0x4800) addLiteral((first & 0xff) * 4, true, false);
            if ((first & 0xf800) == 0x2800) setBound((first >> 8) & 7, first & 0xff);
            if ((first & 0xf000) == 0xd000 && (first & 0xf00) < 0xe00) addTarget((first & 0xff) << 1, 9);
            if ((first & 0xf800) == 0xe000) addTarget((first & 0x7ff) << 1, 12);
            if ((first & 0xf500) == 0xb100) addTarget(((first >> 3) & 0x40) | ((first >> 2) & 0x3e), 8); // CBZ
            data = (first & 0xff87) == 0x4700 || (first & 0xff00) == 0xbd00 || (first & 0xf800) == 0xe000 ||
                   (first & 0xff87) == 0x4687 || (first & 0xff00) == 0xde00;
            // An alignment halfword before a literal is not an instruction.
            if (pc == dataAddr_ && (first == 0 || first == 0xbf00) && literals_.count(end)) data = true;
        } else {
            const auto second = half(2);
            const bool add = first & 0x80;
            if ((first & 0xff7f) == 0xf85f && (second >> 12) != 15) addLiteral(second & 0xfff, add, false);
            if ((first & 0xff3f) == 0xed1f && (second & 0xe00) == 0xa00) addLiteral((second & 0xff) * 4, add, second & 0x100);
            if ((first & 0xff7f) == 0xe95f) addLiteral((second & 0xff) * 4, add, true); // LDRD
            if ((first & 0xfff0) == 0xf1b0 && (second & 0xff00) == 0x0f00) setBound(first & 15, second & 0xff);
            if ((first & 0xf800) == 0xf000 && (second & 0x8000)) {
                const std::uint32_t s = (first >> 10) & 1, j1 = (second >> 13) & 1, j2 = (second >> 11) & 1;
                if (second & 0x5000) { // B.W, BL and BLX
                    addTarget((s << 24) | ((~(j1 ^ s) & 1) << 23) | ((~(j2 ^ s) & 1) << 22) |
                              ((first & 0x3ff) << 12) | ((second & 0x7ff) << 1), 25);
                } else if ((first & 0x380) != 0x380) { // B<c>.W
                    addTarget((s << 20) | (j2 << 19) | (j1 << 18) | ((first & 0x3f) << 12) | ((second & 0x7ff) << 1), 21);
                }
            }
            if (first == 0xe8df && (second & 0xffe0) == 0xf000) {
                table(second & 15, second & 0x10 ? 2 : 1);
                data = tableSize_ != 0;
            }
            data = data || ((first & 0xf800) == 0xf000 && (second & 0xd000) == 0x9000) || // B.W
                   ((first & 0xf800) == 0xf000 && (second & 0xc000) == 0xc000) ||         // BL, BLX
                   ((first & 0xffd0) == 0xe890 && (second & 0x8000)) ||                   // LDM {..., PC}
                   ((first & 0xffd0) == 0xe910 && (second & 0x8000)) ||
                   ((first & 0xff70) == 0xf850 && (second >> 12) == 15);                  // LDR PC
        }
    } else {
        const std::uint32_t word = big ? (half(0) << 16) | half(2) : (half(2) << 16) | half(0);
        const bool add = word & 0x00800000;
        const bool always = (word >> 28) == 14;
        if ((word & 0x0f7f0000) == 0x051f0000 && (word >> 28) != 15) addLiteral(word & 0xfff, add, false);
        if ((word & 0x0f3f0e00) == 0x0d1f0a00) addLiteral((word & 0xff) * 4, add, word & 0x100);
        if ((word & 0x0f7f00f0) == 0x014f00d0) addLiteral(((word >> 4) & 0xf0) | (word & 15), add, true); // LDRD
        if ((word & 0xfff0ff00) == 0xe3500000) setBound((word >> 16) & 15, word & 0xff);
        if ((word & 0x0e000000) == 0x0a000000 && (word >> 28) != 15) addTarget((word & 0xffffff) << 2, 26);
        data = always && ((word & 0x0ffffff0) == 0x012fff10 || (word & 0x0e000000) == 0x0a000000 ||
                          (word & 0x0e108000) == 0x08108000 || (word & 0x0c10f000) == 0x0410f000 ||
                          (word & 0x0ffff000) == 0x01a0f000);
        // ADD PC, table, offset. The index was used to load the offset.
        if ((word & 0xfff0fff0) == 0xe080f000) {
            table(boundRegister_, 4);
            data = tableSize_ != 0;
        }
    }
    dataAddr_ = data ? end : -1;
}

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

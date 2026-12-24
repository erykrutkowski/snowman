/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Disassembler.h"

#include <algorithm> /* std::max() */

#include <nc/core/image/ByteSource.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Relocation.h>
#include <nc/core/image/Section.h>

#include <nc/common/CancellationToken.h>

#include "Architecture.h"
#include "Instruction.h"

namespace nc {
namespace core {
namespace arch {

void Disassembler::disassemble(const image::Image *image, const image::ByteSource *source, ByteAddr begin, ByteAddr end, const InstructionCallback &callback, const CancellationToken &canceled) {
    assert(source != nullptr);
    assert(begin <= end);

    const SmallByteSize maxInstructionSize = architecture_->maxInstructionSize();
    const ByteSize bufferSize = std::min(ByteSize(std::max(65536, maxInstructionSize)), end - begin);
    const std::unique_ptr<char[]> buffer(new char[bufferSize]);

    auto bufferBegin = begin;
    auto bufferEnd = begin;
    const auto *section = dynamic_cast<const image::Section *>(source);
    auto modeEnd = begin;

    for (ByteAddr pc = begin; pc < end; canceled.poll()) {
        if (pc >= modeEnd) {
            modeEnd = end;
            auto mode = section ? section->codeMode(pc, modeEnd) : image::CodeMode::Default;
            if (mode == image::CodeMode::Data) {
                pc = modeEnd;
                continue;
            }
            setCodeMode(mode);
        }
        if (bufferEnd - pc < maxInstructionSize && bufferEnd < end) {
            bufferBegin = pc;
            bufferEnd = bufferBegin + source->readBytes(pc, buffer.get(), std::min(bufferSize, end - pc));
            if (bufferEnd <= pc) {
                break;
            }
        }

        const image::Relocation* reloc = image->getRelocation(pc);
        // If a relocation starts at a particular address it does make sense for there to be an instruction
        // there as well so skip over it
        if (reloc && reloc->size() > 0) {
            pc += std::min(reloc->size(), end - pc);
            continue;
        }

        const auto dataEnd = skipData(pc);
        if (dataEnd > pc) {
            pc = std::min(dataEnd, end);
            continue;
        }

        auto instruction = disassembleSingleInstruction(pc, buffer.get() + (pc - bufferBegin), std::min(modeEnd, bufferEnd) - pc);

        if (instruction) {
            assert(instruction->size() > 0);
            visitInstruction(instruction.get());
            pc = instruction->endAddr();
            callback(std::move(instruction));
        } else {
            ++pc;
        }
    }
}

std::shared_ptr<Instruction> Disassembler::disassembleSingleInstruction(ByteAddr pc, const image::ByteSource *source) {
    SmallByteSize maxInstructionSize = architecture_->maxInstructionSize();
    if (auto section = dynamic_cast<const image::Section *>(source)) {
        auto end = section->endAddr();
        auto mode = section->codeMode(pc, end);
        if (mode == image::CodeMode::Data || !section->containsAddress(pc)) return nullptr;
        setCodeMode(mode);
        maxInstructionSize = std::min<ByteSize>(maxInstructionSize, end - pc);
    } else {
        setCodeMode(image::CodeMode::Default);
    }
    const std::unique_ptr<char[]> buffer(new char[maxInstructionSize]);

    return disassembleSingleInstruction(
        pc,
        buffer.get(),
        source->readBytes(pc, buffer.get(), maxInstructionSize));
}

} // namespace arch
} // namespace core
} // namespace nc

/* vim:set et sts=4 sw=4: */

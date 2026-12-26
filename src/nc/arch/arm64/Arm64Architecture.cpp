/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Arm64Architecture.h"
#include "Arm64VectorDecoder.h"

#include <set>
#include <vector>

#include <nc/common/CancellationToken.h>
#include <nc/common/Foreach.h>
#include <nc/common/make_unique.h>
#include <nc/core/MasterAnalyzer.h>
#include <nc/core/arch/Disassembler.h>
#include <nc/core/image/ByteSource.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Symbol.h>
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

bool Instruction::isAuthenticatedBranch() const {
    const auto word = encoding();
    return word == 0xd65f0bff || word == 0xd65f0fff ||                                    // RETAA, RETAB
           (word & 0xffdff81f) == 0xd61f081f ||                                           // BRAAZ, BLRAAZ, ...
           (word & 0xffdff800) == 0xd71f0800;                                             // BRAA, BLRAA, ...
}

bool Instruction::isAtomic() const {
    const auto word = encoding();
    return ((word & 0x3f208c00) == 0x38200000 && ((word >> 12) & 7) < 4) || // LDADD, LDCLR, LDEOR, LDSET
           (word & 0x3f20fc00) == 0x38208000 ||                             // SWP
           (word & 0x3ffffc00) == 0x38bfc000 ||                             // LDAPR
           (word & 0x3fa07c00) == 0x08a07c00;                               // CAS
}

bool Instruction::isVectorExtension() const {
    VectorOperation operation;
    if (!decodeVectorOperation(encoding(), operation)) return false;
    const std::string name = operation.name;
    return name == "vdot" || name == "vqrdmlah" || name == "vqrdmlsh";
}

static QString vectorExtensionToString(std::uint32_t word) {
    VectorOperation operation;
    decodeVectorOperation(word, operation);
    const std::string name = operation.name;
    const bool dot = name == "vdot", full = word & (1u << 30);
    const QString letter = operation.size == 16 ? "h" : "s";
    auto reg = [&](unsigned index, bool source) -> QString {
        const QString number = QString::number(index);
        if (operation.scalar) return letter + number;
        return "v" + number + "." + (source && dot ? QString(full ? "16b" : "8b") :
            QString::number((full ? 128 : 64) / operation.size) + letter);
    };
    const QString last = operation.lane < 0 ? reg((word >> 16) & 31, true) :
        QString("v%1.%2[%3]").arg(operation.laneRegister).arg(dot ? "4b" : letter).arg(operation.lane);
    return QString(dot ? (word & (1u << 29) ? "udot" : "sdot") : name == "vqrdmlah" ? "sqrdmlah" : "sqrdmlsh") + " " +
        reg(word & 31, false) + ", " + reg((word >> 5) & 31, true) + ", " + last;
}

// Assembler spelling for the additions the bundled disassembler lacks.
static QString extensionToString(std::uint32_t word) {
    auto reg = [](unsigned index, bool wide, bool stack = false) -> QString {
        if (index == 31) return stack ? "sp" : wide ? "xzr" : "wzr";
        return QString(wide ? "x" : "w") + QString::number(index);
    };
    const unsigned rd = word & 31, rn = (word >> 5) & 31, rm = (word >> 16) & 31;
    if ((word & 0xfe000000) == 0xd6000000) {
        const char key = word & 0x400 ? 'b' : 'a';
        if ((word & 0xffffdfff & 0xfffffbff) == 0xd65f0bff) return QString("reta%1").arg(key);
        const char *name = word & 0x200000 ? "blra" : "bra";
        if (!(word & 0x01000000)) return QString("%1%2z %3").arg(name).arg(key).arg(reg(rn, true));
        return QString("%1%2 %3, %4").arg(name).arg(key).arg(reg(rn, true), reg(rd, true, true));
    }
    const unsigned size = word >> 30;
    const bool wide = size == 3;
    const QString address = "[" + reg(rn, true, true) + "]";
    const QString suffix = size == 0 ? "b" : size == 1 ? "h" : "";
    if ((word & 0x3ffffc00) == 0x38bfc000) return "ldapr" + suffix + " " + reg(rd, wide) + ", " + address;
    QString name, order;
    if (word & 0x10000000) {
        static const char *const names[] = {"ldadd", "ldclr", "ldeor", "ldset"};
        name = word & 0x8000 ? "swp" : names[(word >> 12) & 3];
        order = QString(word & 0x800000 ? "a" : "") + (word & 0x400000 ? "l" : "");
    } else {
        name = "cas";
        order = QString(word & 0x400000 ? "a" : "") + (word & 0x8000 ? "l" : "");
    }
    return name + order + suffix + " " + reg(rm, wide) + ", " + reg(rd, wide) + ", " + address;
}

bool Instruction::isUnknown() const {
    const auto word = encoding();
    if (decoded() || entryMarker() || isAuthentication()) {
        // UDF, which includes a zero word, is never the start of a function.
        return !(word >> 16);
    }
    // SVE, SME and vector instructions can be newer than the disassembler.
    const unsigned group = (word >> 25) & 15;
    const bool scalable = group == 2 || (group == 0 && word > 0x80000000);
    const bool vector = (word & 0x9f000000) == 0x0e000000 || (word & 0xff000000) == 0xce000000;
    return !scalable && !vector;
}

void Instruction::print(QTextStream &out) const {
    if (const char *marker = entryMarker()) {
        out << marker;
    } else if (isAuthentication()) {
        out << (encoding() == 0xd50323bf ? "autiasp" : encoding() == 0xd50323ff ? "autibsp" : "xpaclri");
    } else if (decoded_) {
        CapstoneInstruction::print(out);
    } else if (isCtz()) {
        auto name = [&](unsigned index) -> QString {
            return QString(encoding() >> 31 ? "x" : "w") +
                   (index == 31 ? QString("zr") : QString::number(index));
        };
        out << "ctz " << name(encoding() & 31) << ", " << name((encoding() >> 5) & 31);
    } else if (isAuthenticatedBranch() || isAtomic()) {
        out << extensionToString(encoding());
    } else if (isVectorExtension()) {
        out << vectorExtensionToString(encoding());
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

    void disassemble(const core::image::Image *image, const core::image::ByteSource *source, ByteAddr begin, ByteAddr end,
                     const InstructionCallback &callback, const CancellationToken &canceled) override {
        source_ = source;
        end_ = end;
        canBeData_ = true;
        code_.clear();
        foreach (const auto &range, image->functionRanges()) code_.insert(range.first);
        foreach (const auto *symbol, image->symbols()) {
            if (symbol->type() == core::image::SymbolType::FUNCTION && symbol->value()) code_.insert(*symbol->value());
        }
        std::vector<std::uint8_t> words(1 << 16);
        for (ByteAddr pc = (begin + 3) & ~ByteAddr(3); pc < end; pc += words.size()) {
            canceled.poll();
            const auto size = source->readBytes(pc, words.data(), std::min<ByteSize>(words.size(), end - pc));
            for (ByteSize i = 0; i + 4 <= size; i += 4) {
                const auto word = readWord(&words[i]);
                if ((word & 0x7c000000) == 0x14000000) code_.insert(pc + i + getBranchOffset(word)); // B, BL
            }
        }
        Disassembler::disassemble(image, source, begin, end, callback, canceled);
        source_ = nullptr;
    }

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

private:
    const core::image::ByteSource *source_ = nullptr;
    ByteAddr end_ = 0;
    bool canBeData_ = false; ///< Whether the last instruction does not go on with the next one.
    std::set<ByteAddr> code_; ///< Known functions and targets of branches.

    static std::uint32_t readWord(const std::uint8_t *bytes) {
        return bytes[0] | bytes[1] << 8 | bytes[2] << 16 | static_cast<std::uint32_t>(bytes[3]) << 24;
    }

    /** \return Distance of the target of a direct branch, or zero for another instruction. */
    static ByteSize getBranchOffset(std::uint32_t word) {
        auto extend = [](std::uint32_t value, int size) {
            return (static_cast<ByteSize>(value & ((1u << size) - 1)) ^ (ByteSize(1) << (size - 1))) - (ByteSize(1) << (size - 1));
        };
        if ((word & 0x7c000000) == 0x14000000) return extend(word, 26) * 4;                                       // B, BL
        if ((word & 0xff000010) == 0x54000000 || (word & 0x7e000000) == 0x34000000) return extend(word >> 5, 19) * 4; // B.cond, CBZ
        if ((word & 0x7e000000) == 0x36000000) return extend(word >> 5, 14) * 4;                                  // TBZ, TBNZ
        return 0;
    }

    void visitInstruction(const core::arch::Instruction *instruction) override {
        const auto word = static_cast<const Instruction *>(instruction)->encoding();
        if (const auto offset = getBranchOffset(word)) code_.insert(instruction->addr() + offset);
        canBeData_ = (word & 0xfc000000) == 0x14000000 ||                                  // B
                     (word & 0xff9ff81f) == 0xd61f0000 || (word & 0xfffff800) == 0xd71f0800 || // BR, RET, BRAA
                     word == 0xd65f0bff || word == 0xd65f0fff ||                             // RETAA, RETAB
                     (word & 0xffe0001f) == 0xd4200000;                                      // BRK
    }

    /**
     * Assembly code often keeps tables of constants between its functions, and
     * stripped files do not mark them. Most of the constants are not valid
     * instructions. The others could look like branches into real functions.
     */
    ByteAddr skipData(ByteAddr pc) override {
        if (!canBeData_ || !source_ || (pc & 3)) return pc;
        canBeData_ = false;

        const auto next = code_.lower_bound(pc);
        const auto limit = next == code_.end() ? end_ : std::min(end_, *next);
        ByteAddr dataEnd = pc;
        ByteSize nunknown = 0;
        for (ByteAddr addr = pc; addr + 4 <= limit && addr - dataEnd < 32; addr += 4) {
            std::uint8_t buffer[4];
            if (source_->readBytes(addr, buffer, 4) != 4) break;
            const auto instruction = disassembleSingleInstruction(addr, buffer, 4);
            if (!instruction->isUnknown()) continue;
            ++nunknown;
            dataEnd = addr + 4;
        }
        // A new instruction in real code is a rare exception.
        return nunknown >= 3 && nunknown * 4 * 3 >= dataEnd - pc ? dataEnd : pc;
    }
};

// AAPCS64 allocates scalar floating-point and integer arguments independently.
class ScalarConvention final: public core::ir::calling::Convention {
public:
    ScalarConvention(): Convention(QLatin1String("Default")) {
        setStackPointer(Registers::sp()->memoryLocation());
        setFirstArgumentOffset(0);
        setArgumentAlignment(64);
        setPushedArguments(false);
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
        addReturnValueExtension(Registers::x1()->memoryLocation());
        addReturnValueLocation(Registers::d0()->memoryLocation());
        // The order in which LLVM allocates registers.
        for (int i = 8; i < 16; ++i) {
            addScratchRegister(Registers::getRegister(Registers::X0 + i)->memoryLocation());
        }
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

core::arch::Architecture::RegisterClass Arm64Architecture::getRegisterClass(const core::ir::MemoryLocation &memoryLocation) const {
    const auto *reg = registers()->getRegister(memoryLocation);
    const QString name = reg ? reg->lowercaseName() : QString();
    if (name.size() < 2 || !name[1].isDigit()) return ANY_REGISTER;
    if (name[0] == QLatin1Char('x') || name[0] == QLatin1Char('w')) return INTEGER_REGISTER;
    if (name[0] == QLatin1Char('d') || name[0] == QLatin1Char('s')) return FLOAT_REGISTER;
    return ANY_REGISTER;
}

bool Arm64Architecture::isPreservedRegister(const core::ir::MemoryLocation &memoryLocation) const {
    const auto *reg = registers()->getRegister(memoryLocation);
    const QString name = reg ? reg->lowercaseName() : QString();
    bool valid = false;
    const int number = name.mid(1).toInt(&valid);
    if (!valid) return false;
    if (name[0] == QLatin1Char('x') || name[0] == QLatin1Char('w')) return number >= 19 && number <= 29;
    return name[0] == QLatin1Char('d') && number >= 8 && number <= 15;
}

}}} // namespace nc::arch::arm64

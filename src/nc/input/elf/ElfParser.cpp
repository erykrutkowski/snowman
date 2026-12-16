/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

//
// SmartDec decompiler - SmartDec is a native code to C/C++ decompiler
// Copyright (C) 2015 Alexander Chernov, Katerina Troshina, Yegor Derevenets,
// Alexander Fokin, Sergey Levin, Leonid Tsvetkov
//
// This file is part of SmartDec decompiler.
//
// SmartDec decompiler is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// SmartDec decompiler is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with SmartDec decompiler.  If not, see <http://www.gnu.org/licenses/>.
//

#include "ElfParser.h"

#include <QCoreApplication> /* For Q_DECLARE_TR_FUNCTIONS. */
#include <QIODevice>

#include <limits>
#include <set>

#include <nc/common/Foreach.h>
#include <nc/common/LogToken.h>
#include <nc/common/Range.h>
#include <nc/common/make_unique.h>

#include <nc/core/image/Image.h>
#include <nc/core/image/Reader.h>
#include <nc/core/image/Relocation.h>
#include <nc/core/image/Section.h>
#include <nc/core/input/ParseError.h>
#include <nc/core/input/Utils.h>

#include "elf32.h"
#include "elf64.h"

namespace nc {
namespace input {
namespace elf {

namespace {

using nc::core::input::read;
using nc::core::input::ParseError;

class Elf32 {
public:
    static const unsigned char elfclass = ELFCLASS32;
    typedef Elf32_Ehdr Ehdr;
    typedef Elf32_Shdr Shdr;
    typedef Elf32_Phdr Phdr;
    typedef Elf32_Sym Sym;
    typedef Elf32_Rel Rel;
    typedef Elf32_Rela Rela;
    typedef Elf32_Addr Addr;

    static unsigned char st_type(unsigned char info) { return ELF32_ST_TYPE(info); }
    static Elf32_Addr r_sym(Elf32_Addr offset) { return ELF32_R_SYM(offset); }
};

class Elf64 {
public:
    static const unsigned char elfclass = ELFCLASS64;
    typedef Elf64_Ehdr Ehdr;
    typedef Elf64_Shdr Shdr;
    typedef Elf64_Phdr Phdr;
    typedef Elf64_Sym Sym;
    typedef Elf64_Rel Rel;
    typedef Elf64_Rela Rela;
    typedef Elf64_Addr Addr;

    static unsigned char st_type(unsigned char info) { return ELF64_ST_TYPE(info); }
    static Elf64_Addr r_sym(Elf64_Addr offset) { return ELF64_R_SYM(offset); }
};

template<class Elf>
class RelWithoutAddend {
public:
    typedef typename Elf::Rel Rel;
    static void convertFrom(const ByteOrder &byteOrder, Rel &rel) {
        byteOrder.convertFrom(rel.r_offset);
        byteOrder.convertFrom(rel.r_info);
    }
    static ByteSize addend(const Rel &) { return 0; }
};

template<class Elf>
class RelWithAddend {
public:
    typedef typename Elf::Rela Rel;
    static void convertFrom(const ByteOrder &byteOrder, Rel &rel) {
        byteOrder.convertFrom(rel.r_offset);
        byteOrder.convertFrom(rel.r_info);
        byteOrder.convertFrom(rel.r_addend);
    }
    static ByteSize addend(const Rel &rel) { return rel.r_addend; }
};

template<class Elf>
class ElfParserImpl {
    Q_DECLARE_TR_FUNCTIONS(ElfParserImpl)

    QIODevice *source_;
    core::image::Image *image_;
    const LogToken &log_;

    typename Elf::Ehdr ehdr_;
    ByteOrder byteOrder_;
    std::vector<typename Elf::Shdr> shdrs_;
    std::vector<std::unique_ptr<core::image::Section>> sections_;
    boost::unordered_map<std::size_t, std::vector<std::unique_ptr<core::image::Symbol>>> symbolTables_;
    boost::unordered_map<std::size_t, std::vector<std::unique_ptr<core::image::Relocation>>> relocationTables_;

    struct ArmFunction {
        core::image::Section *section;
        ByteAddr start;
        ByteSize size;
    };
    std::vector<ArmFunction> armFunctions_;

public:
    ElfParserImpl(QIODevice *source, core::image::Image *image, const LogToken &log):
        source_(source), image_(image), log_(log), byteOrder_(ByteOrder::Current)
    {}

    void parse() {
        parseElfHeader();
        parseSections();
        if (sections_.empty()) {
            parseProgramHeaders();
        }
        parseSymbols();
        parseRelocations();

        if (ehdr_.e_entry) {
            if (ehdr_.e_machine == EM_ARM && (ehdr_.e_entry & 1)) {
                --ehdr_.e_entry;
                for (auto &section: sections_) {
                    if (section->isCode()) section->setCodeMode(ehdr_.e_entry, core::image::CodeMode::Thumb, true);
                }
            }
            image_->setEntryPoint(ehdr_.e_entry);
        }

        foreach (auto &section, sections_) {
            image_->addSection(std::move(section));
        }
        foreach (auto &indexAndTable, symbolTables_) {
            foreach (auto &symbol, indexAndTable.second) {
                image_->addSymbol(std::move(symbol));
            }
        }
        foreach (auto &indexAndTable, relocationTables_) {
            foreach (auto &relocation, indexAndTable.second) {
                image_->addRelocation(std::move(relocation));
            }
        }
    }

private:
    void parseElfHeader() {
        source_->seek(0);

        if (!read(source_, ehdr_)) {
            throw ParseError(tr("Could not read ELF header."));
        }

        if (ehdr_.e_ident[EI_CLASS] != Elf::elfclass) {
            throw ParseError(tr("The instantiation of the parser class does not match the ELF class."));
        }

        if (ehdr_.e_ident[EI_DATA] == ELFDATA2LSB) {
            byteOrder_ = ByteOrder::LittleEndian;
        } else if (ehdr_.e_ident[EI_DATA] == ELFDATA2MSB) {
            byteOrder_ = ByteOrder::BigEndian;
        } else {
            log_.warning(tr("Invalid byte order in ELF file: %1. Assuming host byte order.").arg(ehdr_.e_ident[EI_DATA]));
        }

        byteOrder_.convertFrom(ehdr_.e_machine);
        byteOrder_.convertFrom(ehdr_.e_shoff);
        byteOrder_.convertFrom(ehdr_.e_shnum);
        byteOrder_.convertFrom(ehdr_.e_shentsize);
        byteOrder_.convertFrom(ehdr_.e_phoff);
        byteOrder_.convertFrom(ehdr_.e_phnum);
        byteOrder_.convertFrom(ehdr_.e_phentsize);
        byteOrder_.convertFrom(ehdr_.e_shstrndx);
        byteOrder_.convertFrom(ehdr_.e_entry);

        switch (ehdr_.e_machine) {
            case EM_386:
                image_->platform().setArchitecture(QLatin1String("i386"));
                break;
            case EM_X86_64:
                image_->platform().setArchitecture(QLatin1String("x86-64"));
                break;
#ifdef NC_ENABLE_MIPS
            case EM_MIPS: {
                byteOrder_.convertFrom(ehdr_.e_flags);
                const auto isa = ehdr_.e_flags >> 28;
                const auto abi = ehdr_.e_flags & 0x0000f000;
                // MIPS I, II, 32 and 32r2. Exclude MIPS16, microMIPS and N32.
                if (Elf::elfclass != ELFCLASS32 || (isa != 0 && isa != 1 && isa != 5 && isa != 7) ||
                    (abi != 0 && abi != 0x1000) || (ehdr_.e_flags & 0x06000020)) {
                    throw ParseError(tr("Unsupported MIPS instruction set or ABI."));
                }
                image_->platform().setArchitecture(byteOrder_ == ByteOrder::LittleEndian
                    ? QLatin1String("mips-le") : QLatin1String("mips-be"));
                break;
            }
#endif
#ifdef NC_ENABLE_ARM64
            case EM_AARCH64:
                if (Elf::elfclass != ELFCLASS64 || ehdr_.e_ident[EI_DATA] != ELFDATA2LSB) {
                    throw ParseError(tr("AArch64 requires a little-endian ELF64 image."));
                }
                image_->platform().setArchitecture(QLatin1String("aarch64"));
                break;
#endif
            case EM_ARM:
                if (byteOrder_ == ByteOrder::LittleEndian) {
                    image_->platform().setArchitecture(QLatin1String("arm-le"));
                } else {
                    image_->platform().setArchitecture(QLatin1String("arm-be"));
                }
                // AAELF32 reserves these flags for linked EABI5+ images.
                // VFP instructions alone do not imply a hard-float ABI.
                byteOrder_.convertFrom(ehdr_.e_type);
                byteOrder_.convertFrom(ehdr_.e_flags);
                if (Elf::elfclass == ELFCLASS32 && (ehdr_.e_type == ET_EXEC || ehdr_.e_type == ET_DYN) &&
                    (ehdr_.e_flags >> 24) >= 5 && (ehdr_.e_flags & 0x600) == 0x400) {
                    image_->platform().setCallingConvention(QLatin1String("AAPCS-VFP"));
                }
                break;
            default:
                throw ParseError(tr("Unknown machine id: %1.").arg(ehdr_.e_machine));
        }
    }

    void checkMemoryRange(quint64 address, quint64 size) const {
        const auto limit = static_cast<quint64>(std::numeric_limits<ByteAddr>::max());
        if (size > limit || (address <= limit && size > limit - address) ||
            size > std::numeric_limits<quint64>::max() - address) {
            throw ParseError(tr("ELF address range is too large."));
        }
    }

    QByteArray readContent(quint64 offset, quint64 size) {
        if (!size) {
            return {};
        }
        // Section contents are represented by a Qt 5 QByteArray with an int size.
        const auto length = source_->size();
        if (length < 0 || offset > static_cast<quint64>(length) ||
            size > static_cast<quint64>(length) - offset ||
            size >= std::numeric_limits<int>::max() || !source_->seek(offset)) {
            throw ParseError(tr("Invalid ELF data range at file offset 0x%1.").arg(offset, 0, 16));
        }
        auto bytes = source_->read(size);
        if (bytes.size() != static_cast<int>(size)) {
            throw ParseError(tr("Incomplete ELF data at file offset 0x%1.").arg(offset, 0, 16));
        }
        return bytes;
    }

    void parseSections() {
        if (!ehdr_.e_shnum) {
            return;
        }
        if (!ehdr_.e_shoff || ehdr_.e_shentsize != sizeof(typename Elf::Shdr) ||
            !source_->seek(ehdr_.e_shoff)) {
            throw ParseError(tr("Invalid ELF section header table."));
        }
        shdrs_.resize(ehdr_.e_shnum);
        if (!read(source_, *shdrs_.data(), shdrs_.size())) {
            throw ParseError(tr("Cannot read section headers."));
        }

        /*
         * Read section contents.
         */
        sections_.reserve(shdrs_.size());

        foreach (typename Elf::Shdr &shdr, shdrs_) {
            byteOrder_.convertFrom(shdr.sh_name);
            byteOrder_.convertFrom(shdr.sh_addr);
            byteOrder_.convertFrom(shdr.sh_size);
            byteOrder_.convertFrom(shdr.sh_flags);
            byteOrder_.convertFrom(shdr.sh_type);
            byteOrder_.convertFrom(shdr.sh_offset);
            byteOrder_.convertFrom(shdr.sh_link);

            checkMemoryRange(shdr.sh_addr, shdr.sh_size);
            auto section = std::make_unique<core::image::Section>(QString(), shdr.sh_addr, shdr.sh_size);

            section->setAllocated(shdr.sh_flags & SHF_ALLOC);
            section->setReadable();
            section->setWritable(shdr.sh_flags & SHF_WRITE);
            section->setExecutable(shdr.sh_flags & SHF_EXECINSTR);

            section->setCode(shdr.sh_type == SHT_PROGBITS && section->isExecutable());
            section->setBss(shdr.sh_type == SHT_NOBITS);
            section->setData(section->isAllocated() && !section->isCode() && !section->isBss());

            if (!section->isBss() && shdr.sh_type != SHT_NULL) {
                section->setContent(readContent(shdr.sh_offset, shdr.sh_size));
            }

            sections_.push_back(std::move(section));
        }

        /*
         * Read names of the sections.
         */
        if (ehdr_.e_shstrndx != SHN_UNDEF && ehdr_.e_shstrndx < shdrs_.size() &&
            shdrs_[ehdr_.e_shstrndx].sh_type == SHT_STRTAB) {
            auto shstrtab = sections_[ehdr_.e_shstrndx].get();
            core::image::Reader reader(shstrtab);

            for (std::size_t i = 0; i < shdrs_.size(); ++i) {
                const auto offset = shdrs_[i].sh_name;
                if (offset < shstrtab->size()) {
                    sections_[i]->setName(reader.readAsciizString(shstrtab->addr() + offset, shstrtab->size() - offset));
                }
            }
        }
    }

    void parseProgramHeaders() {
        if (!ehdr_.e_phnum) {
            return;
        }
        if (!ehdr_.e_phoff || ehdr_.e_phentsize != sizeof(typename Elf::Phdr) ||
            !source_->seek(ehdr_.e_phoff)) {
            throw ParseError(tr("Invalid ELF program header table."));
        }

        std::vector<typename Elf::Phdr> phdrs;
        phdrs.resize(ehdr_.e_phnum);

        if (!read(source_, *phdrs.data(), phdrs.size())) {
            throw ParseError(tr("Cannot read program headers."));
        }

        std::size_t segmentIndex = 0;

        foreach (typename Elf::Phdr &phdr, phdrs) {
            byteOrder_.convertFrom(phdr.p_type);
            byteOrder_.convertFrom(phdr.p_flags);
            byteOrder_.convertFrom(phdr.p_offset);
            byteOrder_.convertFrom(phdr.p_vaddr);
            byteOrder_.convertFrom(phdr.p_filesz);

            byteOrder_.convertFrom(phdr.p_memsz);
            if (phdr.p_type != PT_LOAD) {
                continue;
            }
            if (phdr.p_filesz > phdr.p_memsz) {
                throw ParseError(tr("ELF load segment exceeds its memory size."));
            }
            checkMemoryRange(phdr.p_vaddr, phdr.p_memsz);

            const auto name = tr("[Segment %1]").arg(segmentIndex++);
            auto addPart = [&](ByteAddr address, ByteSize size, bool bss) {
                if (!size) {
                    return;
                }
                auto section = std::make_unique<core::image::Section>(bss ? name + ".bss" : name, address, size);
                section->setAllocated(true);
                section->setReadable(phdr.p_flags & PF_R);
                section->setWritable(phdr.p_flags & PF_W);
                section->setExecutable(phdr.p_flags & PF_X);
                section->setCode(!bss && section->isExecutable());
                section->setBss(bss);
                section->setData(!bss && !section->isExecutable());
                if (!bss) {
                    section->setContent(readContent(phdr.p_offset, size));
                }
                sections_.push_back(std::move(section));
            };
            // Section::readBytes supplies zeros without allocating the tail.
            addPart(phdr.p_vaddr, phdr.p_filesz, false);
            addPart(static_cast<ByteAddr>(phdr.p_vaddr) + phdr.p_filesz, phdr.p_memsz - phdr.p_filesz, true);
        }
    }

    // Stripping can remove every $d marker while preserving the size of
    // exported A32 functions. Recognize only a straight-line function
    // whose entire suffix after the return is referenced as literal data.
    void recoverArmLiterals(const ArmFunction &function) {
        using core::image::CodeMode;
        auto section = function.section;
        const auto start = function.start;
        const auto end = start + function.size;
        const auto entry = static_cast<ByteAddr>(ehdr_.e_entry);
        if (!section->containsAddress(start) || end > section->endAddr() ||
            (entry >= start + 4 && entry < end)) return;
        auto boundary = end;
        if (section->codeMode(start, boundary) != CodeMode::Default || boundary != end) return;

        std::set<ByteAddr> literals;
        for (auto pc = start; pc < end - 4; pc += 4) {
            quint32 word;
            if (section->readBytes(pc, &word, 4) != 4) return;
            byteOrder_.convertFrom(word);
            if (word == 0xe12fff1e || (word & 0xffffc000) == 0xe8bd8000) { // BX LR or POP {...,PC}
                if (literals.empty() || *literals.begin() != pc + 4 ||
                    static_cast<ByteSize>(literals.size()) * 4 != end - (pc + 4)) return;
                section->setCodeMode(pc + 4, CodeMode::Data, true);
                section->setCodeMode(end, CodeMode::Default, true);
                return;
            }
            // Exclude predicates, branches, PC destinations and special
            // instructions. The usual PUSH prologue does not change PC.
            if ((word & 0xffffc000) == 0xe92d4000) continue;
            if ((word >> 28) != 14 || (word & 0x08000000) || (word & 0xf000) == 0xf000) return;
            if ((word & 0xffff0000) == 0xe59f0000) {
                const auto address = pc + 8 + (word & 0xfff);
                if (address % 4 || address >= end) return;
                literals.insert(address);
            }
        }
    }

    void parseSymbols() {
        bool stripped = true;
        for (std::size_t i = 0; i < ehdr_.e_shnum; ++i) {
            if (shdrs_[i].sh_type == SHT_SYMTAB || shdrs_[i].sh_type == SHT_DYNSYM) {
                if (shdrs_[i].sh_type == SHT_SYMTAB) stripped = false;
                parseSymbols(i);
            }
        }
        if (stripped) {
            for (const auto &function: armFunctions_) recoverArmLiterals(function);
        }
    }

    void parseSymbols(std::size_t symtabIndex) {
        assert(symtabIndex < sections_.size());

        auto strtabIndex = shdrs_[symtabIndex].sh_link;
        if (strtabIndex >= shdrs_.size() || shdrs_[strtabIndex].sh_type != SHT_STRTAB) {
            log_.warning(tr("Symbol table (section number %1) has invalid string table section number %2.").arg(symtabIndex).arg(strtabIndex));
            return;
        }

        auto symtab = sections_[symtabIndex].get();
        auto strtab = sections_[strtabIndex].get();

        core::image::Reader strtabReader(strtab);

        auto &result = symbolTables_[symtabIndex];

        typename Elf::Sym sym;
        for (ByteAddr addr = symtab->addr(); addr < symtab->endAddr(); addr += sizeof(sym)) {
            if (symtab->readBytes(addr, &sym, sizeof(sym)) != sizeof(sym)) {
                break;
            }

            byteOrder_.convertFrom(sym.st_name);
            byteOrder_.convertFrom(sym.st_value);
            byteOrder_.convertFrom(sym.st_info);
            byteOrder_.convertFrom(sym.st_shndx);

            using core::image::Symbol;
            using core::image::SymbolType;

            SymbolType type;
            switch (Elf::st_type(sym.st_info)) {
                case STT_OBJECT:
                    type = SymbolType::OBJECT;
                    break;
                case STT_FUNC:
                    type = SymbolType::FUNCTION;
                    break;
                case STT_SECTION:
                    type = SymbolType::SECTION;
                    break;
                default:
                    type = SymbolType::NOTYPE;
                    break;
            }

            core::image::Section *section = nullptr;
            if (sym.st_shndx < sections_.size() && sym.st_shndx != SHN_UNDEF) {
                section = sections_[sym.st_shndx].get();
            }

            QString name;
            if (sym.st_name < strtab->size()) {
                name = strtabReader.readAsciizString(strtab->addr() + sym.st_name, strtab->size() - sym.st_name);
            }
            // AAELF32/64 mapping symbols describe code and literal pools within
            // one section. Stripped Android DSOs often retain only .dynsym.
            if (section && section->isCode() && (ehdr_.e_machine == EM_ARM || ehdr_.e_machine == EM_AARCH64)) {
                using core::image::CodeMode;
                const bool arm32 = ehdr_.e_machine == EM_ARM;
                if (arm32 && type == SymbolType::FUNCTION) {
                    const bool thumb = sym.st_value & 1;
                    if (thumb) --sym.st_value;
                    section->setCodeMode(sym.st_value, thumb ? CodeMode::Thumb : CodeMode::Default, true);
                    if (!thumb && Elf::elfclass == ELFCLASS32 && shdrs_[symtabIndex].sh_type == SHT_DYNSYM &&
                        (ehdr_.e_type == ET_DYN || ehdr_.e_type == ET_EXEC) && !(ehdr_.e_flags & 0x00800000)) {
                        byteOrder_.convertFrom(sym.st_size);
                        // Bound the scan to one forward LDR literal window.
                        if (!(sym.st_value % 4) && !(sym.st_size % 4) && sym.st_size >= 12 && sym.st_size <= 4096) {
                            armFunctions_.push_back({section, static_cast<ByteAddr>(sym.st_value),
                                                     static_cast<ByteSize>(sym.st_size)});
                        }
                    }
                } else if (sym.st_info == STT_NOTYPE && name.startsWith('$') &&
                           (name.size() == 2 || (name.size() > 3 && name.at(2) == '.'))) {
                    const auto kind = name.at(1);
                    if (kind == 'd') {
                        section->setCodeMode(sym.st_value, CodeMode::Data);
                    } else if (arm32 && kind == 't') {
                        section->setCodeMode(sym.st_value, CodeMode::Thumb);
                    } else if (kind == (arm32 ? 'a' : 'x')) {
                        section->setCodeMode(sym.st_value, CodeMode::Default);
                    }
                }
            }
            auto symbol = std::make_unique<Symbol>(type, std::move(name), sym.st_value, section);

            result.push_back(std::move(symbol));
        }
    }

    void parseRelocations() {
        for (std::size_t i = 0; i < shdrs_.size(); ++i) {
            if (shdrs_[i].sh_type == SHT_RELA) {
                parseRelocations<RelWithAddend<Elf>>(i);
            } else if (shdrs_[i].sh_type == SHT_REL) {
                parseRelocations<RelWithoutAddend<Elf>>(i);
            }
        }
    }

    template<class Relocation>
    void parseRelocations(std::size_t reltabIndex) {
        assert(reltabIndex < sections_.size());

        auto reltab = sections_[reltabIndex].get();

        std::size_t symIndex = shdrs_[reltabIndex].sh_link;
        if (symIndex >= sections_.size()) {
            log_.warning(tr("Relocations table %1 uses invalid symbol table %2.").arg(reltabIndex).arg(symIndex));
            return;
        }

        if (!nc::contains(symbolTables_, symIndex)) {
            log_.warning(tr("Skipping relocations without a valid symbol table."));
            return;
        }

        const auto &symbolTable = nc::find(symbolTables_, symIndex);

        auto &result = relocationTables_[reltabIndex];

        typename Relocation::Rel rel;

        for (ByteAddr addr = reltab->addr(); addr < reltab->endAddr(); addr += sizeof(rel)) {
            if (reltab->readBytes(addr, &rel, sizeof(rel)) != sizeof(rel)) {
                break;
            }

            Relocation::convertFrom(byteOrder_, rel);

            auto symbolIndex = Elf::r_sym(rel.r_info);
            if (symbolIndex < symbolTable.size()) {
                result.push_back(std::make_unique<core::image::Relocation>(
                    rel.r_offset, symbolTable[symbolIndex].get(), sizeof(typename Elf::Addr), Relocation::addend(rel)));
            } else {
                log_.warning(tr("Symbol index %1 is out of range: symbol table has only %2 elements.").arg(symbolIndex).arg(symbolTable.size()));
            }
        }
    }
};

} // anonymous namespace

ElfParser::ElfParser():
    core::input::Parser(QLatin1String("ELF"))
{}

bool ElfParser::doCanParse(QIODevice *source) const {
    Elf32_Ehdr ehdr;
    return read(source, ehdr) && IS_ELF(ehdr);
}

void ElfParser::doParse(QIODevice *source, core::image::Image *image, const LogToken &log) const {
    Elf32_Ehdr ehdr;

    if (!read(source, ehdr) || !IS_ELF(ehdr)) {
        throw ParseError(tr("ELF signature does not match."));
    }

    switch (ehdr.e_ident[EI_CLASS]) {
        case ELFCLASS32: {
            ElfParserImpl<Elf32>(source, image, log).parse();
            break;
        }
        case ELFCLASS64: {
            ElfParserImpl<Elf64>(source, image, log).parse();
            break;
        }
        default: {
            throw ParseError(tr("Unknown ELF class: %1.").arg(ehdr.e_ident[EI_CLASS]));
        }
    }
}

} // namespace elf
} // namespace input
} // namespace nc

/* vim:set et sts=4 sw=4: */

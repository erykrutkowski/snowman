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

#include <algorithm>
#include <climits>
#include <limits>
#include <map>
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
#include <nc/core/ir/calling/ArmJni.h>

#include "ExceptionTables.h"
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
    static unsigned r_type(Elf32_Addr info) { return ELF32_R_TYPE(info); }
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
    static unsigned r_type(Elf64_Addr info) { return static_cast<unsigned>(ELF64_R_TYPE(info)); }
};

template<class Elf>
class RelWithoutAddend {
public:
    typedef typename Elf::Rel Rel;
    static void convertFrom(const ByteOrder &byteOrder, Rel &rel) {
        byteOrder.convertFrom(rel.r_offset);
        byteOrder.convertFrom(rel.r_info);
    }
    static const bool hasAddend = false;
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
    static const bool hasAddend = true;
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
    /** Code sections with mapping symbols. */
    std::set<const core::image::Section *> mappedSections_;

    /** Symbols in the slots of the global offset table. */
    boost::unordered_map<ByteAddr, const core::image::Symbol *> slotSymbols_;

    /** Names of the import stubs and of native Java methods. */
    std::vector<std::unique_ptr<core::image::Symbol>> extraSymbols_;

    /** Addresses in this image that the dynamic linker writes, by their location. */
    std::map<ByteAddr, ByteAddr> pointers_;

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
        parseRelativeRelocations();
        recognizeStubs();
        recognizeNativeMethods();

        if (ehdr_.e_entry) {
            if (ehdr_.e_machine == EM_ARM && (ehdr_.e_entry & 1)) {
                --ehdr_.e_entry;
                for (auto &section: sections_) {
                    if (section->isCode()) section->setCodeMode(ehdr_.e_entry, core::image::CodeMode::Thumb, true);
                }
            }
            image_->setEntryPoint(ehdr_.e_entry);
        }
        recognizeCodeModes();

        foreach (auto &section, sections_) {
            image_->addSection(std::move(section));
        }
        foreach (auto &indexAndTable, symbolTables_) {
            foreach (auto &symbol, indexAndTable.second) {
                image_->addSymbol(std::move(symbol));
            }
        }
        foreach (auto &symbol, extraSymbols_) {
            image_->addSymbol(std::move(symbol));
        }
        foreach (auto &indexAndTable, relocationTables_) {
            foreach (auto &relocation, indexAndTable.second) {
                image_->addRelocation(std::move(relocation));
            }
        }

        // The addresses in an object file are not final.
        if (ehdr_.e_machine == EM_AARCH64 && ehdr_.e_type != ET_REL) {
            readExceptionTables(image_, byteOrder_, sizeof(typename Elf::Addr));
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

        byteOrder_.convertFrom(ehdr_.e_type);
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
                    mappedSections_.insert(section);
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
            } else if (shdrs_[i].sh_type == SHT_ANDROID_REL || shdrs_[i].sh_type == SHT_ANDROID_RELA) {
                parsePackedRelocations(i);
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

        typename Relocation::Rel rel;

        for (ByteAddr addr = reltab->addr(); addr < reltab->endAddr(); addr += sizeof(rel)) {
            if (reltab->readBytes(addr, &rel, sizeof(rel)) != sizeof(rel)) {
                break;
            }

            Relocation::convertFrom(byteOrder_, rel);

            addRelocation(reltabIndex, symbolTable, rel.r_offset, rel.r_info,
                          Relocation::hasAddend ? boost::optional<ByteSize>(Relocation::addend(rel)) : boost::none);
        }
    }

    void addRelocation(std::size_t reltabIndex, const std::vector<std::unique_ptr<core::image::Symbol>> &symbolTable,
                       ByteAddr offset, typename Elf::Addr info, const boost::optional<ByteSize> &addend) {
        auto symbolIndex = Elf::r_sym(info);
        if (symbolIndex < symbolTable.size()) {
            const auto *symbol = symbolTable[symbolIndex].get();
            resolveSlot(offset, Elf::r_type(info), symbol, addend);
            relocationTables_[reltabIndex].push_back(std::make_unique<core::image::Relocation>(
                offset, symbol, sizeof(typename Elf::Addr), addend ? *addend : 0));
        } else {
            log_.warning(tr("Symbol index %1 is out of range: symbol table has only %2 elements.").arg(symbolIndex).arg(symbolTable.size()));
        }
    }

    /**
     * Reads relocations in the packed format of the Android linker. Groups
     * of relocations share some of their fields. All numbers are SLEB128.
     */
    void parsePackedRelocations(std::size_t reltabIndex) {
        const auto *section = sections_[reltabIndex].get();
        const std::size_t symIndex = shdrs_[reltabIndex].sh_link;
        if (!nc::contains(symbolTables_, symIndex)) {
            log_.warning(tr("Skipping relocations without a valid symbol table."));
            return;
        }
        const auto &symbolTable = nc::find(symbolTables_, symIndex);
        QByteArray content(static_cast<int>(section->size()), 0);
        if (section->readBytes(section->addr(), content.data(), content.size()) != content.size() ||
            !content.startsWith("APS2")) return;

        int position = 4;
        bool valid = true;
        auto next = [&]() -> qint64 {
            quint64 value = 0;
            for (unsigned shift = 0; position < content.size() && shift < 64; shift += 7) {
                const auto byte = static_cast<unsigned char>(content[position++]);
                value |= static_cast<quint64>(byte & 127) << shift;
                if (!(byte & 128)) {
                    if ((byte & 64) && shift + 7 < 64) value |= ~quint64(0) << (shift + 7);
                    return static_cast<qint64>(value);
                }
            }
            valid = false;
            return 0;
        };

        enum { SameInfo = 1, SameDelta = 2, SameAddend = 4, HasAddend = 8 };
        // A few bytes can describe any number of relocations, but there are
        // no more of them than words in the image.
        quint64 limit = 0;
        for (const auto &allocated : sections_) {
            if (allocated->isAllocated()) limit += static_cast<quint64>(allocated->size()) / sizeof(typename Elf::Addr);
        }
        quint64 count = next(), offset = next(), addend = 0;
        if (count > limit) valid = false;
        while (valid && count) {
            quint64 size = next();
            const auto flags = next();
            const quint64 groupDelta = flags & SameDelta ? next() : 0;
            const quint64 groupInfo = flags & SameInfo ? next() : 0;
            if (!(flags & HasAddend)) addend = 0;
            else if (flags & SameAddend) addend += next();
            if (!valid || !size || size > count) break;
            count -= size;
            for (; size && valid; --size) {
                offset += flags & SameDelta ? groupDelta : next();
                const quint64 info = flags & SameInfo ? groupInfo : next();
                if ((flags & HasAddend) && !(flags & SameAddend)) addend += next();
                if (!valid) break;
                addRelocation(reltabIndex, symbolTable, static_cast<ByteAddr>(offset), static_cast<typename Elf::Addr>(info),
                              shdrs_[reltabIndex].sh_type == SHT_ANDROID_RELA ? boost::optional<ByteSize>(addend) : boost::none);
            }
        }
        if (!valid || count) log_.warning(tr("Packed relocation table %1 is damaged.").arg(reltabIndex));
    }

    core::image::Section *findSection(ByteAddr address) const {
        for (const auto &section : sections_) {
            if (section->isAllocated() && section->containsAddress(address)) return section.get();
        }
        return nullptr;
    }

    /** Whether the words at an address look like A32 code, which rarely uses predicates. */
    bool looksLikeArm(const core::image::Section *section, ByteAddr address) const {
        int count = 0, always = 0;
        quint32 word;
        while (count < 8 && section->readBytes(address + count * 4, &word, 4) == 4) {
            byteOrder_.convertFrom(word);
            ++count;
            if (word >> 28 == 14) ++always;
            if (word == 0xe12fff1e || (word & 0xff000000) == 0xea000000 || (word & 0xffff8000) == 0xe8bd8000) break;
        }
        return count && always * 4 >= count * 3;
    }

    /**
     * A stripped file has no mapping symbols, so only exported functions and
     * pointers tell A32 from T32 code. A direct branch determines the state of
     * its target, too: B and BL keep it, BLX changes it.
     */
    void recognizeCodeModes() {
        using core::image::CodeMode;
        if (ehdr_.e_machine != EM_ARM || (ehdr_.e_flags & 0x00800000)) return;

        std::vector<core::image::Section *> code;
        for (const auto &section : sections_) {
            if (!section->isCode() || !section->isAllocated() || section->isBss() ||
                mappedSections_.count(section.get())) continue;
            code.push_back(section.get());
            // Static functions can precede the first exported one.
            auto first = section->endAddr();
            if (section->codeMode(section->addr(), first) != CodeMode::Default || first == section->endAddr()) continue;
            auto end = section->endAddr();
            if (section->codeMode(first, end) == CodeMode::Thumb && !looksLikeArm(section.get(), section->addr())) {
                section->setCodeMode(section->addr(), CodeMode::Thumb, true);
            }
        }

        bool changed = true;
        auto visit = [&](ByteAddr target, CodeMode mode) {
            for (auto *section : code) {
                if (!section->containsAddress(target)) continue;
                auto end = section->endAddr();
                const auto current = section->codeMode(target, end);
                if (current == mode || current == CodeMode::Data) return;
                if ((mode == CodeMode::Default) != looksLikeArm(section, target)) return;
                section->setCodeMode(target, mode, true);
                changed = true;
                return;
            }
        };
        // Every change adds one boundary. New code can contain more branches.
        for (int pass = 0; changed && pass < 16; ++pass) {
            changed = false;
            for (auto *section : code) {
                for (auto pc = section->addr(); pc < section->endAddr();) {
                    auto end = section->endAddr();
                    const auto mode = section->codeMode(pc, end);
                    if (mode == CodeMode::Data) {
                        pc = end;
                        continue;
                    }
                    if (mode == CodeMode::Default) {
                        quint32 word;
                        if (pc % 4 || section->readBytes(pc, &word, 4) != 4) {
                            pc += 2;
                            continue;
                        }
                        byteOrder_.convertFrom(word);
                        const auto offset = static_cast<qint32>(word << 8) >> 6;
                        if ((word & 0xfe000000) == 0xea000000) {
                            visit(pc + 8 + offset, CodeMode::Default);
                        } else if ((word & 0xfe000000) == 0xfa000000) {
                            visit(pc + 8 + offset + ((word >> 23) & 2), CodeMode::Thumb);
                        }
                        pc += 4;
                        continue;
                    }
                    quint16 first, second;
                    if (section->readBytes(pc, &first, 2) != 2) break;
                    byteOrder_.convertFrom(first);
                    if (first < 0xe800 || section->readBytes(pc + 2, &second, 2) != 2) {
                        pc += 2;
                        continue;
                    }
                    byteOrder_.convertFrom(second);
                    const bool blx = (second & 0xd001) == 0xc000;
                    if ((first & 0xf800) == 0xf000 && (blx || (second & 0x9000) == 0x9000)) {
                        const quint32 s = (first >> 10) & 1;
                        const quint32 j1 = ~((second >> 13) ^ s) & 1, j2 = ~((second >> 11) ^ s) & 1;
                        const quint32 encoded = (s << 24) | (j1 << 23) | (j2 << 22) |
                                                ((first & 0x3ffu) << 12) | ((second & 0x7ffu) << 1);
                        const auto base = pc + 4;
                        visit((blx ? base & ~ByteAddr(3) : base) + (static_cast<qint32>(encoded << 7) >> 7),
                              blx ? CodeMode::Default : CodeMode::Thumb);
                    }
                    pc += 4;
                }
            }
        }
    }

    /** Whether the dynamic linker alone writes to a section. */
    static bool isRelro(const core::image::Section *section) {
        return section && (section->name() == QLatin1String(".got") || section->name() == QLatin1String(".got.plt") ||
                           section->name().startsWith(QLatin1String(".data.rel.ro")));
    }

    boost::optional<ByteAddr> readAddress(ByteAddr address) const {
        typename Elf::Addr value;
        const auto *section = findSection(address);
        if (!section || section->isBss() || section->readBytes(address, &value, sizeof(value)) != sizeof(value)) {
            return boost::none;
        }
        byteOrder_.convertFrom(value);
        return static_cast<ByteAddr>(value);
    }

    /** Records a slot that contains an address in this image. */
    void setSlot(ByteAddr slot, ByteAddr value) {
        if (ehdr_.e_machine == EM_ARM && (value & 1)) {
            // Bit 0 selects Thumb state. It is not a part of the address.
            auto *section = findSection(value);
            if (section && section->isCode()) {
                --value;
                section->setCodeMode(value, core::image::CodeMode::Thumb, true);
            }
        }
        pointers_[slot] = value;
        if (isRelro(findSection(slot))) image_->setResolvedAddress(slot, value);
    }

    /**
     * Remembers what the dynamic linker writes, especially into the global
     * offset table and into other data that is constant afterwards.
     */
    void resolveSlot(ByteAddr slot, unsigned type, const core::image::Symbol *symbol, boost::optional<ByteSize> addend) {
        if (ehdr_.e_type != ET_DYN && ehdr_.e_type != ET_EXEC) return;

        // GLOB_DAT, JUMP_SLOT, RELATIVE and an absolute address.
        unsigned types[4];
        switch (ehdr_.e_machine) {
            case EM_ARM: types[0] = 21; types[1] = 22; types[2] = 23; types[3] = 2; break;
            case EM_AARCH64: types[0] = 1025; types[1] = 1026; types[2] = 1027; types[3] = 257; break;
            case EM_X86_64: types[0] = 6; types[1] = 7; types[2] = 8; types[3] = 1; break;
            default: return;
        }
        if (type == types[2]) {
            if (!addend) addend = readAddress(slot);
            if (addend) setSlot(slot, *addend);
        } else if (type == types[0] || type == types[1] || type == types[3]) {
            // Without an explicit addend, a lazily bound slot contains the
            // address of the stub for the linker.
            if (!addend) addend = type == types[3] ? readAddress(slot) : boost::optional<ByteSize>(0);
            if (!symbol->name().isEmpty() && addend && !*addend && isRelro(findSection(slot))) slotSymbols_[slot] = symbol;
            if (symbol->section() && symbol->value() && addend) {
                setSlot(slot, static_cast<ByteAddr>(*symbol->value()) + *addend);
            }
        }
    }

    /**
     * Reads the compact form of relative relocations. An even entry is an
     * address. An odd one is a bitmap for the words that follow.
     */
    void parseRelativeRelocations() {
        for (std::size_t i = 0; i < shdrs_.size(); ++i) {
            if (shdrs_[i].sh_type != SHT_RELR && shdrs_[i].sh_type != SHT_ANDROID_RELR) continue;
            const auto *section = sections_[i].get();
            const ByteSize wordSize = sizeof(typename Elf::Addr);
            auto apply = [&](ByteAddr slot) {
                auto value = readAddress(slot);
                if (value) setSlot(slot, *value);
            };
            ByteAddr where = 0;
            typename Elf::Addr entry;
            for (ByteAddr addr = section->addr(); addr < section->endAddr(); addr += wordSize) {
                if (section->readBytes(addr, &entry, wordSize) != wordSize) break;
                byteOrder_.convertFrom(entry);
                if (!(entry & 1)) {
                    apply(static_cast<ByteAddr>(entry));
                    where = static_cast<ByteAddr>(entry) + wordSize;
                } else {
                    for (int bit = 1; bit < wordSize * CHAR_BIT; ++bit) {
                        if ((entry >> bit) & 1) apply(where + (bit - 1) * wordSize);
                    }
                    where += (wordSize * CHAR_BIT - 1) * wordSize;
                }
            }
        }
    }

    /**
     * Decodes one stub of the procedure linkage table.
     *
     * \param[in] words     Six instructions.
     * \param[in] pc        Address of the first of them.
     * \param[out] slot     Slot of the global offset table with the address of the function.
     *
     * \return Number of instructions in the stub, or zero.
     */
    int decodeStub(const quint32 (&words)[6], ByteAddr pc, ByteAddr &slot) const {
        if (ehdr_.e_machine == EM_AARCH64) {
            // [BTI C]; ADRP X16; LDR X17, [X16, #n]; ADD X16, X16, #n; [AUTIA1716]; BR X17
            int i = words[0] == 0xd503245f;
            if ((words[i] & 0x9f00001f) != 0x90000010 || (words[i + 1] & 0xffc003ff) != 0xf9400211 ||
                (words[i + 2] & 0xffc003ff) != 0x91000210) return 0;
            const quint64 page = ((words[i] >> 5) & 0x7ffff) << 2 | ((words[i] >> 29) & 3);
            const auto offset = (static_cast<qint64>(page << 43) >> 43) * 4096;
            slot = ((pc + i * 4) & ~static_cast<ByteAddr>(4095)) + offset + ((words[i + 1] >> 10) & 4095) * 8;
            i += 3;
            if (words[i] == 0xd503219f) ++i;
            return words[i] == 0xd61f0220 ? i + 1 : 0;
        }
        auto immediate = [](quint32 word) -> quint32 {
            const unsigned rotation = (word >> 7) & 30, value = word & 255;
            return rotation ? value >> rotation | value << (32 - rotation) : value;
        };
        if (words[0] == 0xe59fc004 && words[1] == 0xe08cc00f && words[2] == 0xe59cf000) {
            // LDR IP, [PC, #4]; ADD IP, IP, PC; LDR PC, [IP]; .word
            slot = static_cast<quint32>(pc + 12 + words[3]);
            return 4;
        }
        if ((words[0] & 0xfffff000) != 0xe28fc000) return 0; // ADD IP, PC, #n
        quint32 address = static_cast<quint32>(pc) + 8 + immediate(words[0]);
        int i = 1;
        while (i < 3 && (words[i] & 0xfffff000) == 0xe28cc000) address += immediate(words[i++]); // ADD IP, IP, #n
        if ((words[i] & 0xfffff000) != 0xe5bcf000) return 0; // LDR PC, [IP, #n]!
        slot = address + (words[i] & 0xfff);
        return i + 1;
    }

    /**
     * Finds stubs of the procedure linkage table. A call of a stub is a call
     * of the function whose address is in the slot that the stub reads.
     */
    void recognizeStubs() {
        if (slotSymbols_.empty() || (ehdr_.e_machine != EM_ARM && ehdr_.e_machine != EM_AARCH64) ||
            (ehdr_.e_machine == EM_ARM && byteOrder_ != ByteOrder::LittleEndian)) return;

        for (const auto &section : sections_) {
            if (!section->isCode() || !section->name().startsWith(QLatin1String(".plt"))) continue;

            bool first = true;
            for (ByteAddr pc = section->addr(); pc < section->endAddr();) {
                quint32 words[6] = {};
                section->readBytes(pc, words, sizeof(words));
                for (auto &word : words) byteOrder_.convertFrom(word);

                ByteAddr slot = 0;
                const int size = decodeStub(words, pc, slot);
                const auto *symbol = size ? nc::find(slotSymbols_, slot) : nullptr;
                if (!symbol) {
                    pc += 4;
                    continue;
                }
                // The stub in front of the others is for the linker.
                if (first && pc > section->addr()) image_->addStub(section->addr(), pc, boost::none);
                first = false;

                // Binutils enter an ARM stub from Thumb code with BX PC; NOP.
                auto begin = pc;
                auto end = pc + size * 4;
                // LLD fills the space up to the next stub with trap words.
                quint32 filler = 0;
                while (ehdr_.e_machine == EM_ARM && section->readBytes(end, &filler, 4) == 4) {
                    byteOrder_.convertFrom(filler);
                    if (filler != 0xd4d4d4d4) break;
                    end += 4;
                }
                quint32 prefix = 0;
                if (ehdr_.e_machine == EM_ARM && section->readBytes(pc - 4, &prefix, 4) == 4) {
                    byteOrder_.convertFrom(prefix);
                    if (prefix == 0x46c04778) begin -= 4;
                }
                for (auto entry : std::set<ByteAddr>{begin, pc}) {
                    if (symbol->section() && symbol->value()) {
                        image_->addStub(entry, end, static_cast<ByteAddr>(*symbol->value()));
                    } else {
                        image_->addStub(entry, end, boost::none);
                        extraSymbols_.push_back(std::make_unique<core::image::Symbol>(
                            core::image::SymbolType::FUNCTION, symbol->name(), entry, section.get()));
                    }
                }
                pc = end;
            }
        }
    }

    /**
     * Finds arrays of JNINativeMethod: pointers to a name, to a descriptor of
     * a Java method and to the function that implements it. Such functions
     * are usually static, so that nothing else gives them a name.
     */
    void recognizeNativeMethods() {
        if (ehdr_.e_machine != EM_ARM && ehdr_.e_machine != EM_AARCH64) return;

        const ByteSize wordSize = sizeof(typename Elf::Addr);
        auto readString = [&](ByteAddr address) {
            const auto *section = findSection(address);
            return section && !section->isBss() ? core::image::Reader(section).readAsciizString(address, 4096) : QString();
        };

        std::set<QString> names;
        for (auto i = pointers_.begin(); i != pointers_.end(); ++i) {
            const auto descriptor = pointers_.find(i->first + wordSize), function = pointers_.find(i->first + 2 * wordSize);
            if (descriptor == pointers_.end() || function == pointers_.end()) continue;
            const auto *section = findSection(function->second);
            if (!section || !section->isCode()) continue;

            const auto type = readString(descriptor->second);
            if (!core::ir::calling::ArmJni::fromDescriptor(type)) continue;
            auto name = readString(i->second);
            const bool valid = !name.isEmpty() && std::none_of(name.begin(), name.end(),
                [](QChar c) { return !c.isPrint() || c.isSpace() || QStringLiteral(".;[/<>()*").contains(c); });
            if (!valid) continue;

            image_->addNativeMethod(function->second, core::image::Image::NativeMethod{name, type});

            // Different classes can have methods with the same name.
            if (names.empty()) {
                for (const auto &indexAndTable : symbolTables_) {
                    for (const auto &symbol : indexAndTable.second) names.insert(symbol->name());
                }
            }
            if (hasFunctionSymbol(function->second)) continue;
            if (!names.insert(name).second) name += QStringLiteral("_%1").arg(function->second, 0, 16);
            extraSymbols_.push_back(std::make_unique<core::image::Symbol>(
                core::image::SymbolType::FUNCTION, name, function->second, section));
        }
    }

    bool hasFunctionSymbol(ByteAddr address) const {
        auto isFunction = [&](const std::unique_ptr<core::image::Symbol> &symbol) {
            return symbol->type() == core::image::SymbolType::FUNCTION && symbol->section() &&
                   symbol->value() && static_cast<ByteAddr>(*symbol->value()) == address;
        };
        for (const auto &indexAndTable : symbolTables_) {
            if (std::any_of(indexAndTable.second.begin(), indexAndTable.second.end(), isFunction)) return true;
        }
        return std::any_of(extraSymbols_.begin(), extraSymbols_.end(), isFunction);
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

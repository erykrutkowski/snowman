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

#include <nc/config.h>

#include "SourceMap.h"

#include <algorithm>
#include <limits>
#include <boost/optional.hpp>
#include <nc/common/make_unique.h>
#include <nc/common/RangeClass.h>
#include <nc/common/Branding.h>
#include <nc/common/Exception.h>
#include <nc/common/Foreach.h>
#include <nc/common/StreamLogger.h>
#include <nc/common/Unreachable.h>

#include <nc/core/Context.h>
#include <nc/core/Driver.h>
#include <nc/core/arch/Architecture.h>
#include <nc/core/arch/ArchitectureRepository.h>
#include <nc/core/arch/Instruction.h>
#include <nc/core/arch/Instructions.h>
#include <nc/core/image/Image.h>
#include <nc/core/image/Section.h>
#include <nc/core/input/Parser.h>
#include <nc/core/input/ParserRepository.h>
#include <nc/core/ir/BasicBlock.h>
#include <nc/core/ir/Function.h>
#include <nc/core/ir/Functions.h>
#include <nc/core/ir/Program.h>
#include <nc/core/ir/Statements.h>
#include <nc/core/ir/Terms.h>
#include <nc/core/ir/cflow/Graphs.h>
#include <nc/core/likec/Tree.h>
#include <nc/core/mangling/Demangler.h>

#include <clocale>

#include <QCoreApplication>
#include <QFile>
#include <QStringList>
#include <QTextStream>

const char *self = "nocode";

QTextStream qout(stdout, QIODevice::WriteOnly);
QTextStream qerr(stderr, QIODevice::WriteOnly);

template<class T>
void openFileForWritingAndCall(const QString &filename, T functor) {
    if (filename.isEmpty()) {
        return;
    } else if (filename == "-") {
        functor(qout);
    } else {
        QFile file(filename);
        if (!file.open(QIODevice::WriteOnly)) {
            throw nc::Exception(filename + ": " + file.errorString());
        }
        QTextStream out(&file);
        out.setCodec("UTF-8");
        functor(out);
        out.flush();
        if (out.status() != QTextStream::Ok || !file.flush()) {
            throw nc::Exception(filename + ": " + file.errorString());
        }
    }
}

void printSections(nc::core::Context &context, QTextStream &out) {
    foreach (auto section, context.image()->sections()) {
        QString flags;
        if (section->isReadable()) {
            flags += QLatin1String("r");
        }
        if (section->isWritable()) {
            flags += QLatin1String("w");
        }
        if (section->isExecutable()) {
            flags += QLatin1String("x");
        }
        if (section->isCode()) {
            flags += QLatin1String(",code");
        }
        if (section->isData()) {
            flags += QLatin1String(",data");
        }
        if (section->isBss()) {
            flags += QLatin1String(",bss");
        }
        out << QString(QLatin1String("section name = '%1', start = 0x%2, size = 0x%3, flags = %4"))
            .arg(section->name()).arg(section->addr(), 0, 16).arg(section->size(), 0, 16).arg(flags) << '\n';
    }
    auto entrypoint = context.image()->entrypoint();
    if (entrypoint) {
        out << QString(QLatin1String("entry point = 0x%1")).arg(*entrypoint, 0, 16) << '\n';
    }
}

void printSymbols(nc::core::Context &context, QTextStream &out, bool demangle) {
    foreach (const auto *symbol, context.image()->symbols()) {
        QString value;
        if (symbol->value()) {
            value = QString("%1").arg(*symbol->value(), 0, 16);
        } else {
            value = QLatin1String("Undefined");
        }
        out << QString("symbol name = '%1', type = %2, value = 0x%3, section = %4")
            .arg(symbol->name()).arg(symbol->type().getName()).arg(value)
            .arg(symbol->section() ? symbol->section()->name() : QString());
        if (demangle && (symbol->name().startsWith("_Z") || symbol->name().startsWith("__Z") ||
                         symbol->name().startsWith('?'))) {
            const auto pretty = context.image()->demangler()->demangle(symbol->name());
            if (!pretty.isEmpty()) {
                out << ", demangled = '" << pretty << "'";
            }
        }
        out << '\n';
    }
}

void printRegionGraphs(nc::core::Context &context, QTextStream &out) {
    out << "digraph Functions { compound=true; " << '\n';
    foreach (const auto *function, context.functions()->list()) {
        context.graphs()->at(function)->print(out);
    }
    out << "}" << '\n';
}

using AddressRange = nc::Range<nc::ByteAddr>;

nc::ByteAddr parseAddress(const QString &text) {
    bool ok;
    const auto value = text.toULongLong(&ok, 16);
    if (!ok || text != text.trimmed() || text.startsWith('-') || text.startsWith('+')) {
        throw nc::Exception(QString("invalid hexadecimal address: %1").arg(text));
    }
    return static_cast<nc::ByteAddr>(value);
}

AddressRange checkedRange(nc::ByteAddr begin, nc::ByteAddr end) {
    if (begin >= end || (begin < 0 && end >= 0)) {
        throw nc::Exception("invalid address range, expected start < end");
    }
    return AddressRange(begin, end);
}

// Raw code has no container metadata. Select its architecture explicitly
// and use the same section and address model as the file format parsers.
void loadRaw(nc::core::Context &context, const QString &filename, const QString &name, nc::ByteAddr base) {
    const bool thumb = name == QLatin1String("thumb-le");
    const auto *architecture = nc::core::arch::ArchitectureRepository::instance()->getArchitecture(
        thumb ? QString::fromLatin1("arm-le") : name);
    if (!architecture) {
        throw nc::Exception(QString("unknown or disabled architecture '%1', see --help").arg(name));
    }
    QFile file(filename);
    if (!file.open(QIODevice::ReadOnly)) throw nc::Exception(file.errorString());
    const auto size = file.size();
    const auto bits = architecture->bitness();
    if (size <= 0 || size >= std::numeric_limits<int>::max()) {
        throw nc::Exception("raw input must be a nonempty file smaller than 2 GiB");
    }
    if (base > std::numeric_limits<nc::ByteAddr>::max() - size ||
        (base < 0 && base + size >= 0) ||
        (bits < 64 && (base < 0 || base + size > (nc::ByteAddr(1) << bits)))) {
        throw nc::Exception("raw input exceeds the address space at this base");
    }
    auto content = file.read(size);
    if (content.size() != size) throw nc::Exception("could not read complete raw input");
    auto section = std::make_unique<nc::core::image::Section>(QLatin1String(".text"), base, size);
    section->setAllocated();
    section->setReadable();
    section->setExecutable();
    section->setCode();
    if (thumb) section->setCodeMode(base, nc::core::image::CodeMode::Thumb);
    section->setContent(std::move(content));
    auto image = context.image();
    image->platform().setArchitecture(architecture);
    if (bits == 16) image->platform().setIntSize(16);
    image->setEntryPoint(base);
    image->addSection(std::move(section));
}

void disassemble(nc::core::Context &context, const std::vector<AddressRange> &ranges) {
    if (ranges.empty()) {
        nc::core::Driver::disassemble(context);
        return;
    }
    for (const auto &range : ranges) {
        const nc::core::image::Section *match = nullptr;
        for (const auto *section : context.image()->sections()) {
            if (section->addr() <= range.start() && range.end() <= section->endAddr()) {
                // In relocatable objects several sections may start at zero.
                if (section->isCode()) {
                    match = section;
                    break;
                }
                if (!match && section->isAllocated()) {
                    match = section;
                }
            }
        }
        if (!match) {
            throw nc::Exception(QString("no single mapped section contains [0x%1, 0x%2)")
                                    .arg(range.start(), 0, 16).arg(range.end(), 0, 16));
        }
        nc::core::Driver::disassemble(context, match, range.start(), range.end());
    }
}

void help() {
    auto branding = nc::branding();
    branding.setApplicationName("Nocode");

    qout << "Usage: " << self << " [options] [--] file..." << '\n'
         << '\n'
         << "Options:" << '\n'
         << "  --help, -h                  Produce this help message and quit." << '\n'
         << "  --version                   Print the build version and quit." << '\n'
         << "  --raw=ARCH                  Read flat code using a listed architecture or thumb-le." << '\n'
         << "  --base=ADDR                 Hexadecimal load address for --raw (default 0)." << '\n'
         << "  --verbose, -v               Print progress information to stderr." << '\n'
         << "  --print-sections[=FILE]     Print information about sections of the executable file." << '\n'
         << "  --print-symbols[=FILE]      Print the symbols from the executable file." << '\n'
         << "  --print-instructions[=FILE] Print parsed instructions to the file." << '\n'
         << "  --print-cfg[=FILE]          Print control flow graph in DOT language to the file." << '\n'
         << "  --print-ir[=FILE]           Print intermediate representation in DOT language to the file." << '\n'
         << "  --print-regions[=FILE]      Print results of structural analysis in DOT language to the file." << '\n'
         << "  --print-cxx[=FILE]          Print reconstructed program into given file." << '\n'
         << "  --print-ranges[=FILE]       Map instructions to C++ text (address, UTF-16 start, end)." << '\n'
         << "  --demangle                  Append decoded C++ names to --print-symbols." << '\n'
         << "  --from=ADDR --to=ADDR       Disassemble [from, to), hexadecimal addresses." << '\n'
         << "  --range=START:END           Select a hexadecimal [start, end) range. Repeatable." << '\n'
         << '\n'
         << branding.applicationName() << " is a command-line native code to C/C++ decompiler." << '\n'
         << "It parses given files, decompiles them, and prints the requested" << '\n'
         << "information (by default, C++ code) to the specified files." << '\n'
         << "When a file name is '-' or omitted, stdout is used." << '\n'
         << '\n';

    qout << "Version: " << branding.applicationVersion() << '\n';

    qout << "Available architectures:";
    foreach (auto architecture, nc::core::arch::ArchitectureRepository::instance()->architectures()) {
        qout << " " << architecture->name();
    }
    qout << '\n';
    qout << "Available parsers:";
    foreach(auto parser, nc::core::input::ParserRepository::instance()->parsers()) {
        qout << " " << parser->name();
    }
    qout << '\n';
    if (!branding.reportBugsTo().isEmpty()) {
        qout << "Report bugs to: " << branding.reportBugsTo() << '\n';
    }
    qout << "License: " << branding.licenseName() << " <" << branding.licenseUrl() << ">" << '\n';
}

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    // Qt applies the user's locale. Capstone prints immediates with printf,
    // so a decimal comma would turn "#-1.0" into two operands.
    std::setlocale(LC_NUMERIC, "C");
    qout.setCodec("UTF-8");

    try {
        QString sectionsFile;
        QString symbolsFile;
        QString instructionsFile;
        QString cfgFile;
        QString irFile;
        QString regionsFile;
        QString cxxFile;
        QString rangesFile;
        boost::optional<nc::ByteAddr> from, to, base;
        QString raw;
        std::vector<AddressRange> ranges;
        bool autoDefault = true;
        bool verbose = false;
        bool demangle = false;

        QStringList files;

        auto args = QCoreApplication::arguments();

        for (int i = 1; i < args.size(); ++i) {
            QString arg = args[i];
            if (arg == "--help" || arg == "-h") {
                help();
                return 0;
            } else if (arg == "--version") {
                qout << "nocode " << nc::branding().applicationVersion() << '\n';
                return 0;
            } else if (arg == "--verbose" || arg == "-v") {
                verbose = true;
            } else if (arg == "--demangle") {
                demangle = true;
            } else if (arg.startsWith("--raw=")) {
                if (!raw.isEmpty() || arg.size() == 6) throw nc::Exception("expected a single --raw=ARCH");
                raw = arg.mid(6);
            } else if (arg.startsWith("--base=")) {
                if (base) throw nc::Exception("duplicate --base address");
                base = parseAddress(arg.mid(7));
            } else if (arg.startsWith("--from=") || arg.startsWith("--to=")) {
                auto &bound = arg.startsWith("--from=") ? from : to;
                if (bound) {
                    throw nc::Exception("duplicate address bound, use --range for multiple intervals");
                }
                bound = parseAddress(arg.section('=', 1));
            } else if (arg.startsWith("--range=")) {
                const auto bounds = arg.section('=', 1).split(':');
                if (bounds.size() != 2) {
                    throw nc::Exception("expected --range=START:END");
                }
                ranges.push_back(checkedRange(parseAddress(bounds[0]), parseAddress(bounds[1])));

            #define FILE_OPTION(option, variable)       \
            } else if (arg == option) {                 \
                variable = "-";                         \
                autoDefault = false;                    \
            } else if (arg.startsWith(option "=")) {    \
                variable = arg.section('=', 1);         \
                if (variable.isEmpty()) {               \
                    throw nc::Exception("empty output filename for " option); \
                }                                       \
                autoDefault = false;

            FILE_OPTION("--print-sections", sectionsFile)
            FILE_OPTION("--print-symbols", symbolsFile)
            FILE_OPTION("--print-instructions", instructionsFile)
            FILE_OPTION("--print-cfg", cfgFile)
            FILE_OPTION("--print-ir", irFile)
            FILE_OPTION("--print-regions", regionsFile)
            FILE_OPTION("--print-cxx", cxxFile)
            FILE_OPTION("--print-ranges", rangesFile)

            #undef FILE_OPTION

            } else if (arg == "--") {
                while (++i < args.size()) {
                    files.append(args[i]);
                }
            } else if (arg.startsWith("-")) {
                throw nc::Exception(QString("unknown argument: %1").arg(arg));
            } else {
                files.append(args[i]);
            }
        }

        if (from || to) {
            if (!from || !to) {
                throw nc::Exception("--from and --to must be supplied together");
            }
            ranges.push_back(checkedRange(*from, *to));
        }
        std::sort(ranges.begin(), ranges.end());
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            const auto &range = ranges[i];
            if (i && range.start() < ranges[i - 1].end()) {
                throw nc::Exception("overlapping address ranges");
            }
        }
        if (demangle && symbolsFile.isEmpty()) {
            throw nc::Exception("--demangle requires --print-symbols");
        }
        if (autoDefault) {
            cxxFile = "-";
        }

        if (files.empty()) {
            throw nc::Exception("no input files");
        }
        if (base && raw.isEmpty()) throw nc::Exception("--base requires --raw=ARCH");
        if (!raw.isEmpty() && files.size() != 1) throw nc::Exception("--raw requires exactly one input file");

        nc::core::Context context;

        if (verbose) {
            context.setLogToken(nc::LogToken(std::make_shared<nc::StreamLogger>(qerr)));
        }

        foreach (const QString &filename, files) {
            try {
                if (raw.isEmpty()) {
                    nc::core::Driver::parse(context, filename);
                } else {
                    loadRaw(context, filename, raw, base ? *base : 0);
                }
            } catch (const nc::Exception &e) {
                throw nc::Exception(filename + ":" + e.unicodeWhat());
            } catch (const std::exception &e) {
                throw nc::Exception(filename + ":" + e.what());
            }
        }

        openFileForWritingAndCall(sectionsFile, [&](QTextStream &out) { printSections(context, out); });
        openFileForWritingAndCall(symbolsFile, [&](QTextStream &out) { printSymbols(context, out, demangle); });

        const bool decompile = !cfgFile.isEmpty() || !irFile.isEmpty() || !regionsFile.isEmpty() ||
                               !cxxFile.isEmpty() || !rangesFile.isEmpty();
        if (!instructionsFile.isEmpty() || decompile) {
            disassemble(context, ranges);
            openFileForWritingAndCall(instructionsFile, [&](QTextStream &out) { context.instructions()->print(out); });

            if (decompile) {
                nc::core::Driver::decompile(context);

                openFileForWritingAndCall(cfgFile,     [&](QTextStream &out) { context.program()->print(out); });
                openFileForWritingAndCall(irFile,      [&](QTextStream &out) { context.functions()->print(out); });
                openFileForWritingAndCall(regionsFile, [&](QTextStream &out) { printRegionGraphs(context, out); });
                if (rangesFile.isEmpty()) {
                    openFileForWritingAndCall(cxxFile, [&](QTextStream &out) { context.tree()->print(out); });
                } else {
                    const nocode::SourceMap map(*context.tree());
                    openFileForWritingAndCall(cxxFile, [&](QTextStream &out) { out << map.text(); });
                    openFileForWritingAndCall(rangesFile, [&](QTextStream &out) { map.printRanges(out); });
                }
            }
        }
        qout.flush();
        if (qout.status() != QTextStream::Ok) {
            throw nc::Exception("could not write standard output");
        }
    } catch (const nc::Exception &e) {
        qerr << self << ": " << e.unicodeWhat() << '\n';
        return 1;
    }

    return 0;
}

/* vim:set et sts=4 sw=4: */

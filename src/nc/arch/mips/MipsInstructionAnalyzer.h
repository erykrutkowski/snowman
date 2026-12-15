/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>
#include <nc/core/irgen/InstructionAnalyzer.h>

namespace nc { namespace arch { namespace mips {

class MipsArchitecture;

class MipsInstructionAnalyzer: public core::irgen::InstructionAnalyzer {
    const MipsArchitecture *architecture_;

public:
    explicit MipsInstructionAnalyzer(const MipsArchitecture *architecture): architecture_(architecture) {}

protected:
    void doCreateStatements(const core::arch::Instructions *instructions, core::ir::Program *program,
                            const CancellationToken &canceled, const LogToken &log) override;
    void doCreateStatements(const core::arch::Instruction *instruction, core::ir::Program *program) override;
};

}}} // namespace nc::arch::mips

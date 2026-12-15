/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */
/* Based on the MIPS work of Markus Gothe and hlide in lsm/snowman, branch delayslot. */

#include "MipsInstructionAnalyzer.h"

#include <cstdint>
#include <cstring>
#include <set>

#include <nc/common/CancellationToken.h>
#include <nc/common/Exception.h>
#include <nc/common/make_unique.h>
#include <nc/core/arch/Instructions.h>
#include <nc/core/ir/Program.h>
#include <nc/core/irgen/Expressions.h>

#include "MipsArchitecture.h"
#include "MipsInstruction.h"
#include "MipsRegisters.h"

namespace nc { namespace arch { namespace mips {

namespace {

using namespace core::irgen::expressions;

class Factory: public ExpressionFactory<Factory> {
public:
    explicit Factory(const MipsArchitecture *architecture): ExpressionFactory<Factory>(architecture) {}
};

using Emit = ExpressionFactoryCallback<Factory>;

// Decode fixed fields directly so that Capstone aliases (move, li, b, beqz)
// cannot change the number or the signedness of the operands.
struct Encoding {
    std::uint32_t word;
    unsigned op, rs, rt, rd, shift, function;
    std::int32_t displacement;

    Encoding(const core::arch::Instruction *instruction, ByteOrder order) {
        const auto *mips = checked_cast<const MipsInstruction *>(instruction);
        std::memcpy(&word, mips->bytes(), sizeof(word));
        order.convertFrom(word);
        op = word >> 26;
        rs = (word >> 21) & 31;
        rt = (word >> 16) & 31;
        rd = (word >> 11) & 31;
        shift = (word >> 6) & 31;
        function = word & 63;
        displacement = static_cast<std::int32_t>((word & 0xffff) ^ 0x8000) - 0x8000;
    }

    bool indirect() const { return op == 0 && (function == 8 || function == 9); }
    bool delayed() const { return indirect() || (op >= 1 && op <= 7); }

    std::uint32_t destination(std::uint32_t pc) const {
        if (op == 2 || op == 3) {
            return ((pc + 4) & 0xf0000000) | ((word & 0x03ffffff) << 2);
        }
        return pc + 4 + displacement * 4;
    }
};

const core::arch::Register *gpr(unsigned index) {
    return MipsRegisters::getRegister(MipsRegisters::ZERO + index);
}

TermExpression readGpr(unsigned index) {
    if (!index) {
        return term(std::make_unique<core::ir::Constant>(SizedValue(32, 0)));
    }
    return term(MipsInstructionAnalyzer::createTerm(gpr(index)));
}

void liftScalar(const Emit &append, const Encoding &insn) {
    if (insn.op >= 16 && insn.op <= 19 && insn.rs == 8) {
        throw nc::Exception("Unsupported MIPS coprocessor branch");
    }
    const auto rs = readGpr(insn.rs);
    const auto rt = readGpr(insn.rt);
    const auto rd = regizter(gpr(insn.rd));
    const auto dest = regizter(gpr(insn.rt));
    const auto immediate = constant(insn.displacement, 32);
    const auto mask = constant(insn.word & 0xffff, 32);
    const auto address = rs + immediate;
    switch (insn.op) {
        case 0:
            if (insn.word == 0) {
                return;
            }
            switch (insn.function) {
                case 0: append[rd ^= rt << constant(insn.shift, 32)]; return;
                case 2:
                    if (insn.rs != 0) { break; } // rotr
                    append[rd ^= unsigned_(rt) >> constant(insn.shift, 32)];
                    return;
                case 3: append[rd ^= signed_(rt) >> constant(insn.shift, 32)]; return;
                case 33: append[rd ^= rs + rt]; return;
                case 35: append[rd ^= rs - rt]; return;
                case 36: append[rd ^= rs & rt]; return;
                case 37: append[rd ^= rs | rt]; return;
                case 38: append[rd ^= rs ^ rt]; return;
                case 39: append[rd ^= ~(rs | rt)]; return;
                case 42: append[rd ^= zero_extend(signed_(rs) < rt)]; return;
                case 43: append[rd ^= zero_extend(unsigned_(rs) < rt)]; return;
            }
            break;
        case 9: append[dest ^= rs + immediate]; return; // addiu sign-extends
        case 10: append[dest ^= zero_extend(signed_(rs) < immediate)]; return;
        case 11: append[dest ^= zero_extend(unsigned_(rs) < immediate)]; return;
        case 12: append[dest ^= rs & mask]; return;
        case 13: append[dest ^= rs | mask]; return;
        case 14: append[dest ^= rs ^ mask]; return;
        case 15: append[dest ^= constant(insn.word << 16, 32)]; return;
        case 32: append[dest ^= sign_extend(dereference(address, 8))]; return;
        case 33: append[dest ^= sign_extend(dereference(address, 16))]; return;
        case 35: append[dest ^= dereference(address, 32)]; return;
        case 36: append[dest ^= zero_extend(dereference(address, 8))]; return;
        case 37: append[dest ^= zero_extend(dereference(address, 16))]; return;
        case 40: append[dereference(address, 8) ^= truncate(rt)]; return;
        case 41: append[dereference(address, 16) ^= truncate(rt)]; return;
        case 43: append[dereference(address, 32) ^= rt]; return;
        case 20: case 21: case 22: case 23:
            throw nc::Exception("MIPS branch-likely requires conditional delay-slot execution");
    }
    append(std::make_unique<core::ir::InlineAssembly>());
}

void liftTransfer(Factory &factory, core::ir::Program *program, const core::arch::Instruction *instruction,
                  const Encoding &branch, const core::arch::Instruction *slot, const Encoding &delay) {
    const auto target = regizter(MipsRegisters::target());
    const auto taken = regizter(MipsRegisters::taken());
    const auto rs = readGpr(branch.rs);
    const auto rt = readGpr(branch.rt);
    const auto pc = static_cast<std::uint32_t>(instruction->addr());
    const bool link = branch.op == 3 || (branch.indirect() && branch.function == 9 && branch.rd);
    const bool unconditional = branch.op == 4 && branch.rs == branch.rt;
    Emit before(factory, program->getBasicBlockForInstruction(instruction), instruction);

    // Evaluate the condition or register target before the slot can change it.
    switch (branch.op) {
        case 0: before[target ^= rs]; break;
        case 1:
            if (branch.rt == 0) {
                before[taken ^= signed_(rs) < constant(0)];
            } else if (branch.rt == 1) {
                before[taken ^= ~(signed_(rs) < constant(0))];
            } else {
                throw nc::Exception("Unsupported MIPS REGIMM branch");
            }
            break;
        case 4: before[taken ^= rs == rt]; break;
        case 5: before[taken ^= ~(rs == rt)]; break;
        case 6: before[taken ^= signed_(rs) <= constant(0)]; break;
        case 7: before[taken ^= ~(signed_(rs) <= constant(0))]; break;
    }
    if (link) {
        before[regizter(gpr(branch.indirect() ? branch.rd : 31)) ^= constant(pc + 8, 32)];
    }

    // The pair is one control-flow unit. The terminator ends at PC + 8.
    Emit after(factory, program->getBasicBlockForInstruction(slot), slot);
    liftScalar(after, delay);
    if (branch.indirect()) {
        if (link) {
            after[call(target)];
        } else {
            after[jump(target)];
        }
    } else if (branch.op == 2 || branch.op == 3) {
        const auto absolute = constant(branch.destination(pc), 32);
        if (link) {
            after[call(absolute)];
        } else {
            after[jump(absolute)];
        }
    } else {
        const auto relative = constant(branch.destination(pc), 32);
        if (unconditional) {
            after[jump(relative)];
        } else {
            after[jump(taken, relative, program->createBasicBlock(pc + 8))];
        }
    }
}

} // anonymous namespace

void MipsInstructionAnalyzer::doCreateStatements(const core::arch::Instructions *instructions,
        core::ir::Program *program, const CancellationToken &canceled, const LogToken &) {
    Factory factory(architecture_);
    const auto all = instructions->all();
    std::set<ByteAddr> slotsUsed, destinations;
    for (auto it = all.begin(); it != all.end(); ++it) {
        canceled.poll();
        const auto *instruction = (*it).get();
        const Encoding insn(instruction, architecture_->byteOrder());
        if (!insn.delayed()) {
            liftScalar(Emit(factory, program->getBasicBlockForInstruction(instruction), instruction), insn);
            continue;
        }
        ++it;
        if (it == all.end() || (*it)->addr() != instruction->endAddr()) {
            throw nc::Exception("Missing MIPS delay slot");
        }
        const auto *slot = (*it).get();
        const Encoding delay(slot, architecture_->byteOrder());
        if (delay.delayed()) {
            throw nc::Exception("Unsupported control transfer in MIPS delay slot");
        }
        slotsUsed.insert(slot->addr());
        if (!insn.indirect()) {
            destinations.insert(insn.destination(instruction->addr()));
        }
        liftTransfer(factory, program, instruction, insn, slot, delay);
    }
    for (const auto address : destinations) {
        if (slotsUsed.count(address)) {
            throw nc::Exception("Unsupported direct jump into a MIPS delay slot");
        }
    }
}

void MipsInstructionAnalyzer::doCreateStatements(const core::arch::Instruction *instruction,
                                                  core::ir::Program *program) {
    const Encoding insn(instruction, architecture_->byteOrder());
    if (insn.delayed()) {
        throw nc::Exception("Missing MIPS delay slot");
    }
    Factory factory(architecture_);
    liftScalar(Emit(factory, program->getBasicBlockForInstruction(instruction), instruction), insn);
}

}}} // namespace nc::arch::mips

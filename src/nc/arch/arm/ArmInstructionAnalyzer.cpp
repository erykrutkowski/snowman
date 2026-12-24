/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmInstructionAnalyzer.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include <QCoreApplication>

#include <boost/optional.hpp>
#include <boost/range/size.hpp>

#include <nc/common/CheckedCast.h>
#include <nc/common/Foreach.h>
#include <nc/common/Unreachable.h>
#include <nc/common/make_unique.h>

#include <nc/core/arch/Capstone.h>
#include <nc/core/ir/Program.h>
#include <nc/core/irgen/Expressions.h>
#include <nc/core/irgen/Numeric.h>
#include <nc/core/irgen/InvalidInstructionException.h>

#include "ArmArchitecture.h"
#include "ArmInstruction.h"
#include "ArmRegisters.h"

namespace nc {
namespace arch {
namespace arm {

namespace {

class ArmExpressionFactory: public core::irgen::expressions::ExpressionFactory<ArmExpressionFactory> {
public:
    ArmExpressionFactory(const core::arch::Architecture *architecture):
        core::irgen::expressions::ExpressionFactory<ArmExpressionFactory>(architecture)
    {}

    /** Fix the operand sizes, so the expression can be reused as a value. */
    template<class E>
    core::irgen::expressions::TermExpression value(E expression) const {
        computeSize(expression, 0);
        return core::irgen::expressions::term(createTerm(expression));
    }
};

typedef core::irgen::expressions::ExpressionFactoryCallback<ArmExpressionFactory> ArmExpressionFactoryCallback;

NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, z)
NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, n)
NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, c)
NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, v)

NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, less)
NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, less_or_equal)
NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, below_or_equal)

NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, sp)
NC_DEFINE_REGISTER_EXPRESSION(ArmRegisters, pc)

} // anonymous namespace

class ArmInstructionAnalyzerImpl {
    Q_DECLARE_TR_FUNCTIONS(ArmInstructionAnalyzerImpl)

    core::arch::Capstone capstone_;
    ArmExpressionFactory factory_;
    core::ir::Program *program_;
    const ArmInstruction *instruction_;
    core::arch::CapstoneInstructionPtr instr_;
    const cs_arm *detail_;

    typedef core::irgen::expressions::TermExpression Value;

public:
    ArmInstructionAnalyzerImpl(const ArmArchitecture *architecture):
        capstone_(CS_ARCH_ARM, CS_MODE_ARM), factory_(architecture)
    {}

    void createStatements(const ArmInstruction *instruction, core::ir::Program *program) {
        assert(instruction != nullptr);
        assert(program != nullptr);

        program_ = program;
        instruction_ = instruction;

        auto instructionBasicBlock = program_->getBasicBlockForInstruction(instruction_);
        if (instruction->isIT()) return; // The following instructions carry the predicates.
        instr_ = disassemble(instruction);
        if (!instr_ || !instr_->detail) {
            throw core::irgen::InvalidInstructionException(tr("Cannot decode ARM instruction."));
        }
        if (instr_->id == ARM_INS_NOP) return; // Often the space between two functions.
        auto &detail = instr_->detail->arm;
        detail.cc = instruction->condition();
        detail.update_flags = instruction->updatesFlags();
        // Bundled Capstone attaches a T32 address shift to Rt instead of
        // the memory operand. A load/store never shifts the data register.
        if ((instruction->csMode() & CS_MODE_THUMB) && detail.op_count == 2 &&
            detail.operands[1].type == ARM_OP_MEM && detail.operands[1].mem.index != ARM_REG_INVALID &&
            detail.operands[1].shift.type == ARM_SFT_INVALID && detail.operands[0].shift.type == ARM_SFT_LSL) {
            detail.operands[1].shift = detail.operands[0].shift;
            detail.operands[0].shift.type = ARM_SFT_INVALID;
        }
        detail_ = &detail;

        if (detail_->cc == ARM_CC_AL) {
            createBody(instructionBasicBlock);
        } else {
            auto directSuccessor = program_->createBasicBlock(instruction_->endAddr());

            auto bodyBasicBlock = program_->createBasicBlock();
            createCondition(instructionBasicBlock, bodyBasicBlock, directSuccessor);
            createBody(bodyBasicBlock);

            if (!bodyBasicBlock->getTerminator()) {
                using namespace core::irgen::expressions;
                ArmExpressionFactoryCallback _(factory_, bodyBasicBlock, instruction);
                _[jump(directSuccessor)];
            }
        }
    }

private:
    core::arch::CapstoneInstructionPtr disassemble(const ArmInstruction *instruction) {
        capstone_.setMode(instruction->csMode());
        return capstone_.disassemble(instruction->addr(), instruction->bytes(), instruction->size());
    }

    void createCondition(core::ir::BasicBlock *conditionBasicBlock, core::ir::BasicBlock *bodyBasicBlock, core::ir::BasicBlock *directSuccessor) {
        using namespace core::irgen::expressions;

        ArmExpressionFactoryCallback _(factory_, conditionBasicBlock, instruction_);

        switch (detail_->cc) {
        case ARM_CC_INVALID:
            throw core::irgen::InvalidInstructionException(tr("Invalid condition code."));
        case ARM_CC_EQ:
            _[jump( z, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_NE:
            _[jump(~z, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_HS:
            _[jump( c, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_LO:
            _[jump(~c, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_MI:
            _[jump( n, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_PL:
            _[jump(~n, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_VS:
            _[jump( v, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_VC:
            _[jump(~v, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_HI:
            _[jump(~below_or_equal, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_LS:
            _[jump( below_or_equal, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_GE:
            _[jump(~less, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_LT:
            _[jump( less, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_GT:
            _[jump(~less_or_equal, bodyBasicBlock, directSuccessor)];
            break;
        case ARM_CC_LE:
            _[jump( less_or_equal, bodyBasicBlock, directSuccessor)];
            break;
        default:
            unreachable();
        };
    }

    bool thumb() const { return instruction_->csMode() & CS_MODE_THUMB; }

    /** An A32 word, a T16 halfword, or the first and second T32 halfwords. */
    std::uint32_t encoding() const {
        const auto *bytes = instruction_->bytes();
        const bool big = instruction_->csMode() & CS_MODE_BIG_ENDIAN;
        auto half = [&](int i) -> std::uint32_t {
            return big ? (bytes[i] << 8) | bytes[i + 1] : (bytes[i + 1] << 8) | bytes[i];
        };
        if (instruction_->size() == 2) return half(0);
        return thumb() || big ? (half(0) << 16) | half(2) : (half(2) << 16) | half(0);
    }

    static Value bit(const Value &value, unsigned position, const ArmExpressionFactory &factory) {
        using namespace core::irgen::expressions;
        return factory.value(~(((unsigned_(value) >> constant(position, 32)) & constant(1, 32)) == constant(0, 32)));
    }

    /**
     * Shift by a register. A32 and T32 use its low byte. Only ROR wraps
     * modulo 32. Logical shifts by 32 or more produce zero, ASR fills the
     * entire word with the sign bit. Every emitted C++ shift stays below 32.
     */
    Value shiftByRegister(unsigned kind, const Value &value, const Value &amount) const {
        using namespace core::irgen::expressions;
        const auto count = amount & constant(255, 32);
        const auto bits = amount & constant(31, 32);
        const auto large = unsigned_(count) >= constant(32, 32);
        switch (kind) {
            case ARM_INS_ROR: {
                const auto back = (constant(32, 32) - bits) & constant(31, 32);
                return factory_.value((unsigned_(value) >> bits) | (value << back));
            }
            case ARM_INS_ASR:
                return factory_.value(signed_(value) >> ((bits | -zero_extend(large, 32)) & constant(31, 32)));
            case ARM_INS_LSR:
                return factory_.value((unsigned_(value) >> bits) & -zero_extend(~large, 32));
            default:
                return factory_.value((value << bits) & -zero_extend(~large, 32));
        }
    }

    /** A zero shift keeps C. Otherwise C is the last bit shifted out. */
    Value carryByRegister(unsigned kind, const Value &value, const Value &amount) const {
        using namespace core::irgen::expressions;
        const auto count = amount & constant(255, 32);
        const auto preserve = count == constant(0, 32);
        const auto pos = (count - constant(1, 32)) & constant(31, 32);
        const auto bit = ~(((unsigned_(value) >> pos) & constant(1, 32)) == constant(0, 32));
        const auto beyond = unsigned_(count) > constant(32, 32);
        switch (kind) {
            case ARM_INS_LSL: {
                const auto back = (constant(32, 32) - count) & constant(31, 32);
                const auto carry = ~(((unsigned_(value) >> back) & constant(1, 32)) == constant(0, 32));
                return factory_.value((preserve & c) | (~preserve & ~beyond & carry));
            }
            case ARM_INS_LSR:
                return factory_.value((preserve & c) | (~preserve & ~beyond & bit));
            case ARM_INS_ASR:
                return factory_.value((preserve & c) | (~preserve & ~beyond & bit) |
                                      (beyond & (signed_(value) < constant(0))));
            default:
                return factory_.value((preserve & c) | (~preserve & bit));
        }
    }

    static unsigned shiftKind(arm_shifter type) {
        switch (type) {
            case ARM_SFT_ASR_REG: return ARM_INS_ASR;
            case ARM_SFT_LSR_REG: return ARM_INS_LSR;
            case ARM_SFT_ROR_REG: return ARM_INS_ROR;
            default: return ARM_INS_LSL;
        }
    }

    Value rotateThroughCarry(const Value &value) const {
        using namespace core::irgen::expressions;
        return factory_.value((zero_extend(c, 32) << constant(31, 32)) | (unsigned_(value) >> constant(1, 32)));
    }

    /**
     * Carry out of the barrel shifter for a flag-setting logical operation.
     * Nothing is returned when the instruction leaves C unchanged.
     */
    boost::optional<Value> shifterCarry(std::size_t index) const {
        using namespace core::irgen::expressions;
        const auto &op = detail_->operands[index];
        if (op.type == ARM_OP_IMM) {
            // A rotated immediate copies its top bit to C. The rotation is
            // the A32 rot field, or i:imm3 of at least 0b0100 in T32.
            const auto word = encoding();
            const bool rotated = thumb() ? instruction_->size() == 4 && (word & 0x04004000) : (word & 0xf00) != 0;
            if (!rotated) return boost::none;
            return factory_.value(constant(static_cast<std::uint32_t>(op.imm) >> 31, 1));
        }
        if (op.type != ARM_OP_REG || op.shift.type == ARM_SFT_INVALID) return boost::none;
        const auto value = term(createRegisterAccess(op.reg));
        const unsigned amount = op.shift.value;
        switch (op.shift.type) {
            case ARM_SFT_LSL:
                if (!amount || amount > 31) return boost::none;
                return bit(value, 32 - amount, factory_);
            case ARM_SFT_LSR: case ARM_SFT_ASR: case ARM_SFT_ROR:
                if (!amount || amount > 32) return boost::none;
                return bit(value, amount - 1, factory_);
            case ARM_SFT_RRX:
                return bit(value, 0, factory_);
            default:
                return carryByRegister(shiftKind(op.shift.type), value, term(createRegisterAccess(amount)));
        }
    }

    void logicalFlags(const ArmExpressionFactoryCallback &out, const Value &result) const {
        using namespace core::irgen::expressions;
        out[n ^= signed_(result) < constant(0), z ^= result == constant(0),
            less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
    }

    /** Write the result of MOV, AND and similar operations. V never changes. */
    void writeLogical(core::ir::BasicBlock *body, Value result, const boost::optional<Value> &carry) {
        using namespace core::irgen::expressions;
        ArmExpressionFactoryCallback out(factory_, body, instruction_);
        const bool branch = getOperandRegister(0) == ARM_REG_PC;
        if (carry && detail_->update_flags && !branch) {
            // The destination can alias a source and RRX reads the old
            // carry. Compute the result, then C, then overwrite registers.
            const MemoryLocationExpression saved(core::ir::MemoryLocation(
                core::ir::MemoryDomain::LAST_REGISTER, 0, 32));
            out[saved ^= std::move(result)];
            out[c ^= *carry];
            result = factory_.value(saved);
        }
        out[operand(0) ^= std::move(result)];
        if (!handleWriteToPC(body) && detail_->update_flags) logicalFlags(out, operand(0));
    }

    /** Compute a value for the flags alone, as TST and TEQ do. */
    void testLogical(core::ir::BasicBlock *body, const Value &result, const boost::optional<Value> &carry) {
        using namespace core::irgen::expressions;
        ArmExpressionFactoryCallback out(factory_, body, instruction_);
        // Set N and Z first. An RRX operand still needs the incoming C.
        out[n ^= signed_(result) < constant(0), z ^= result == constant(0)];
        if (carry) out[c ^= *carry];
        out[less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
    }

    void createShift(core::ir::BasicBlock *body, unsigned kind) {
        using namespace core::irgen::expressions;
        ArmExpressionFactoryCallback out(factory_, body, instruction_);
        const bool compact = detail_->op_count == 2;
        const auto value = operand(compact ? 0 : 1);
        const auto amount = operand(compact ? 1 : 2);
        // Set C first, since the destination can alias the count.
        if (detail_->update_flags) out[c ^= carryByRegister(kind, value, amount)];
        out[operand(0) ^= shiftByRegister(kind, value, amount)];
        if (!handleWriteToPC(body) && detail_->update_flags) logicalFlags(out, operand(0));
    }

    void assembly(const ArmExpressionFactoryCallback &out,
                  core::ir::InlineAssembly::Role role = core::ir::InlineAssembly::Role::Opaque) const {
        out(std::make_unique<core::ir::InlineAssembly>(role));
    }

    /** RdLo:RdHi. An even pair is one 64-bit value in AAPCS32. */
    bool evenPair() const {
        const auto low = getOperandRegister(0);
        return !(instruction_->csMode() & CS_MODE_BIG_ENDIAN) && low >= unsigned(ARM_REG_R0) &&
               low <= unsigned(ARM_REG_R10) && (low - ARM_REG_R0) % 2 == 0 && getOperandRegister(1) == low + 1;
    }

    /** Signed or unsigned products that need more than 32 bits, or halfwords. */
    bool multiply(const ArmExpressionFactoryCallback &out) const {
        using namespace core::irgen::expressions;
        const auto id = instr_->id;
        const auto wide = [&](std::size_t i) { return factory_.value(sign_extend(operand(i), 64)); };
        const auto half = [&](std::size_t i, bool top, SmallBitSize size) -> Value {
            auto value = top ? factory_.value(unsigned_(operand(i)) >> constant(16, 32)) : operand(i);
            return factory_.value(sign_extend(truncate(std::move(value), 16), size));
        };
        // Add modulo 2^32 after narrowing the wide product.
        const auto narrow = [&](Value product, unsigned shift) {
            return factory_.value(truncate(unsigned_(product) >> constant(shift, 64), 32));
        };
        switch (id) {
            case ARM_INS_SMMUL: case ARM_INS_SMMULR: case ARM_INS_SMMLA:
            case ARM_INS_SMMLAR: case ARM_INS_SMMLS: case ARM_INS_SMMLSR: {
                // The most significant word of (Ra << 32) +/- Rn * Rm. The
                // low half of Ra << 32 is zero, so it never adds a carry.
                auto product = factory_.value(wide(1) * wide(2));
                if (id == ARM_INS_SMMLS || id == ARM_INS_SMMLSR) product = factory_.value(-product);
                if (id == ARM_INS_SMMULR || id == ARM_INS_SMMLAR || id == ARM_INS_SMMLSR) {
                    product = factory_.value(product + constant(0x80000000u, 64));
                }
                auto high = narrow(std::move(product), 32);
                if (id == ARM_INS_SMMUL || id == ARM_INS_SMMULR) out[operand(0) ^= std::move(high)];
                else out[operand(0) ^= operand(3) + high];
                return true;
            }
            case ARM_INS_SMULBB: case ARM_INS_SMULBT: case ARM_INS_SMULTB: case ARM_INS_SMULTT:
                out[operand(0) ^= half(1, id == ARM_INS_SMULTB || id == ARM_INS_SMULTT, 32) *
                                  half(2, id == ARM_INS_SMULBT || id == ARM_INS_SMULTT, 32)];
                return true;
            case ARM_INS_SMLABB: case ARM_INS_SMLABT: case ARM_INS_SMLATB: case ARM_INS_SMLATT:
                out[operand(0) ^= operand(3) + half(1, id == ARM_INS_SMLATB || id == ARM_INS_SMLATT, 32) *
                                               half(2, id == ARM_INS_SMLABT || id == ARM_INS_SMLATT, 32)];
                return true;
            case ARM_INS_SMULWB: case ARM_INS_SMULWT:
                out[operand(0) ^= narrow(factory_.value(wide(1) * half(2, id == ARM_INS_SMULWT, 64)), 16)];
                return true;
            case ARM_INS_SMLAWB: case ARM_INS_SMLAWT:
                out[operand(0) ^= operand(3) +
                    narrow(factory_.value(wide(1) * half(2, id == ARM_INS_SMLAWT, 64)), 16)];
                return true;
            case ARM_INS_UMLAL: case ARM_INS_SMLAL: case ARM_INS_UMAAL:
            case ARM_INS_SMLALBB: case ARM_INS_SMLALBT: case ARM_INS_SMLALTB: case ARM_INS_SMLALTT: {
                const bool uns = id == ARM_INS_UMLAL || id == ARM_INS_UMAAL;
                auto product = uns ? factory_.value(zero_extend(operand(2), 64) * zero_extend(operand(3), 64)) :
                    id == ARM_INS_SMLAL ? factory_.value(wide(2) * wide(3)) :
                    factory_.value(half(2, id == ARM_INS_SMLALTB || id == ARM_INS_SMLALTT, 64) *
                                   half(3, id == ARM_INS_SMLALBT || id == ARM_INS_SMLALTT, 64));
                const MemoryLocationExpression saved(core::ir::MemoryLocation(
                    core::ir::MemoryDomain::LAST_REGISTER, 64, 64));
                if (id == ARM_INS_UMAAL) {
                    // Two independent 32-bit addends cannot overflow 64 bits.
                    out[saved ^= product + zero_extend(operand(0), 64) + zero_extend(operand(1), 64)];
                } else if (evenPair()) {
                    out[saved ^= operand(0, 64) + product];
                } else {
                    out[saved ^= ((zero_extend(operand(1), 64) << constant(32, 64)) |
                                  zero_extend(operand(0), 64)) + product];
                }
                if (id != ARM_INS_UMAAL && evenPair()) {
                    out[operand(0, 64) ^= saved];
                } else {
                    out[operand(0) ^= truncate(saved, 32),
                        operand(1) ^= truncate(unsigned_(saved) >> constant(32, 64), 32)];
                }
                if (detail_->update_flags) {
                    out[n ^= signed_(saved) < constant(0), z ^= saved == constant(0),
                        less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
                }
                return true;
            }
            default:
                return false;
        }
    }

    /** Clamp a signed value. Each path writes Rd once, so it can alias an input. */
    void saturate(const ArmExpressionFactoryCallback &out, const Value &value, std::int64_t minimum,
                  std::int64_t maximum) {
        using namespace core::irgen::expressions;
        const auto size = value.size();
        auto *next = program_->createBasicBlock(instruction_->endAddr());
        ArmExpressionFactoryCallback low(factory_, program_->createBasicBlock(), instruction_);
        ArmExpressionFactoryCallback check(factory_, program_->createBasicBlock(), instruction_);
        ArmExpressionFactoryCallback high(factory_, program_->createBasicBlock(), instruction_);
        ArmExpressionFactoryCallback normal(factory_, program_->createBasicBlock(), instruction_);
        out[jump(signed_(value) < constant(minimum, size), low.basicBlock(), check.basicBlock())];
        check[jump(signed_(value) > constant(maximum, size), high.basicBlock(), normal.basicBlock())];
        low[operand(0) ^= constant(minimum, 32), jump(next)];
        high[operand(0) ^= constant(maximum, 32), jump(next)];
        if (size == 32) normal[operand(0) ^= value];
        else normal[operand(0) ^= truncate(value, 32)];
        normal[jump(next)];
    }

    /** LDM, STM, VLDM, VSTM, VPUSH and VPOP in all four addressing modes. */
    void transferMultiple(core::ir::BasicBlock *body) {
        using namespace core::irgen::expressions;
        ArmExpressionFactoryCallback out(factory_, body, instruction_);
        const auto id = instr_->id;
        const bool push = id == ARM_INS_VPUSH;
        const bool stack = push || id == ARM_INS_VPOP;
        const bool load = id == ARM_INS_LDM || id == ARM_INS_LDMIB || id == ARM_INS_LDMDA || id == ARM_INS_LDMDB ||
                          id == ARM_INS_VLDMIA || id == ARM_INS_VLDMDB || id == ARM_INS_VPOP;
        const bool down = push || id == ARM_INS_LDMDA || id == ARM_INS_LDMDB || id == ARM_INS_STMDA ||
                          id == ARM_INS_STMDB || id == ARM_INS_VLDMDB || id == ARM_INS_VSTMDB;
        const bool skip = id == ARM_INS_LDMIB || id == ARM_INS_STMIB || id == ARM_INS_LDMDA || id == ARM_INS_STMDA;
        const int first = stack ? 0 : 1;
        const bool update = stack || detail_->writeback;
        const auto baseRegister = stack ? unsigned(ARM_REG_SP) : getOperandRegister(0);

        int total = 0;
        bool overlap = false;
        std::vector<int> sizes;
        for (int i = first; i < detail_->op_count; ++i) {
            const auto reg = getOperandRegister(i);
            if (reg == ARM_REG_INVALID) return assembly(out);
            sizes.push_back(getRegister(reg)->size() / CHAR_BIT);
            total += sizes.back();
            overlap = overlap || reg == baseRegister;
        }
        // The caret forms access user-mode registers or return from an exception.
        if (sizes.empty() || detail_->usermode || baseRegister == ARM_REG_PC || (load && overlap && update)) {
            return assembly(out);
        }

        const auto base = regizter(getRegister(baseRegister));
        auto start = factory_.value(base);
        if (load && overlap) {
            // Later addresses still use the original base register.
            const MemoryLocationExpression saved(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, 32));
            out[saved ^= base];
            start = factory_.value(saved);
        }
        // Registers always occupy ascending addresses in ascending order.
        int offset = (down ? -total : 0) + (skip ? 4 : 0);
        for (int i = first; i < detail_->op_count; ++i) {
            const int size = sizes[i - first];
            const auto reg = regizter(getRegister(getOperandRegister(i)));
            const auto memory = offset ? factory_.value(dereference(start + constant(offset, 32), size * CHAR_BIT))
                                       : factory_.value(dereference(start, size * CHAR_BIT));
            if (load) out[reg ^= memory];
            else out[memory ^= reg];
            offset += size;
        }
        if (update) {
            if (down) out[base ^= base - constant(total, 32)];
            else out[base ^= base + constant(total, 32)];
        }
        if (load) {
            for (int i = first; i < detail_->op_count; ++i) {
                if (handleWriteToPC(body, i)) break;
            }
        }
    }

    /**
     * Exclusive loads read memory normally. An exclusive store writes only
     * while the reservation holds. Keep its status opaque, so a retry loop
     * remains a loop and a failed attempt leaves memory unchanged.
     */
    void exclusive(const ArmExpressionFactoryCallback &out) {
        using namespace core::irgen::expressions;
        const auto id = instr_->id;
        const bool store = id == ARM_INS_STREX || id == ARM_INS_STREXB || id == ARM_INS_STREXH || id == ARM_INS_STREXD;
        const bool pair = id == ARM_INS_LDREXD || id == ARM_INS_STREXD;
        const SmallBitSize size = id == ARM_INS_LDREXB || id == ARM_INS_STREXB ? 8 :
                                  id == ARM_INS_LDREXH || id == ARM_INS_STREXH ? 16 : 32;
        const int data = store ? 1 : 0;
        const int memory = data + (pair ? 2 : 1);
        if (detail_->op_count != memory + 1 || detail_->operands[memory].type != ARM_OP_MEM) return assembly(out);
        auto address = term(createDereferenceAddress(detail_->operands[memory]));
        if (!store) {
            if (pair) {
                if (getOperandRegister(0) == detail_->operands[memory].mem.base) {
                    const MemoryLocationExpression saved(core::ir::MemoryLocation(
                        core::ir::MemoryDomain::LAST_REGISTER, 0, 32));
                    out[saved ^= address];
                    address = factory_.value(saved);
                }
                out[operand(0) ^= *address, operand(1) ^= *(address + constant(4, 32))];
            } else if (size == 32) {
                out[operand(0) ^= *address];
            } else {
                out[operand(0) ^= zero_extend(dereference(address, size), 32)];
            }
            return;
        }
        auto *next = program_->createBasicBlock(instruction_->endAddr());
        ArmExpressionFactoryCallback commit(factory_, program_->createBasicBlock(), instruction_);
        // The architecture requires Rd to differ from the data and address.
        out[operand(0) ^= intrinsic(core::ir::Intrinsic::ARM_EXCLUSIVE_FAILED)];
        out[jump(operand(0) == constant(0, 32), commit.basicBlock(), next)];
        if (pair) commit[*address ^= operand(1), *(address + constant(4, 32)) ^= operand(2)];
        else if (size == 32) commit[*address ^= operand(1)];
        else commit[dereference(address, size) ^= truncate(operand(1), size)];
        commit[jump(next)];
    }

    void divide(const ArmExpressionFactoryCallback &out, bool isSigned) {
        using namespace core::irgen::expressions;
        const auto dividend = operand(1);
        const auto divisor = operand(2);
        const auto zero = constant(0, 32);
        // A-profile SDIV/UDIV define both division by zero and signed
        // overflow. Keep the guards before any write to an aliased source.
        auto *next = program_->createBasicBlock(instruction_->endAddr());
        ArmExpressionFactoryCallback byZero(factory_, program_->createBasicBlock(), instruction_);
        ArmExpressionFactoryCallback normal(factory_, program_->createBasicBlock(), instruction_);
        byZero[operand(0) ^= zero, jump(next)];
        if (isSigned) {
            const auto minimum = constant(0x80000000u, 32);
            ArmExpressionFactoryCallback nonzero(factory_, program_->createBasicBlock(), instruction_);
            ArmExpressionFactoryCallback overflow(factory_, program_->createBasicBlock(), instruction_);
            out[jump(divisor == zero, byZero.basicBlock(), nonzero.basicBlock())];
            nonzero[jump((dividend == minimum) & (divisor == constant(0xffffffffu, 32)),
                         overflow.basicBlock(), normal.basicBlock())];
            overflow[operand(0) ^= minimum, jump(next)];
            normal[operand(0) ^= signed_(dividend) / divisor];
        } else {
            out[jump(divisor == zero, byZero.basicBlock(), normal.basicBlock())];
            normal[operand(0) ^= unsigned_(dividend) / divisor];
        }
        normal[jump(next)];
    }

    /** A part of a D register, given by its Capstone number. */
    core::ir::MemoryLocation vectorLane(unsigned reg, unsigned index, SmallBitSize size) const {
        return getRegister(reg)->memoryLocation().shifted(index * size).resized(size);
    }

    static core::irgen::expressions::MemoryLocationExpression doubleword(unsigned index) {
        return core::irgen::expressions::MemoryLocationExpression(
            ArmRegisters::getRegister(ArmRegisters::D0 + index)->memoryLocation());
    }

    static core::irgen::expressions::MemoryLocationExpression core(unsigned index) {
        return core::irgen::expressions::MemoryLocationExpression(
            ArmRegisters::getRegister(ArmRegisters::R0 + index)->memoryLocation());
    }

    static core::irgen::expressions::TermExpression unknown(SmallBitSize size) {
        return core::irgen::expressions::term(
            std::make_unique<core::ir::Intrinsic>(core::ir::Intrinsic::UNKNOWN, size));
    }

    /** The A32 encoding of an Advanced SIMD instruction. T32 has the same fields. */
    std::uint32_t vectorEncoding() const {
        const auto word = encoding();
        if (thumb() && (word & 0xef000000) == 0xef000000) {
            return 0xf2000000 | ((word >> 4) & 0x01000000) | (word & 0x00ffffff);
        }
        if (thumb() && (word & 0xff000000) == 0xf9000000) return 0xf4000000 | (word & 0x00ffffff);
        return word;
    }

    /** VLD1 to VLD4 and VST1 to VST4, for whole registers and single elements. */
    bool vectorTransfer(const ArmExpressionFactoryCallback &out, std::uint32_t word) {
        using namespace core::irgen::expressions;
        using Assembly = core::ir::InlineAssembly;
        const unsigned first = ((word >> 18) & 16) | ((word >> 12) & 15);
        const unsigned rn = (word >> 16) & 15, rm = word & 15;
        const bool load = word & 0x200000;
        const bool single = word & 0x800000;
        if (rn == 15) return false;

        std::vector<unsigned> registers;
        unsigned elementSize = 0, lane = 0, bytes = 0;
        bool exact = false, replicate = false;
        if (!single) {
            // Number of registers and the distance between those of one structure.
            static const struct { unsigned count, groups, spacing; } forms[] = {
                {4, 1, 1}, {4, 1, 2}, {1, 4, 1}, {2, 2, 2}, {3, 1, 1}, {3, 1, 2},
                {1, 3, 1}, {1, 1, 1}, {2, 1, 1}, {2, 1, 2}, {1, 2, 1}
            };
            const unsigned type = (word >> 8) & 15;
            if (type >= sizeof(forms) / sizeof(*forms)) return false;
            const auto &form = forms[type];
            for (unsigned i = 0; i < form.groups; ++i) {
                for (unsigned j = 0; j < form.count; ++j) registers.push_back(first + i + j * form.spacing);
            }
            bytes = 8 * registers.size();
            exact = form.count == 1;
        } else {
            const unsigned count = ((word >> 8) & 3) + 1;
            unsigned size = (word >> 10) & 3;
            replicate = size == 3;
            if (replicate) size = (word >> 6) & 3;
            if (size == 3 || (replicate && !load)) return false;
            elementSize = 8u << size;
            const unsigned align = (word >> 4) & 15;
            lane = replicate ? 0 : align >> (size + 1);
            const bool wide = replicate ? word & 0x20 : size && ((align >> size) & 1);
            for (unsigned i = 0; i < count; ++i) registers.push_back(first + i * (wide && count > 1 ? 2 : 1));
            if (replicate && count == 1 && wide) registers.push_back(first + 1);
            bytes = count * elementSize / 8;
            exact = count == 1;
        }
        if (std::any_of(registers.begin(), registers.end(), [](unsigned reg) { return reg > 31; })) return false;

        const auto base = core(rn);
        if (exact && !single) {
            for (std::size_t i = 0; i < registers.size(); ++i) {
                const auto memory = i ? factory_.value(dereference(base + constant(8 * i, 32), 64))
                                      : factory_.value(dereference(base, 64));
                if (load) out[doubleword(registers[i]) ^= memory];
                else out[memory ^= doubleword(registers[i])];
            }
        } else if (exact && replicate) {
            const auto element = factory_.value(zero_extend(dereference(base, elementSize), 64));
            for (auto reg : registers) {
                out[doubleword(reg) ^= unary(core::ir::UnaryOperator::BITS_TO_FLOAT, replicated(element, elementSize))];
            }
        } else if (exact && (elementSize == 32 || !load)) {
            const MemoryLocationExpression element(vectorLane(ARM_REG_D0 + first, lane, elementSize));
            const auto memory = dereference(base, elementSize);
            if (load) out[element ^= memory];
            else out[memory ^= element];
        } else if (exact) {
            insert(out, first, lane, elementSize, factory_.value(zero_extend(dereference(base, elementSize), 64)));
        } else {
            assembly(out, load ? Assembly::Role::Computation : Assembly::Role::Opaque);
            if (load) for (auto reg : registers) out[doubleword(reg) ^= unknown(64)];
        }
        if (rm == 13) out[base ^= base + constant(bytes, 32)];
        else if (rm != 15) out[base ^= base + core(rm)];
        return true;
    }

    /** Copies the element in the low bits to all elements of 64 bits. */
    Value replicated(const Value &element, unsigned size) const {
        using namespace core::irgen::expressions;
        const std::uint64_t factor = size == 8 ? 0x0101010101010101 : size == 16 ? 0x0001000100010001 : 0x100000001;
        return factory_.value(element * constant(factor, 64));
    }

    /** Replaces one small element and keeps the others. */
    void insert(const ArmExpressionFactoryCallback &out, unsigned reg, unsigned lane, unsigned size,
                const Value &element) {
        using namespace core::irgen::expressions;
        using U = core::ir::UnaryOperator;
        const auto mask = ((std::uint64_t(1) << size) - 1) << (lane * size);
        const auto rest = unary(U::FLOAT_TO_BITS, factory_.value(doubleword(reg))) & constant(~mask, 64);
        const auto shifted = lane ? factory_.value(element << constant(lane * size, 64)) : element;
        out[doubleword(reg) ^= unary(U::BITS_TO_FLOAT, factory_.value(rest | shifted))];
    }

    /** AdvSIMDExpandImm for one doubleword. */
    static std::uint64_t expandImmediate(bool op, unsigned cmode, std::uint32_t imm) {
        std::uint64_t half;
        switch (cmode >> 1) {
            case 0: case 1: case 2: case 3:
                half = imm << ((cmode >> 1) * 8);
                break;
            case 4: case 5:
                half = imm << ((cmode & 2) * 4);
                return half * 0x0001000100010001;
            case 6:
                half = cmode & 1 ? (imm << 16) | 0xffff : (imm << 8) | 0xff;
                break;
            default:
                if (!(cmode & 1) && !op) return imm * std::uint64_t(0x0101010101010101);
                if (!(cmode & 1)) {
                    std::uint64_t result = 0;
                    for (unsigned i = 0; i < 8; ++i) {
                        if (imm & (1u << i)) result |= std::uint64_t(255) << (8 * i);
                    }
                    return result;
                }
                half = ((imm & 0x80) << 24) | (imm & 0x40 ? 0x3e000000 : 0x40000000) | ((imm & 0x3f) << 19);
                break;
        }
        return half | half << 32;
    }

    /**
     * Advanced SIMD operations that do not depend on the size of elements,
     * and those that move single elements. The compiler uses them to copy and
     * clear memory and to move values between the register files.
     */
    bool vector(const ArmExpressionFactoryCallback &out) {
        using namespace core::irgen::expressions;
        using U = core::ir::UnaryOperator;
        if (*instr_->mnemonic != 'v' || (instruction_->csMode() & CS_MODE_BIG_ENDIAN) || instruction_->size() != 4) {
            return false;
        }
        const auto word = vectorEncoding();
        const unsigned rd = ((word >> 18) & 16) | ((word >> 12) & 15);
        const unsigned rn = ((word >> 3) & 16) | ((word >> 16) & 15);
        const unsigned rm = ((word >> 1) & 16) | (word & 15);
        const bool quad = word & 0x40;
        const unsigned count = quad ? 2 : 1;
        const auto bits = [&](unsigned reg) { return unary(U::FLOAT_TO_BITS, factory_.value(doubleword(reg))); };
        const auto write = [&](unsigned reg, Value value) {
            out[doubleword(reg) ^= unary(U::BITS_TO_FLOAT, std::move(value))];
        };

        if ((word & 0xff100000) == 0xf4000000) return vectorTransfer(out, word);

        if ((word & 0x0f000f10) == 0x0e000b10 && (word >> 28) != 15) {
            const unsigned rt = (word >> 12) & 15;
            const unsigned reg = rn;
            if (rt == 15 || rt == 13) return false;
            if ((word & 0x00900f5f) == 0x00800b10) { // VDUP from a core register
                const unsigned size = word & 0x400000 ? 8 : word & 0x20 ? 16 : 32;
                if (size == 8 && (word & 0x20)) return false;
                const auto element = size == 32 ? factory_.value(zero_extend(core(rt), 64))
                                                : factory_.value(zero_extend(truncate(core(rt), size), 64));
                for (unsigned i = 0; i < (word & 0x200000 ? 2u : 1u); ++i) write(reg + i, replicated(element, size));
                return true;
            }
            if (word & 15) return false;
            const bool load = word & 0x100000;
            const unsigned op = ((word >> 19) & 12) | ((word >> 5) & 3);
            const unsigned size = op & 8 ? 8 : op & 1 ? 16 : 32;
            const unsigned lane = size == 8 ? op & 7 : size == 16 ? (op >> 1) & 3 : (op >> 2) & 1;
            if ((size == 32 && ((op & 2) || (word & 0x800000))) || (!load && (word & 0x800000))) return false;
            const MemoryLocationExpression element(vectorLane(ARM_REG_D0 + reg, lane, size));
            if (size == 32) {
                if (load) out[core(rt) ^= element];
                else out[element ^= core(rt)];
            } else if (load) {
                if (word & 0x800000) out[core(rt) ^= zero_extend(element, 32)];
                else out[core(rt) ^= sign_extend(element, 32)];
            } else {
                insert(out, reg, lane, size, factory_.value(zero_extend(truncate(core(rt), size), 64)));
            }
            return true;
        }

        if ((word >> 25) != 0x79 || (quad && (rd & 1))) return false;
        const bool u = word & 0x1000000;
        if ((word & 0x00b80090) == 0x00800010) { // One register and an immediate
            const bool op = word & 0x20;
            const unsigned cmode = (word >> 8) & 15;
            if (op && cmode == 15) return false;
            const auto imm = (u ? 128u : 0u) | ((word >> 12) & 0x70) | (word & 15);
            const auto value = expandImmediate(op, cmode, imm);
            const bool combine = cmode < 12 && (cmode & 1);
            for (unsigned i = 0; i < count; ++i) {
                if (combine) write(rd + i, op ? factory_.value(bits(rd + i) & constant(~value, 64))
                                              : factory_.value(bits(rd + i) | constant(value, 64)));
                else write(rd + i, factory_.value(constant(op && cmode != 14 ? ~value : value, 64)));
            }
            return true;
        }
        if ((word & 0x01b00f90) == 0x01b00c00) { // VDUP from an element
            const unsigned imm = (word >> 16) & 15;
            if (!(imm & 7)) return false;
            const unsigned size = imm & 1 ? 8 : imm & 2 ? 16 : 32;
            const auto lane = MemoryLocationExpression(vectorLane(ARM_REG_D0 + rm, imm / (size / 4), size));
            // The source can be one of the destinations.
            const MemoryLocationExpression saved(core::ir::MemoryLocation(
                core::ir::MemoryDomain::LAST_REGISTER, 0, 64));
            out[saved ^= zero_extend(lane, 64)];
            for (unsigned i = 0; i < count; ++i) write(rd + i, replicated(factory_.value(saved), size));
            return true;
        }
        if (quad && (rm & 1)) return false;
        const unsigned operation = (word >> 8) & 15;
        if (!(word & 0x800000)) { // Three registers of the same length
            if (quad && (rn & 1)) return false;
            const unsigned size = (word >> 20) & 3;
            const bool logical = operation == 1 && (word & 0x10);
            const bool arithmetic = operation == 8 && !(word & 0x10) && size == 3;
            if (!logical && !arithmetic) return false;
            for (unsigned i = 0; i < count; ++i) {
                const unsigned d = rd + i, n = rn + i, m = rm + i;
                if (arithmetic) {
                    write(d, u ? factory_.value(bits(n) - bits(m)) : factory_.value(bits(n) + bits(m)));
                } else if (!u && n == m && (size == 0 || size == 2)) {
                    out[doubleword(d) ^= doubleword(n)]; // VMOV
                } else if (!u) {
                    switch (size) {
                        case 0: write(d, factory_.value(bits(n) & bits(m))); break;
                        case 1: write(d, factory_.value(bits(n) & ~bits(m))); break;
                        case 2: write(d, factory_.value(bits(n) | bits(m))); break;
                        case 3: write(d, factory_.value(bits(n) | ~bits(m))); break;
                    }
                } else if (size == 0) {
                    write(d, n == m ? factory_.value(constant(0, 64)) : factory_.value(bits(n) ^ bits(m)));
                } else {
                    // VBSL, VBIT and VBIF select each bit with one of the registers.
                    const auto mask = bits(size == 1 ? d : m);
                    const auto set = bits(size == 3 ? d : n);
                    const auto clear = bits(size == 1 ? m : size == 2 ? d : n);
                    write(d, factory_.value((set & mask) | (clear & ~mask)));
                }
            }
            return true;
        }
        if ((word & 0x90) == 0x90 && (operation == 0 || (operation == 5 && !u))) { // Shift of doublewords
            const unsigned imm = (word >> 16) & 63;
            if (operation == 0 && !imm) return false;
            for (unsigned i = 0; i < count; ++i) {
                const auto value = bits(rm + i);
                if (operation == 5) write(rd + i, factory_.value(value << constant(imm, 64)));
                else if (u) write(rd + i, factory_.value(unsigned_(value) >> constant(64 - imm, 64)));
                else write(rd + i, factory_.value(signed_(value) >> constant(64 - imm, 64)));
            }
            return true;
        }
        return false;
    }

    /**
     * Keeps a floating-point or vector instruction as text. Its destination
     * must not keep the previous value, or the code after it silently uses a
     * stale result.
     */
    bool vectorAssembly(const ArmExpressionFactoryCallback &out) {
        using namespace core::irgen::expressions;
        if (*instr_->mnemonic != 'v' || !detail_->op_count) return false;
        const auto id = instr_->id;
        for (int i = 0; i < detail_->op_count; ++i) {
            if (detail_->operands[i].type == ARM_OP_MEM) return false;
        }
        assembly(out, core::ir::InlineAssembly::Role::Computation);
        if (id == ARM_INS_VCMP || id == ARM_INS_VCMPE || id == ARM_INS_VMSR) {
            out[regizter(ArmRegisters::fpscr()) ^= unknown(32)];
            return true;
        }
        const bool two = id == ARM_INS_VSWP || id == ARM_INS_VTRN || id == ARM_INS_VZIP || id == ARM_INS_VUZP;
        for (int i = 0; i < (two ? 2 : 1); ++i) {
            const auto *reg = getOperandRegister(i) == ARM_REG_INVALID ? nullptr : getRegister(getOperandRegister(i));
            if (!reg) continue;
            // Halves of a Q register are separate variables elsewhere.
            for (BitSize offset = 0; offset < reg->size(); offset += 64) {
                const auto part = std::min<BitSize>(reg->size(), 64);
                out[MemoryLocationExpression(reg->memoryLocation().shifted(offset).resized(part)) ^=
                    unknown(static_cast<SmallBitSize>(part))];
            }
        }
        return true;
    }

    bool scalarFloat(const ArmExpressionFactoryCallback &out) {
        using U = core::ir::UnaryOperator;
        using B = core::ir::BinaryOperator;
        const auto count = detail_->op_count;
        if (count < 2) return false;
        auto scalarWidth = [&](unsigned i) {
            const auto reg = getOperandRegister(i);
            if (reg >= ARM_REG_S0 && reg <= ARM_REG_S31) return 32;
            if (reg >= ARM_REG_D0 && reg <= ARM_REG_D31) return 64;
            return 0;
        };
        const auto coreReg = [&](unsigned i) {
            const auto reg = getOperandRegister(i);
            return reg >= ARM_REG_R0 && reg <= ARM_REG_R12;
        };
        using namespace core::irgen::expressions;
        const auto size = scalarWidth(0);
        const auto other = scalarWidth(1);
        const auto op = instr_->id;
        const auto data = detail_->vector_data;
        // VFP comparisons write FPSCR. Only a later VMRS transfers NZCV.
        auto flag = [](int bit) {
            return MemoryLocationExpression(core::ir::MemoryLocation(
                ArmRegisters::fpscr()->memoryLocation().domain(), bit, 1));
        };
        if (op == ARM_INS_VMRS && getOperandRegister(0) == ARM_REG_APSR_NZCV &&
            getOperandRegister(1) == ARM_REG_FPSCR) {
            out[n ^= flag(31), z ^= flag(30), c ^= flag(29), v ^= flag(28),
                less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
            return true;
        }
        if (op == ARM_INS_VMOV && count == 3 && !(instruction_->csMode() & CS_MODE_BIG_ENDIAN)) {
            // Base AAPCS32 doubles can travel in a single adjacent core pair.
            const auto first = size == 64 ? 1 : 0;
            if (scalarWidth(first ? 0 : 2) != 64) return false;
            if (!coreReg(first) || !coreReg(first + 1) ||
                getOperandRegister(first + 1) != getOperandRegister(first) + 1) {
                // Any two registers can contain the halves of 64 bits.
                const auto low = MemoryLocationExpression(vectorLane(getOperandRegister(first ? 0 : 2), 0, 32));
                const auto high = MemoryLocationExpression(vectorLane(getOperandRegister(first ? 0 : 2), 1, 32));
                if (first) out[low ^= operand(1), high ^= operand(2)];
                else out[operand(0) ^= low, operand(1) ^= high];
                return true;
            }
            out[operand(0, 64) ^= operand(first ? 1 : 2, 64)];
            return true;
        }
        if (op == ARM_INS_VMOV && count == 2) {
            // A base-PCS single may arrive in a core register. Preserve its
            // bits and let its consumers decide between integer and float.
            if ((size == 32 && coreReg(1)) || (other == 32 && coreReg(0))) {
                out[operand(0) ^= operand(1)];
                return true;
            }
            if (size && size == other && data == (size == 32 ? ARM_VECTORDATA_F32 : ARM_VECTORDATA_F64)) {
                out[operand(0, size) ^= unary(U::FLOAT_VALUE, operand(1, size))];
                return true;
            }
            if (size && detail_->operands[1].type == ARM_OP_FP) {
                const double value = detail_->operands[1].fp;
                std::uint64_t raw;
                if (size == 32) {
                    const float single = static_cast<float>(value);
                    std::uint32_t bits;
                    std::memcpy(&bits, &single, sizeof(bits));
                    raw = bits;
                } else {
                    std::memcpy(&raw, &value, sizeof(raw));
                }
                auto immediate = term(std::make_unique<core::ir::Constant>(SizedValue(size, raw)));
                out[operand(0, size) ^= unary(U::FLOAT_VALUE, std::move(immediate))];
                return true;
            }
        }
        if (!size) return false;
        if ((op == ARM_INS_VLDR || op == ARM_INS_VSTR) && count == 2 &&
            detail_->operands[1].type == ARM_OP_MEM && !detail_->writeback) {
            if (op == ARM_INS_VLDR) out[operand(0, size) ^= unary(U::FLOAT_VALUE, operand(1, size))];
            else out[operand(1, size) ^= unary(U::FLOAT_VALUE, operand(0, size))];
            return true;
        }
        if (op == ARM_INS_VCVT && count == 2 && other) {
            if (size == 32 && ((other == 32 && (data == ARM_VECTORDATA_S32F32 || data == ARM_VECTORDATA_U32F32)) ||
                               (other == 64 && (data == ARM_VECTORDATA_S32F64 || data == ARM_VECTORDATA_U32F64)))) {
                const bool uns = data == ARM_VECTORDATA_U32F32 || data == ARM_VECTORDATA_U32F64;
                truncateAndSaturate(factory_, program_, instruction_, out, operand(1, other), 32, uns,
                    [&](const ArmExpressionFactoryCallback &block, TermExpression result) {
                        block[operand(0) ^= std::move(result)];
                    });
                return true;
            }
            if ((size == 32 && other == 64 && data == ARM_VECTORDATA_F32F64) ||
                (size == 64 && other == 32 && data == ARM_VECTORDATA_F64F32)) {
                out[operand(0, size) ^= unary(U::FLOAT_CONVERT, operand(1, other), size)];
                return true;
            }
            if (other == 32 && (data == ARM_VECTORDATA_F32S32 || data == ARM_VECTORDATA_F32U32 ||
                                data == ARM_VECTORDATA_F64S32 || data == ARM_VECTORDATA_F64U32)) {
                const bool uns = data == ARM_VECTORDATA_F32U32 || data == ARM_VECTORDATA_F64U32;
                out[operand(0, size) ^= unary(uns ? U::FLOAT_FROM_UNSIGNED : U::FLOAT_FROM_SIGNED, operand(1), size)];
                return true;
            }
        }
        // NEON uses D and Q registers for packed single-precision arithmetic.
        // Require the element and register widths to match for scalar VFP.
        if (data != (size == 32 ? ARM_VECTORDATA_F32 : ARM_VECTORDATA_F64)) return false;
        if (op == ARM_INS_VCMP || op == ARM_INS_VCMPE) {
            if (other != size && !(detail_->operands[1].type == ARM_OP_IMM && !detail_->operands[1].imm)) return false;
            auto a = operand(0, size);
            auto b = operand(1, size);
            auto lt = binary(B::FLOAT_LESS, a, b, 1);
            out[flag(31) ^= lt, flag(30) ^= binary(B::FLOAT_EQUAL, a, b, 1),
                flag(29) ^= ~lt, flag(28) ^= binary(B::FLOAT_UNORDERED, a, b, 1)];
            return true;
        }
        if (other != size) return false;
        if (op == ARM_INS_VNEG || op == ARM_INS_VABS || op == ARM_INS_VSQRT) {
            auto kind = op == ARM_INS_VNEG ? U::FLOAT_NEGATE : op == ARM_INS_VABS ? U::FLOAT_ABS : U::FLOAT_SQRT;
            out[operand(0, size) ^= unary(kind, operand(1, size))];
            return true;
        }
        if (count != 3 || scalarWidth(2) != size) return false;
        auto a = operand(1, size);
        auto b = operand(2, size);
        switch (op) {
            case ARM_INS_VADD: out[operand(0, size) ^= binary(B::FLOAT_ADD, a, b)]; break;
            case ARM_INS_VSUB: out[operand(0, size) ^= binary(B::FLOAT_SUB, a, b)]; break;
            case ARM_INS_VMUL: out[operand(0, size) ^= binary(B::FLOAT_MUL, a, b)]; break;
            case ARM_INS_VDIV: out[operand(0, size) ^= binary(B::FLOAT_DIV, a, b)]; break;
            case ARM_INS_VMLA: case ARM_INS_VMLS:
                out[operand(0, size) ^= binary(op == ARM_INS_VMLA ? B::FLOAT_ADD : B::FLOAT_SUB,
                    operand(0, size), binary(B::FLOAT_MUL, a, b))];
                break;
            case ARM_INS_VNMLS: case ARM_INS_VNMLA:
                out[operand(0, size) ^= binary(op == ARM_INS_VNMLS ? B::FLOAT_ADD : B::FLOAT_SUB,
                    unary(U::FLOAT_NEGATE, operand(0, size)), binary(B::FLOAT_MUL, a, b))];
                break;
            case ARM_INS_VFMA: case ARM_INS_VFMS:
                if (op == ARM_INS_VFMS) a = unary(U::FLOAT_NEGATE, std::move(a));
                out[operand(0, size) ^= binary(B::FLOAT_FMA, binary(B::FLOAT_MUL, a, b), operand(0, size))];
                break;
            default: return false;
        }
        return true;
    }

    void createBody(core::ir::BasicBlock *bodyBasicBlock) {
        using namespace core::irgen::expressions;

        ArmExpressionFactoryCallback _(factory_, bodyBasicBlock, instruction_);

        /*
         * When executing an ARM instruction, PC reads as the address of the current instruction plus 8.
         * When executing a Thumb instruction, PC reads as the address of the current instruction plus 4.
         * Writing an address to PC causes a branch to that address.
         */
        _[
            pc ^= constant(instruction_->addr() + ((instruction_->csMode() & CS_MODE_THUMB) ? 4 : 8))
        ];

        switch (instr_->id) {
        case ARM_INS_ADR:
            // T1 carries a byte displacement from Align(PC, 4).
            _[operand(0) ^= (pc & constant(0xfffffffcu, 32)) + operand(1)];
            break;
        case ARM_INS_ADC:
        case ARM_INS_SBC:
        case ARM_INS_RSC: {
            // T1 updates its first operand in place. PC writes can instead
            // return from an exception.
            const auto count = detail_->op_count;
            if ((count != 2 && count != 3) || getOperandRegister(0) == ARM_REG_PC) {
                _(std::make_unique<core::ir::InlineAssembly>());
                break;
            }
            auto left = operand(count - 2);
            auto right = operand(count - 1);
            if (instr_->id == ARM_INS_RSC) std::swap(left, right);
            const bool add = instr_->id == ARM_INS_ADC;
            // Read the incoming carry before overwriting either an operand
            // or CPSR. For subtraction, C clear means a borrow of one.
            const MemoryLocationExpression result(core::ir::MemoryLocation(
                core::ir::MemoryDomain::LAST_REGISTER, 0, 32));
            if (add) _[result ^= left + zero_extend(c, 32) + right];
            else _[result ^= left - zero_extend(~c, 32) - right];
            // Bundled Capstone can report an A32 carry read as a flag
            // write even with S clear. Read the actual S bit in A32 and
            // wide Thumb. Compact Thumb sets flags only outside IT.
            const bool thumb = instruction_->csMode() & CS_MODE_THUMB;
            const bool big = instruction_->csMode() & CS_MODE_BIG_ENDIAN;
            const bool setFlags = thumb && instruction_->size() == 2 ? detail_->cc == ARM_CC_AL :
                (instruction_->bytes()[thumb ? (big ? 1 : 0) : (big ? 1 : 2)] & 0x10) != 0;
            if (setFlags) {
                if (add) {
                    _[v ^= signed_((left ^ result) & (right ^ result)) < constant(0),
                      c ^= (unsigned_(result) < left) | (c & (result == left))];
                } else {
                    _[v ^= signed_((left ^ right) & (left ^ result)) < constant(0),
                      c ^= (unsigned_(right) < left) | (c & (left == right))];
                }
                _[n ^= signed_(result) < constant(0), z ^= result == constant(0),
                  less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
            }
            _[operand(0) ^= result];
            break;
        }
        case ARM_INS_ADD:
        case ARM_INS_ADDW:
        case ARM_INS_SUB:
        case ARM_INS_SUBW:
        case ARM_INS_RSB:
        case ARM_INS_CMP:
        case ARM_INS_CMN: {
            const bool compare = instr_->id == ARM_INS_CMP || instr_->id == ARM_INS_CMN;
            bool add = instr_->id == ARM_INS_ADD || instr_->id == ARM_INS_ADDW || instr_->id == ARM_INS_CMN;
            auto left = operand(detail_->op_count == 2 ? 0 : 1);
            auto right = operand(detail_->op_count == 2 ? 1 : 2);
            if (instr_->id == ARM_INS_CMN && detail_->operands[1].type == ARM_OP_IMM) {
                // CMN x, #n and CMP x, #-n set the same flags, except when n
                // equals its negation.
                const auto value = static_cast<std::uint32_t>(detail_->operands[1].imm);
                if (value != 0 && value != 0x80000000u) {
                    add = false;
                    right = factory_.value(constant(-value, 32));
                }
            }
            // The decoder spells the wide T2/T3 ADR forms ADDW/SUBW.
            // A Thumb instruction may start two bytes into a word.
            if ((instr_->id == ARM_INS_ADDW || instr_->id == ARM_INS_SUBW) &&
                detail_->op_count == 3 && getOperandRegister(1) == ARM_REG_PC) {
                if (add) _[operand(0) ^= (pc & constant(0xfffffffcu, 32)) + right];
                else _[operand(0) ^= (pc & constant(0xfffffffcu, 32)) - right];
                break;
            }
            // An RRX operand reads C, which the comparison below overwrites.
            if (detail_->operands[detail_->op_count - 1].shift.type == ARM_SFT_RRX && detail_->update_flags) {
                const MemoryLocationExpression saved(core::ir::MemoryLocation(
                    core::ir::MemoryDomain::LAST_REGISTER, 0, 32));
                _[saved ^= right];
                right = factory_.value(saved);
            }
            if (instr_->id == ARM_INS_RSB) std::swap(left, right);
            // Snapshot flag expressions before modifying a source register.
            // Subtraction sets C on no borrow (unsigned higher or same).
            if (compare || detail_->update_flags) {
                if (add) {
                    const auto sum = left + right;
                    _[n ^= signed_(sum) < constant(0),
                      z ^= sum == constant(0),
                      c ^= unsigned_(sum) < left,
                      v ^= signed_((left ^ sum) & (right ^ sum)) < constant(0),
                      less ^= n ^ v,
                      less_or_equal ^= less | z,
                      below_or_equal ^= ~c | z];
                } else {
                    _[n ^= signed_(left - right) < constant(0),
                      z ^= left == right,
                      c ^= ~(unsigned_(left) < right),
                      less ^= signed_(left) < right,
                      v ^= less ^ n,
                      less_or_equal ^= signed_(left) <= right,
                      below_or_equal ^= unsigned_(left) <= right];
                }
            }
            if (!compare) {
                if (add) _[operand(0) ^= left + right];
                else _[operand(0) ^= left - right];
                handleWriteToPC(bodyBasicBlock);
            }
            break;
        }
        case ARM_INS_B:
        case ARM_INS_BX:
            _[jump(operand(0))];
            break;
        case ARM_INS_BL:
        case ARM_INS_BLX:
            _[call(operand(0))];
            break;
        case ARM_INS_CBZ:
        case ARM_INS_CBNZ: {
            auto next = program_->createBasicBlock(instruction_->endAddr());
            auto zero = operand(0) == constant(0);
            if (instr_->id == ARM_INS_CBZ) _[jump(zero, operand(1), next)];
            else _[jump(~zero, operand(1), next)];
            break;
        }
        case ARM_INS_AND:
        case ARM_INS_EOR:
        case ARM_INS_BIC:
        case ARM_INS_ORR:
        case ARM_INS_ORN: {
            const std::size_t last = detail_->op_count == 2 ? 1 : 2;
            const auto left = operand(last - 1);
            const auto right = operand(last);
            const auto carry = shifterCarry(last);
            switch (instr_->id) {
                case ARM_INS_AND: writeLogical(bodyBasicBlock, factory_.value(left & right), carry); break;
                case ARM_INS_EOR: writeLogical(bodyBasicBlock, factory_.value(left ^ right), carry); break;
                case ARM_INS_BIC: writeLogical(bodyBasicBlock, factory_.value(left & ~right), carry); break;
                case ARM_INS_ORR: writeLogical(bodyBasicBlock, factory_.value(left | right), carry); break;
                default: writeLogical(bodyBasicBlock, factory_.value(left | ~right), carry); break;
            }
            break;
        }
        case ARM_INS_LDM: case ARM_INS_LDMIB: case ARM_INS_LDMDA: case ARM_INS_LDMDB:
        case ARM_INS_STM: case ARM_INS_STMIB: case ARM_INS_STMDA: case ARM_INS_STMDB:
        case ARM_INS_VLDMIA: case ARM_INS_VLDMDB: case ARM_INS_VSTMIA: case ARM_INS_VSTMDB:
        case ARM_INS_VPUSH: case ARM_INS_VPOP:
            transferMultiple(bodyBasicBlock);
            break;
        case ARM_INS_LDREX: case ARM_INS_LDREXB: case ARM_INS_LDREXH: case ARM_INS_LDREXD:
        case ARM_INS_STREX: case ARM_INS_STREXB: case ARM_INS_STREXH: case ARM_INS_STREXD:
            exclusive(_);
            break;
        case ARM_INS_DMB: case ARM_INS_DSB: case ARM_INS_ISB: case ARM_INS_CLREX:
        case ARM_INS_PLD: case ARM_INS_PLDW: case ARM_INS_PLI:
        case ARM_INS_YIELD: case ARM_INS_SEV: case ARM_INS_SEVL: case ARM_INS_WFE: case ARM_INS_WFI:
            assembly(_, core::ir::InlineAssembly::Role::Barrier);
            break;
        case ARM_INS_UDF:
        case ARM_INS_TRAP:
            // Permanently undefined. Clang ends __builtin_trap paths here.
            // Falling through would continue into an unrelated function.
            assembly(_);
            _[halt()];
            break;
        case ARM_INS_TBB:
        case ARM_INS_TBH: {
            // Halfword offsets from the PC, which is not aligned here.
            const auto &mem = detail_->operands[0].mem;
            const bool wide = instr_->id == ARM_INS_TBH;
            const auto index = term(createRegisterAccess(mem.index));
            const auto entry = wide ? factory_.value(index << constant(1, 32)) : index;
            const auto offset = zero_extend(dereference(term(createRegisterAccess(mem.base)) + entry, wide ? 16 : 8), 32);
            _[jump(pc + (offset << constant(1, 32)))];
            break;
        }
        case ARM_INS_LDR: case ARM_INS_LDRH: case ARM_INS_LDRSH:
        case ARM_INS_LDRB: case ARM_INS_LDRSB:
        case ARM_INS_STR: case ARM_INS_STRH: case ARM_INS_STRB:
        case ARM_INS_STRD: case ARM_INS_LDRD:
            transfer(bodyBasicBlock);
            break;
        case ARM_INS_MRC: {
            // MRC p15, 0, Rt, c13, c0, 3 reads TPIDRURO. Do not treat
            // other coprocessor accesses or a flag write to PC as TLS.
            const auto &ops = detail_->operands;
            if (detail_->op_count == 6 && ops[0].type == ARM_OP_PIMM && ops[0].imm == 15 &&
                ops[1].type == ARM_OP_IMM && ops[1].imm == 0 &&
                getOperandRegister(2) >= unsigned(ARM_REG_R0) && getOperandRegister(2) <= unsigned(ARM_REG_R12) &&
                ops[3].type == ARM_OP_CIMM && ops[3].imm == 13 && ops[4].type == ARM_OP_CIMM &&
                ops[4].imm == 0 && ops[5].type == ARM_OP_IMM && ops[5].imm == 3) {
                _[operand(2) ^= intrinsic(core::ir::Intrinsic::ARM_THREAD_ID)];
            } else {
                _(std::make_unique<core::ir::InlineAssembly>());
            }
            break;
        }
        case ARM_INS_NOP:
            break;
        case ARM_INS_CLZ:
            _[operand(0) ^= count_leading_zeros(operand(1))];
            break;
        case ARM_INS_RBIT:
            _[operand(0) ^= unary(core::ir::UnaryOperator::BIT_REVERSE, operand(1))];
            break;
        case ARM_INS_REV:
            _[operand(0) ^= unary(core::ir::UnaryOperator::BYTE_SWAP, operand(1))];
            break;
        case ARM_INS_REVSH:
            _[operand(0) ^= sign_extend(unary(core::ir::UnaryOperator::BYTE_SWAP, operand(1, 16)), 32)];
            break;
        case ARM_INS_REV16: {
            const auto mask = constant(0x00ff00ff, 32);
            _[operand(0) ^= ((operand(1) & mask) << constant(8, 32)) |
                            ((unsigned_(operand(1)) >> constant(8, 32)) & mask)];
            break;
        }
        case ARM_INS_BFI:
        case ARM_INS_BFC: {
            const unsigned pos = instr_->id == ARM_INS_BFI ? 2 : 1;
            if (detail_->op_count != pos + 2 || detail_->operands[pos].type != ARM_OP_IMM ||
                detail_->operands[pos + 1].type != ARM_OP_IMM) {
                _(std::make_unique<core::ir::InlineAssembly>());
                break;
            }
            const unsigned lsb = detail_->operands[pos].imm;
            const unsigned bits = detail_->operands[pos + 1].imm;
            if (!bits || lsb >= 32 || bits > 32 - lsb) {
                _(std::make_unique<core::ir::InlineAssembly>());
                break;
            }
            const std::uint32_t mask = (0xffffffffu >> (32 - bits)) << lsb;
            auto cleared = operand(0) & constant(~mask, 32);
            if (instr_->id == ARM_INS_BFC) _[operand(0) ^= cleared];
            else _[operand(0) ^= cleared | ((operand(1) << constant(lsb, 32)) & constant(mask, 32))];
            break;
        }
        case ARM_INS_LSL:
        case ARM_INS_LSR:
        case ARM_INS_ASR:
        case ARM_INS_ROR:
            createShift(bodyBasicBlock, instr_->id);
            break;
        case ARM_INS_UBFX:
        case ARM_INS_SBFX: {
            const unsigned lsb = detail_->operands[2].imm;
            const unsigned bits = detail_->operands[3].imm;
            if (!bits || lsb >= 32 || bits > 32 - lsb) {
                _(std::make_unique<core::ir::InlineAssembly>());
            } else if (instr_->id == ARM_INS_UBFX) {
                _[operand(0) ^= (unsigned_(operand(1)) >> constant(lsb)) & constant(0xffffffffu >> (32 - bits))];
            } else {
                _[operand(0) ^= signed_(operand(1) << constant(32 - bits - lsb)) >> constant(32 - bits)];
            }
            break;
        }
        case ARM_INS_SXTB: case ARM_INS_SXTH:
        case ARM_INS_UXTB: case ARM_INS_UXTH:
        case ARM_INS_SXTAB: case ARM_INS_SXTAH:
        case ARM_INS_UXTAB: case ARM_INS_UXTAH: {
            const auto op = instr_->id;
            const bool add = op == ARM_INS_SXTAB || op == ARM_INS_SXTAH ||
                             op == ARM_INS_UXTAB || op == ARM_INS_UXTAH;
            const bool uns = op == ARM_INS_UXTB || op == ARM_INS_UXTH ||
                             op == ARM_INS_UXTAB || op == ARM_INS_UXTAH;
            const bool byte = op == ARM_INS_SXTB || op == ARM_INS_UXTB ||
                              op == ARM_INS_SXTAB || op == ARM_INS_UXTAB;
            // Rm rotates at full width before narrowing. Rn is a separate
            // 32-bit accumulator, even when it aliases Rd or Rm.
            auto field = truncate(operand(add ? 2 : 1), byte ? 8 : 16);
            if (add) {
                if (uns) _[operand(0) ^= operand(1) + zero_extend(field, 32)];
                else _[operand(0) ^= operand(1) + sign_extend(field, 32)];
            } else {
                if (uns) _[operand(0) ^= zero_extend(field, 32)];
                else _[operand(0) ^= sign_extend(field, 32)];
            }
            break;
        }
        case ARM_INS_MOV: {
            // This Capstone version reports A32 register-controlled shifts
            // as three-operand MOV aliases. Bits 6:5 select the operation.
            if (!(instruction_->csMode() & CS_MODE_THUMB) && detail_->op_count == 3 &&
                detail_->operands[2].type == ARM_OP_REG) {
                static const unsigned kinds[] = {ARM_INS_LSL, ARM_INS_LSR, ARM_INS_ASR, ARM_INS_ROR};
                const unsigned low = instruction_->bytes()[(instruction_->csMode() & CS_MODE_BIG_ENDIAN) ? 3 : 0];
                createShift(bodyBasicBlock, kinds[(low >> 5) & 3]);
                break;
            }
            // A32 RRX is MOV with a zero rotation. The decoder drops the
            // shift from the operand and only changes the mnemonic.
            if (!thumb() && detail_->op_count == 2 && (encoding() & 0x0fef0ff0) == 0x01a00060) {
                writeLogical(bodyBasicBlock, rotateThroughCarry(operand(1)), bit(operand(1), 0, factory_));
                break;
            }
            writeLogical(bodyBasicBlock, operand(1), shifterCarry(1));
            break;
        }
        case ARM_INS_RRX:
            writeLogical(bodyBasicBlock, rotateThroughCarry(operand(1)), bit(operand(1), 0, factory_));
            break;
        case ARM_INS_MOVT:
            _[operand(0) ^= (operand(0) & constant(0xffff)) | (operand(1) << constant(16))];
            break;
        case ARM_INS_MOVW:
            _[operand(0) ^= operand(1)];
            break;
        case ARM_INS_SDIV:
        case ARM_INS_UDIV:
            divide(_, instr_->id == ARM_INS_SDIV);
            break;
        case ARM_INS_UMULL:
        case ARM_INS_SMULL: {
            // Both result halves must use the original inputs, even when
            // RdLo or RdHi is also a source register.
            const auto product = MemoryLocationExpression(
                core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 64, 64));
            if (instr_->id == ARM_INS_UMULL) {
                _[product ^= zero_extend(operand(2), 64) * zero_extend(operand(3), 64)];
            } else {
                _[product ^= sign_extend(operand(2), 64) * sign_extend(operand(3), 64)];
            }
            _[operand(0) ^= truncate(product, 32),
              operand(1) ^= truncate(unsigned_(product) >> constant(32, 64), 32)];
            if (detail_->update_flags) {
                _[n ^= signed_(product) < constant(0), z ^= product == constant(0),
                  less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
            }
            break;
        }
        case ARM_INS_MUL: {
            _[operand(0) ^= operand(detail_->op_count == 2 ? 0 : 1) * operand(detail_->op_count == 2 ? 1 : 2)];
            if (detail_->update_flags) {
                logicalFlags(_, operand(0)); // C and V are unchanged since ARMv5.
            }
            break;
        }
        case ARM_INS_MLA: {
            _[operand(0) ^= operand(1) * operand(2) + operand(3)];
            if (detail_->update_flags) {
                logicalFlags(_, operand(0)); // C and V are unchanged since ARMv5.
            }
            break;
        }
        case ARM_INS_MLS: {
            _[operand(0) ^= operand(3) - operand(1) * operand(2)];
            if (detail_->update_flags) {
                logicalFlags(_, operand(0)); // C and V are unchanged since ARMv5.
            }
            break;
        }
        case ARM_INS_MVN:
            writeLogical(bodyBasicBlock, factory_.value(~operand(1)), shifterCarry(1));
            break;
        case ARM_INS_POP: {
            for (int i = 0; i < detail_->op_count; ++i) {
                if (getOperandRegister(i) != ARM_REG_SP) {
                    _[operand(i) ^= *(sp + constant(4 * i))];
                }
            }
            _[sp ^= sp + constant(4 * detail_->op_count)];
            for (int i = 0; i < detail_->op_count; ++i) {
                handleWriteToPC(bodyBasicBlock, i);
            }
            break;
        }
        case ARM_INS_PUSH: {
            for (int i = 0; i < detail_->op_count; ++i) {
                _[*(sp - constant(4 * (detail_->op_count - i))) ^= operand(i)];
            }
            _[sp ^= sp - constant(4 * detail_->op_count)];
            break;
        }
        case ARM_INS_TST:
            testLogical(bodyBasicBlock, factory_.value(operand(0) & operand(1)), shifterCarry(1));
            break;
        case ARM_INS_TEQ:
            testLogical(bodyBasicBlock, factory_.value(operand(0) ^ operand(1)), shifterCarry(1));
            break;
        case ARM_INS_UXTB16:
            _[operand(0) ^= operand(1) & constant(0x00ff00ff, 32)];
            break;
        case ARM_INS_PKHBT:
            _[operand(0) ^= (operand(1) & constant(0xffff, 32)) | (operand(2) & constant(0xffff0000u, 32))];
            break;
        case ARM_INS_PKHTB:
            _[operand(0) ^= (operand(1) & constant(0xffff0000u, 32)) | (operand(2) & constant(0xffff, 32))];
            break;
        case ARM_INS_SSAT:
        case ARM_INS_USAT: {
            const auto width = detail_->operands[1].imm;
            const bool isSigned = instr_->id == ARM_INS_SSAT;
            if (detail_->op_count != 3 || width < (isSigned ? 1 : 0) || width > (isSigned ? 32 : 31)) {
                assembly(_);
                break;
            }
            const std::int64_t limit = std::int64_t(1) << (isSigned ? width - 1 : width);
            saturate(_, operand(2), isSigned ? -limit : 0, limit - 1);
            break;
        }
        case ARM_INS_QADD:
        case ARM_INS_QSUB: {
            const auto left = sign_extend(operand(1), 64);
            const auto right = sign_extend(operand(2), 64);
            const auto limit = std::int64_t(1) << 31;
            saturate(_, instr_->id == ARM_INS_QADD ? factory_.value(left + right) : factory_.value(left - right),
                     -limit, limit - 1);
            break;
        }
        default:
            if (!multiply(_) && !vector(_) && !scalarFloat(_) && !vectorAssembly(_)) assembly(_);
            break;
        } /* switch */
    }

    void transfer(core::ir::BasicBlock *body) {
        using namespace core::irgen::expressions;
        ArmExpressionFactoryCallback out(factory_, body, instruction_);
        const auto id = instr_->id;
        const bool pair = id == ARM_INS_LDRD || id == ARM_INS_STRD;
        const int index = pair ? 2 : 1;
        const auto &ops = detail_->operands;
        const bool post = detail_->op_count == index + 2;
        const bool update = post || detail_->writeback;
        if ((!post && detail_->op_count != index + 1) || ops[index].type != ARM_OP_MEM ||
            (post && ops[index + 1].type != ARM_OP_IMM && ops[index + 1].type != ARM_OP_REG) ||
            (update && ops[index].mem.base == ARM_REG_PC) ||
            (id == ARM_INS_LDRD && getOperandRegister(0) == getOperandRegister(1))) {
            out(std::make_unique<core::ir::InlineAssembly>());
            return;
        }
        for (int i = 0; i < index; ++i) {
            const auto reg = getOperandRegister(i);
            if (reg == ARM_REG_INVALID || (pair && reg == ARM_REG_PC) ||
                (update && reg == ops[index].mem.base)) {
                out(std::make_unique<core::ir::InlineAssembly>());
                return;
            }
        }

        auto address = term(createDereferenceAddress(ops[index]));
        if (pair || update) {
            // A load can overwrite the offset or (without writeback) the
            // base itself. Snapshot the effective address and compute any
            // writeback from the original registers before either transfer.
            const core::ir::MemoryLocation temp(core::ir::MemoryDomain::LAST_REGISTER, 0, 32);
            out[MemoryLocationExpression(temp) ^= address];
            address = term(std::make_unique<core::ir::MemoryLocationAccess>(temp));
            if (update) {
                auto base = regizter(getRegister(ops[index].mem.base));
                if (!post) out[base ^= address];
                else if (ops[index + 1].subtracted) out[base ^= address - operand(index + 1)];
                else out[base ^= address + operand(index + 1)];
            }
        }

        // T32 explicitly encodes both registers. In either byte order the
        // first register belongs at the lower address.
        switch (id) {
            case ARM_INS_STRD:
                out[*address ^= operand(0), *(address + constant(4)) ^= operand(1)];
                return;
            case ARM_INS_LDRD:
                out[operand(0) ^= *address, operand(1) ^= *(address + constant(4))];
                return;
            case ARM_INS_STR: out[*address ^= operand(0)]; return;
            case ARM_INS_STRB: out[dereference(address, 8) ^= truncate(operand(0))]; return;
            case ARM_INS_STRH: out[dereference(address, 16) ^= truncate(operand(0))]; return;
            case ARM_INS_LDR: out[operand(0) ^= *address]; break;
            case ARM_INS_LDRB: out[operand(0) ^= zero_extend(dereference(address, 8))]; break;
            case ARM_INS_LDRH: out[operand(0) ^= zero_extend(dereference(address, 16))]; break;
            case ARM_INS_LDRSB: out[operand(0) ^= sign_extend(dereference(address, 8))]; break;
            case ARM_INS_LDRSH: out[operand(0) ^= sign_extend(dereference(address, 16))]; break;
            default: unreachable();
        }
        handleWriteToPC(body);
    }

    bool handleWriteToPC(core::ir::BasicBlock *bodyBasicBlock, int modifiedOperandIndex = 0) {
        if (getOperandRegister(modifiedOperandIndex) == ARM_REG_PC) {
            using namespace core::irgen::expressions;
            ArmExpressionFactoryCallback _(factory_, bodyBasicBlock, instruction_);

            /*
             * Generate a call instead of a jump for the following code:
             *
             * mov lr, pc
             * ldr pc, [r3]
             *
             * https://github.com/yegord/snowman/issues/22
             */
            if (isReturnAddressSaved(bodyBasicBlock)) {
                _[call(pc)];
            } else {
                _[jump(pc)];
            }
            return true;
        }
        return false;
    }

    /*
     * \param bodyBasicBlock Valid pointer to a basic block.
     *
     * \return True iff the last instruction added before the current one
     *         to the basic block is an assignment lr = pc.
     */
    bool isReturnAddressSaved(const core::ir::BasicBlock *bodyBasicBlock) const {
        assert(bodyBasicBlock != nullptr);

        auto begin = bodyBasicBlock->statements().crbegin();
        auto end = bodyBasicBlock->statements().crend();

        while (begin != end && (*begin)->instruction() == instruction_) {
            ++begin;
        }

        if (begin == end) {
            return false;
        }

        auto assignment = (*begin)->asAssignment();
        if (!assignment) {
            return false;
        }

        auto leftAccess = assignment->left()->asMemoryLocationAccess();
        if (!leftAccess) {
            return false;
        }

        if (leftAccess->memoryLocation() != ArmRegisters::lr()->memoryLocation()) {
            return false;
        }

        auto rightAccess = assignment->right()->asMemoryLocationAccess();
        if (!rightAccess) {
            return false;
        }

        if (rightAccess->memoryLocation() != ArmRegisters::pc()->memoryLocation()) {
            return false;
        }

        return true;
    }

    unsigned int getOperandRegister(std::size_t index) const {
        if (index >= detail_->op_count) {
            throw core::irgen::InvalidInstructionException(tr("There is no operand %1.").arg(index));
        }

        const auto &operand = detail_->operands[index];

        if (operand.type == ARM_OP_REG) {
            return operand.reg;
        } else {
            return ARM_REG_INVALID;
        }
    }

    core::irgen::expressions::TermExpression operand(std::size_t index, SmallBitSize sizeHint = 32) const {
        if (index >= detail_->op_count || index >= boost::size(detail_->operands)) {
            throw core::irgen::InvalidInstructionException(tr("There is no operand %1.").arg(index));
        }

        const auto &operand = detail_->operands[index];

        return core::irgen::expressions::TermExpression(createTermForOperand(operand, sizeHint));
    }

    std::unique_ptr<core::ir::Term> createTermForOperand(const cs_arm_op &operand, SmallBitSize sizeHint) const {
        switch (operand.type) {
            case ARM_OP_REG:
                return applyShift(operand, std::make_unique<core::ir::MemoryLocationAccess>(
                                               getRegister(operand.reg)->memoryLocation().resized(sizeHint)));
            case ARM_OP_CIMM:
                throw core::irgen::InvalidInstructionException(tr("Don't know how to deal with CIMM operands."));
            case ARM_OP_PIMM:
                throw core::irgen::InvalidInstructionException(tr("Don't know how to deal with PIMM operands."));
            case ARM_OP_IMM:
                return applyShift(operand, std::make_unique<core::ir::Constant>(SizedValue(sizeHint, operand.imm)));
            case ARM_OP_FP:
                throw core::irgen::InvalidInstructionException(tr("Don't know how to deal with FP operands."));
            case ARM_OP_MEM:
                return std::make_unique<core::ir::Dereference>(createDereferenceAddress(operand), core::ir::MemoryDomain::MEMORY, sizeHint);
            default:
                throw core::irgen::InvalidInstructionException(tr("Unsupported ARM operand type."));
        }
    }

    std::unique_ptr<core::ir::Term> createDereferenceAddress(const cs_arm_op &operand) const {
        if (operand.type != ARM_OP_MEM) {
            throw core::irgen::InvalidInstructionException(tr("Expected the operand to be a memory operand"));
        }

        const auto &mem = operand.mem;

        auto result = createRegisterAccess(mem.base);
        if (mem.base == ARM_REG_PC) {
            // Literal loads align the visible PC down to a word boundary.
            result = std::make_unique<core::ir::BinaryOperator>(core::ir::BinaryOperator::AND,
                std::move(result), std::make_unique<core::ir::Constant>(SizedValue(32, 0xfffffffcu)), 32);
        }

        if (mem.index != ARM_REG_INVALID) {
            if (mem.scale != 1 && mem.scale != -1) {
                throw core::irgen::InvalidInstructionException(tr("Unsupported ARM index scale."));
            }

            result = std::make_unique<core::ir::BinaryOperator>(
                // Capstone reports subtraction through subtracted for AM2
                // and also negates scale for AM3. Apply the sign only once.
                mem.scale == 1 && !operand.subtracted ? core::ir::BinaryOperator::ADD : core::ir::BinaryOperator::SUB,
                std::move(result),
                applyShift(operand, createRegisterAccess(mem.index)),
                32
            );
        }

        if (mem.disp != 0) {
            result = std::make_unique<core::ir::BinaryOperator>(
                core::ir::BinaryOperator::ADD,
                std::move(result),
                std::make_unique<core::ir::Constant>(SizedValue(32, mem.disp)),
                32
            );
        }

        return result;
    }

    std::unique_ptr<core::ir::Term> applyShift(const cs_arm_op &operand, std::unique_ptr<core::ir::Term> result) const {
        using namespace core::irgen::expressions;
        if (operand.shift.type == ARM_SFT_INVALID) return result;
        if (result->size() != 32) {
            throw core::irgen::InvalidInstructionException(tr("Only 32-bit ARM operands can be shifted."));
        }
        const auto value = term(std::move(result));
        const unsigned amount = operand.shift.value;
        auto shifted = [&]() -> Value {
            switch (operand.shift.type) {
                // ASR and LSR encode a distance of 32 as zero. Capstone
                // reports 32, which is too large for a C++ shift.
                case ARM_SFT_ASR:
                    return factory_.value(signed_(value) >> constant(amount < 32 ? amount : 31, 32));
                case ARM_SFT_LSR:
                    if (amount >= 32) return factory_.value(constant(0, 32));
                    return factory_.value(unsigned_(value) >> constant(amount, 32));
                case ARM_SFT_LSL:
                    return factory_.value(value << constant(amount, 32));
                case ARM_SFT_ROR:
                    if (amount % 32 == 0) return value;
                    return factory_.value((unsigned_(value) >> constant(amount % 32, 32)) |
                                          (value << constant(32 - amount % 32, 32)));
                case ARM_SFT_RRX: case ARM_SFT_RRX_REG:
                    return rotateThroughCarry(value);
                default:
                    return shiftByRegister(shiftKind(operand.shift.type), value, term(createRegisterAccess(amount)));
            }
        }();
        return std::move(shifted.term());
    }

    static std::unique_ptr<core::ir::Term> createRegisterAccess(unsigned int reg) {
        return ArmInstructionAnalyzer::createTerm(getRegister(reg));
    }

    static const core::arch::Register *getRegister(unsigned int reg) {
        switch (reg) {
        #define REG(lowercase, uppercase) \
            case ARM_REG_##uppercase: return ArmRegisters::lowercase();
        REG(apsr,       APSR)
        REG(apsr_nzcv,  APSR_NZCV)
        REG(cpsr,       CPSR)
        REG(fpexc,      FPEXC)
        REG(fpinst,     FPINST)
        REG(fpinst2,    FPINST2)
        REG(fpscr,      FPSCR)
        REG(fpscr_nzcv, FPSCR_NZCV)
        REG(fpsid,      FPSID)
        REG(itstate,    ITSTATE)
        REG(lr,         LR)
        REG(mvfr0,      MVFR0)
        REG(mvfr1,      MVFR1)
        REG(mvfr2,      MVFR2)
        REG(pc,         PC)
        REG(sp,         SP)
        REG(spsr,       SPSR)

        REG(r0,         R0)
        REG(r1,         R1)
        REG(r2,         R2)
        REG(r3,         R3)
        REG(r4,         R4)
        REG(r5,         R5)
        REG(r6,         R6)
        REG(r7,         R7)
        REG(r8,         R8)
        REG(r9,         R9)
        REG(r10,        R10)
        REG(r11,        R11)
        REG(r12,        R12)
        REG(s0,         S0)
        REG(s1,         S1)
        REG(s2,         S2)
        REG(s3,         S3)
        REG(s4,         S4)
        REG(s5,         S5)
        REG(s6,         S6)
        REG(s7,         S7)
        REG(s8,         S8)
        REG(s9,         S9)
        REG(s10,        S10)
        REG(s11,        S11)
        REG(s12,        S12)
        REG(s13,        S13)
        REG(s14,        S14)
        REG(s15,        S15)
        REG(s16,        S16)
        REG(s17,        S17)
        REG(s18,        S18)
        REG(s19,        S19)
        REG(s20,        S20)
        REG(s21,        S21)
        REG(s22,        S22)
        REG(s23,        S23)
        REG(s24,        S24)
        REG(s25,        S25)
        REG(s26,        S26)
        REG(s27,        S27)
        REG(s28,        S28)
        REG(s29,        S29)
        REG(s30,        S30)
        REG(s31,        S31)

        REG(d0,         D0)
        REG(d1,         D1)
        REG(d2,         D2)
        REG(d3,         D3)
        REG(d4,         D4)
        REG(d5,         D5)
        REG(d6,         D6)
        REG(d7,         D7)
        REG(d8,         D8)
        REG(d9,         D9)
        REG(d10,        D10)
        REG(d11,        D11)
        REG(d12,        D12)
        REG(d13,        D13)
        REG(d14,        D14)
        REG(d15,        D15)
        REG(d16,        D16)
        REG(d17,        D17)
        REG(d18,        D18)
        REG(d19,        D19)
        REG(d20,        D20)
        REG(d21,        D21)
        REG(d22,        D22)
        REG(d23,        D23)
        REG(d24,        D24)
        REG(d25,        D25)
        REG(d26,        D26)
        REG(d27,        D27)
        REG(d28,        D28)
        REG(d29,        D29)
        REG(d30,        D30)
        REG(d31,        D31)

        REG(q0,         Q0)
        REG(q1,         Q1)
        REG(q2,         Q2)
        REG(q3,         Q3)
        REG(q4,         Q4)
        REG(q5,         Q5)
        REG(q6,         Q6)
        REG(q7,         Q7)
        REG(q8,         Q8)
        REG(q9,         Q9)
        REG(q10,        Q10)
        REG(q11,        Q11)
        REG(q12,        Q12)
        REG(q13,        Q13)
        REG(q14,        Q14)
        REG(q15,        Q15)
        #undef REG

        default:
            throw core::irgen::InvalidInstructionException(tr("Invalid register number: %1").arg(reg));
        }
    }
};

ArmInstructionAnalyzer::ArmInstructionAnalyzer(const ArmArchitecture *architecture):
    impl_(std::make_unique<ArmInstructionAnalyzerImpl>(architecture))
{}

ArmInstructionAnalyzer::~ArmInstructionAnalyzer() {}

void ArmInstructionAnalyzer::doCreateStatements(const core::arch::Instruction *instruction, core::ir::Program *program) {
    impl_->createStatements(checked_cast<const ArmInstruction *>(instruction), program);
}

}}} // namespace nc::arch::arm

/* vim:set et sts=4 sw=4: */

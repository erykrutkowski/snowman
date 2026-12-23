/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ArmInstructionAnalyzer.h"

#include <cstdint>
#include <cstring>

#include <QCoreApplication>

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

    void createShift(core::ir::BasicBlock *body, unsigned kind) {
        using namespace core::irgen::expressions;
        ArmExpressionFactoryCallback out(factory_, body, instruction_);
        const bool compact = detail_->op_count == 2;
        const auto value = operand(compact ? 0 : 1);
        const auto amount = operand(compact ? 1 : 2);
        // A32 and T32 register shifts use the low byte. Only ROR wraps
        // modulo 32. Logical shifts by 32 or more produce zero, ASR fills
        // the entire word with the sign bit. Keep every C++ shift below 32.
        const auto count = amount & constant(255, 32);
        const auto bits = amount & constant(31, 32);
        const auto large = unsigned_(count) >= constant(32, 32);
        if (detail_->update_flags) {
            // A zero shift keeps C. For nonzero counts C is the last bit
            // shifted out, even when the destination aliases the count.
            const auto preserve = count == constant(0, 32);
            const auto pos = (count - constant(1, 32)) & constant(31, 32);
            const auto bit = ~(((unsigned_(value) >> pos) & constant(1, 32)) == constant(0, 32));
            const auto beyond = unsigned_(count) > constant(32, 32);
            if (kind == ARM_INS_LSL) {
                const auto back = (constant(32, 32) - count) & constant(31, 32);
                const auto carry = ~(((unsigned_(value) >> back) & constant(1, 32)) == constant(0, 32));
                out[c ^= (preserve & c) | (~preserve & ~beyond & carry)];
            } else if (kind == ARM_INS_LSR) {
                out[c ^= (preserve & c) | (~preserve & ~beyond & bit)];
            } else if (kind == ARM_INS_ASR) {
                out[c ^= (preserve & c) | (~preserve & ~beyond & bit) | (beyond & (signed_(value) < constant(0)))];
            } else {
                out[c ^= (preserve & c) | (~preserve & bit)];
            }
        }
        if (kind == ARM_INS_ROR) {
            const auto back = (constant(32, 32) - bits) & constant(31, 32);
            out[operand(0) ^= (unsigned_(value) >> bits) | (value << back)];
        } else if (kind == ARM_INS_ASR) {
            out[operand(0) ^= signed_(value) >> ((bits | -zero_extend(large, 32)) & constant(31, 32))];
        } else if (kind == ARM_INS_LSR) {
            out[operand(0) ^= (unsigned_(value) >> bits) & -zero_extend(~large, 32)];
        } else {
            out[operand(0) ^= (value << bits) & -zero_extend(~large, 32)];
        }
        if (!handleWriteToPC(body) && detail_->update_flags) {
            out[n ^= signed_(operand(0)) < constant(0), z ^= operand(0) == constant(0),
                less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
        }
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
            if (scalarWidth(first ? 0 : 2) != 64 || !coreReg(first) || !coreReg(first + 1) ||
                getOperandRegister(first + 1) != getOperandRegister(first) + 1) return false;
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
            // return from an exception. Leave unusual shifter forms explicit.
            const auto count = detail_->op_count;
            if ((count != 2 && count != 3) || getOperandRegister(0) == ARM_REG_PC ||
                detail_->operands[count - 1].shift.type != ARM_SFT_INVALID) {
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
            const bool add = instr_->id == ARM_INS_ADD || instr_->id == ARM_INS_ADDW || instr_->id == ARM_INS_CMN;
            auto left = operand(detail_->op_count == 2 ? 0 : 1);
            auto right = operand(detail_->op_count == 2 ? 1 : 2);
            // The decoder spells the wide T2/T3 ADR forms ADDW/SUBW.
            // A Thumb instruction may start two bytes into a word.
            if ((instr_->id == ARM_INS_ADDW || instr_->id == ARM_INS_SUBW) &&
                detail_->op_count == 3 && getOperandRegister(1) == ARM_REG_PC) {
                if (add) _[operand(0) ^= (pc & constant(0xfffffffcu, 32)) + right];
                else _[operand(0) ^= (pc & constant(0xfffffffcu, 32)) - right];
                break;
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
        case ARM_INS_ORR: {
            auto left = operand(detail_->op_count == 2 ? 0 : 1);
            auto right = operand(detail_->op_count == 2 ? 1 : 2);
            if (instr_->id == ARM_INS_AND) _[operand(0) ^= left & right];
            if (instr_->id == ARM_INS_EOR) _[operand(0) ^= left ^ right];
            if (instr_->id == ARM_INS_BIC) _[operand(0) ^= left & ~right];
            if (instr_->id == ARM_INS_ORR) _[operand(0) ^= left | right];
            if (!handleWriteToPC(bodyBasicBlock)) {
                if (detail_->update_flags) {
                    _[
                        n ^= signed_(operand(0)) < constant(0),
                        z ^= operand(0) == constant(0),
                        c ^= intrinsic(),
                        less ^= ~(n == v),
                        less_or_equal ^= less | z,
                        below_or_equal ^= ~c | z
                    ];
                }
            }
            break;
        }
        case ARM_INS_LDM: {
            auto addr = MemoryLocationExpression(core::ir::MemoryLocation(core::ir::MemoryDomain::LAST_REGISTER, 0, 32));

            _[addr ^= operand(0)];

            for (int i = 1; i < detail_->op_count; ++i) {
                _[operand(i) ^= *(addr + constant(4 * (i - 1)))];
            }
            if (detail_->writeback) {
                _[operand(0) ^= addr + constant(4 * (detail_->op_count - 1))];
            }
            for (int i = 1; i < detail_->op_count; ++i) {
                handleWriteToPC(bodyBasicBlock, i);
            }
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
            _[operand(0) ^= operand(1)];
            if (!handleWriteToPC(bodyBasicBlock)) {
                if (detail_->update_flags) {
                    _[n ^= signed_(operand(0)) < constant(0), z ^= operand(0) == constant(0),
                      less ^= n ^ v, less_or_equal ^= less | z, below_or_equal ^= ~c | z];
                }
            }
            break;
        }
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
                _[
                    n ^= signed_(operand(0)) < constant(0),
                    z ^= operand(0) == constant(0),
                    c ^= intrinsic(),
                    less ^= ~(n == v),
                    less_or_equal ^= less | z,
                    below_or_equal ^= ~c | z
                ];
            }
            break;
        }
        case ARM_INS_MLA: {
            _[operand(0) ^= operand(1) * operand(2) + operand(3)];
            if (detail_->update_flags) {
                _[
                    n ^= signed_(operand(0)) < constant(0),
                    z ^= operand(0) == constant(0),
                    c ^= intrinsic(),
                    less ^= ~(n == v),
                    less_or_equal ^= less | z,
                    below_or_equal ^= ~c | z
                ];
            }
            break;
        }
        case ARM_INS_MLS: {
            _[operand(0) ^= operand(3) - operand(1) * operand(2)];
            if (detail_->update_flags) {
                _[
                    n ^= signed_(operand(0)) < constant(0),
                    z ^= operand(0) == constant(0),
                    c ^= intrinsic(),
                    less ^= ~(n == v),
                    less_or_equal ^= less | z,
                    below_or_equal ^= ~c | z
                ];
            }
            break;
        }
        case ARM_INS_MVN: {
            _[operand(0) ^= ~operand(1)];
            if (!handleWriteToPC(bodyBasicBlock)) {
                if (detail_->update_flags) {
                    _[
                        n ^= signed_(operand(0)) < constant(0),
                        z ^= operand(0) == constant(0),
                        c ^= intrinsic(),
                        less ^= ~(n == v),
                        less_or_equal ^= less | z,
                        below_or_equal ^= ~c | z
                    ];
                }
            }
            break;
        }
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
        case ARM_INS_STMDB: {
            for (int i = 1; i < detail_->op_count; ++i) {
                _[*(operand(0) - constant(4 * (detail_->op_count - i))) ^= operand(i)];
            }
            if (detail_->writeback) {
                _[operand(0) ^= operand(0) - constant(4 * (detail_->op_count - 1))];
            }
            break;
        }
        case ARM_INS_TST: {
            _[
                n ^= signed_(operand(0) & operand(1)) < constant(0),
                z ^= (operand(0) & operand(1)) == constant(0),
                c ^= intrinsic(),
                less ^= ~(n == v),
                less_or_equal ^= less | z,
                below_or_equal ^= ~c | z
            ];
            break;
        }
        case ARM_INS_UXTB16:
            _[operand(0) ^= operand(1) & constant(0x00ff00ff, 32)];
            break;
        default: {
            if (!scalarFloat(_)) _(std::make_unique<core::ir::InlineAssembly>());
            break;
        }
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

    static std::unique_ptr<core::ir::Term> createTermForOperand(const cs_arm_op &operand, SmallBitSize sizeHint) {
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

    static std::unique_ptr<core::ir::Term> createDereferenceAddress(const cs_arm_op &operand) {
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

    static std::unique_ptr<core::ir::Term> applyShift(const cs_arm_op &operand, std::unique_ptr<core::ir::Term> result) {
        auto size = result->size();

        switch (operand.shift.type) {
            case ARM_SFT_INVALID: {
                return result;
            }
            case ARM_SFT_ASR: /* FALLTHROUGH */
            case ARM_SFT_ASR_REG: {
                return std::make_unique<core::ir::BinaryOperator>(
                    core::ir::BinaryOperator::SAR,
                    std::move(result),
                    createShiftValue(operand),
                    size);
            }
            case ARM_SFT_LSL: /* FALLTHROUGH */
            case ARM_SFT_LSL_REG: {
                return std::make_unique<core::ir::BinaryOperator>(
                    core::ir::BinaryOperator::SHL,
                    std::move(result),
                    createShiftValue(operand),
                    size);
            }
            case ARM_SFT_LSR: /* FALLTHROUGH */
            case ARM_SFT_LSR_REG: {
                return std::make_unique<core::ir::BinaryOperator>(
                    core::ir::BinaryOperator::SHR,
                    std::move(result),
                    createShiftValue(operand),
                    size);
            }
            case ARM_SFT_ROR: /* FALLTHROUGH */
            case ARM_SFT_ROR_REG: {
                return ror(std::move(result), createShiftValue(operand));
            }
            case ARM_SFT_RRX: /* FALLTHROUGH */
            case ARM_SFT_RRX_REG: {
                auto size = result->size();

                result = std::make_unique<core::ir::BinaryOperator>(
                    core::ir::BinaryOperator::OR,
                    std::make_unique<core::ir::UnaryOperator>(
                        core::ir::UnaryOperator::ZERO_EXTEND,
                        std::move(result),
                        size + 1
                    ),
                    std::make_unique<core::ir::BinaryOperator>(
                        core::ir::BinaryOperator::SHL,
                        std::make_unique<core::ir::UnaryOperator>(
                            core::ir::UnaryOperator::ZERO_EXTEND,
                            std::make_unique<core::ir::MemoryLocationAccess>(ArmRegisters::c()->memoryLocation()),
                            size + 1),
                        std::make_unique<core::ir::Constant>(SizedValue(sizeof(SmallBitSize), size + 1)),
                        size + 1),
                    size + 1);

                result = ror(std::move(result), createShiftValue(operand));

                return std::make_unique<core::ir::UnaryOperator>(
                    core::ir::UnaryOperator::TRUNCATE,
                    std::move(result),
                    size
                );
            }
        }
        unreachable();
    }

    static std::unique_ptr<core::ir::Term> ror(std::unique_ptr<core::ir::Term> a, std::unique_ptr<core::ir::Term> b) {
        auto size = a->size();
        auto aa = a->clone();
        auto bb = std::make_unique<core::ir::BinaryOperator>(
            core::ir::BinaryOperator::SUB,
            std::make_unique<core::ir::Constant>(SizedValue(b->size(), size)),
            b->clone(),
            b->size());

        return std::make_unique<core::ir::BinaryOperator>(
            core::ir::BinaryOperator::OR,
                std::make_unique<core::ir::BinaryOperator>(
                    core::ir::BinaryOperator::SHR,
                    std::move(a),
                    std::move(b),
                    size),
                std::make_unique<core::ir::BinaryOperator>(
                    core::ir::BinaryOperator::SHL,
                    std::move(aa),
                    std::move(bb),
                    size),
                size);
    }

    static std::unique_ptr<core::ir::Term> createShiftValue(const cs_arm_op &operand) {
        switch (operand.shift.type) {
            case ARM_SFT_INVALID:
                return nullptr;
            case ARM_SFT_ASR: /* FALLTHROUGH */
            case ARM_SFT_LSL: /* FALLTHROUGH */
            case ARM_SFT_LSR: /* FALLTHROUGH */
            case ARM_SFT_ROR: /* FALLTHROUGH */
            case ARM_SFT_RRX: {
                return std::make_unique<core::ir::Constant>(SizedValue(sizeof(operand.shift.value) * CHAR_BIT, operand.shift.value));
            }
            case ARM_SFT_ASR_REG: /* FALLTHROUGH */
            case ARM_SFT_LSL_REG: /* FALLTHROUGH */
            case ARM_SFT_LSR_REG: /* FALLTHROUGH */
            case ARM_SFT_ROR_REG: /* FALLTHROUGH */
            case ARM_SFT_RRX_REG: {
                auto reg = getRegister(operand.shift.value);
                return std::make_unique<core::ir::MemoryLocationAccess>(reg->memoryLocation());
            }
        }
        unreachable();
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

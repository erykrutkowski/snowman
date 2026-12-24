/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "Arm64VectorDecoder.h"

namespace nc { namespace arch { namespace arm64 {

namespace {

using Operation = VectorOperation;
using Word = std::uint32_t;

enum Flags: unsigned {
    ACCUMULATE = 1,   ///< The destination is an operand.
    SIGNED = 2,       ///< The type of the elements is always signed.
    UNSIGNED = 4,     ///< The type of the elements is always unsigned.
    PAIR = 8,         ///< Pairwise operation.
};

struct Entry {
    const char *name;
    unsigned flags;
};

/** Three registers of the same type. */
bool threeSame(Word word, Operation &result) {
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 11) & 31;
    const unsigned size = (word >> 22) & 3;

    if (opcode >= 24) { // Floating-point numbers. The upper bit of the size selects the operation.
        static const char *const names[4][8] = {
            {"vmaxnm", "vfma", "vadd", "vmulx", "vceq", nullptr, "vmax", "vrecps"},
            {"vminnm", "vfms", "vsub", nullptr, nullptr, nullptr, "vmin", "vrsqrts"},
            {"vpmaxnm", nullptr, "vpadd", "vmul", "vcge", "vcage", "vpmax", "vdiv"},
            {"vpminnm", nullptr, "vabd", nullptr, "vcgt", "vcagt", "vpmin", nullptr},
        };
        result.name = names[(u ? 2 : 0) + (size >> 1)][opcode - 24];
        result.type = 'f';
        result.size = size & 1 ? 64 : 32;
        result.accumulate = opcode == 25;
        if (result.name && result.name[1] == 'p') result.kind = Operation::PAIRS;
        return result.name;
    }

    static const Entry entries[2][24] = {
        {{"vhadd", 0}, {"vqadd", 0}, {"vrhadd", 0}, {}, {"vhsub", 0}, {"vqsub", 0}, {"vcgt", 0}, {"vcge", 0},
         {"vshl", 0}, {"vqshl", 0}, {"vrshl", 0}, {"vqrshl", 0}, {"vmax", 0}, {"vmin", 0}, {"vabd", 0}, {"vaba", ACCUMULATE},
         {"vadd", UNSIGNED}, {"vtst", UNSIGNED}, {"vmla", ACCUMULATE | UNSIGNED}, {"vmul", UNSIGNED}, {"vpmax", PAIR}, {"vpmin", PAIR},
         {"vqdmulh", SIGNED}, {"vpadd", PAIR | UNSIGNED}},
        {{"vhadd", 0}, {"vqadd", 0}, {"vrhadd", 0}, {}, {"vhsub", 0}, {"vqsub", 0}, {"vcgt", 0}, {"vcge", 0},
         {"vshl", 0}, {"vqshl", 0}, {"vrshl", 0}, {"vqrshl", 0}, {"vmax", 0}, {"vmin", 0}, {"vabd", 0}, {"vaba", ACCUMULATE},
         {"vsub", UNSIGNED}, {"vceq", UNSIGNED}, {"vmls", ACCUMULATE | UNSIGNED}, {"vmul", 0}, {"vpmax", PAIR}, {"vpmin", PAIR},
         {"vqrdmulh", SIGNED}, {}},
    };
    const auto &entry = entries[u][opcode];
    result.name = entry.name;
    result.type = entry.flags & SIGNED || (!u && !(entry.flags & UNSIGNED)) ? 's' : 'u';
    result.size = 8u << size;
    result.accumulate = entry.flags & ACCUMULATE;
    if (entry.flags & PAIR) result.kind = Operation::PAIRS;
    if (opcode == 19 && u) result.type = 'p'; // PMUL
    return result.name;
}

/** Three registers with a different width of the elements. */
bool threeDifferent(Word word, Operation &result) {
    static const Entry entries[2][16] = {
        {{"vaddl", 0}, {"vaddw", 0}, {"vsubl", 0}, {"vsubw", 0}, {"vaddhn", UNSIGNED}, {"vabal", ACCUMULATE}, {"vsubhn", UNSIGNED}, {"vabdl", 0},
         {"vmlal", ACCUMULATE}, {"vqdmlal", ACCUMULATE}, {"vmlsl", ACCUMULATE}, {"vqdmlsl", ACCUMULATE}, {"vmull", 0}, {"vqdmull", 0}, {"vmull", 0}, {}},
        {{"vaddl", 0}, {"vaddw", 0}, {"vsubl", 0}, {"vsubw", 0}, {"vraddhn", UNSIGNED}, {"vabal", ACCUMULATE}, {"vrsubhn", UNSIGNED}, {"vabdl", 0},
         {"vmlal", ACCUMULATE}, {}, {"vmlsl", ACCUMULATE}, {}, {"vmull", 0}, {}, {}, {}},
    };
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 12) & 15, size = (word >> 22) & 3;
    const auto &entry = entries[u][opcode];
    result.name = entry.name;
    result.type = opcode == 14 ? 'p' : u || entry.flags & UNSIGNED ? 'u' : 's';
    result.size = 8u << size;
    result.accumulate = entry.flags & ACCUMULATE;
    result.kind = opcode == 1 || opcode == 3 ? Operation::WIDE : opcode == 4 || opcode == 6 ? Operation::NARROW : Operation::LONG;
    if (result.kind == Operation::NARROW) result.size *= 2;
    return result.name;
}

/** Two registers. */
bool twoRegisters(Word word, Operation &result) {
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 12) & 31;
    const unsigned size = (word >> 22) & 3;
    const bool upper = size & 2;
    result.unary = true;
    result.type = u ? 'u' : 's';
    result.size = 8u << size;

    auto integer = [&](const char *name, char type) {
        result.name = name;
        result.type = type;
        return true;
    };
    auto floating = [&](const char *name) {
        result.name = name;
        result.type = 'f';
        result.size = size & 1 ? 64 : 32;
        return true;
    };
    auto toInteger = [&](const char *name) {
        result.name = name;
        result.size = size & 1 ? 64 : 32;
        result.source = size & 1 ? "_f64" : "_f32";
        return true;
    };

    switch (opcode) {
        case 0: return integer(u ? "vrev32" : "vrev64", 'u');
        case 1: return !u && integer("vrev16", 'u');
        case 2: return integer("vpaddl", result.type);
        case 3: result.accumulate = true; return integer(u ? "vsqadd" : "vuqadd", result.type);
        case 4: return integer(u ? "vclz" : "vcls", result.type);
        case 5:
            if (u && size == 0) return false; // NOT
            result.size = 8;
            return integer(u ? "vrbit" : "vcnt", 'u');
        case 6: result.accumulate = true; return integer("vpadal", result.type);
        case 7: return integer(u ? "vqneg" : "vqabs", 's');
        case 8: return integer(u ? "vcgez" : "vcgtz", 's');
        case 9: return integer(u ? "vclez" : "vceqz", u ? 's' : 'u');
        case 10: return !u && integer("vcltz", 's');
        case 11: return integer(u ? "vneg" : "vabs", 's');
        case 12: return upper && floating(u ? "vcgez" : "vcgtz");
        case 13: return upper && floating(u ? "vclez" : "vceqz");
        case 14: return upper && !u && floating("vcltz");
        case 15: return upper && floating(u ? "vneg" : "vabs");
        case 18:
        case 20:
            result.kind = Operation::NARROW;
            result.size *= 2;
            return opcode == 20 ? integer("vqmovn", result.type) : u ? integer("vqmovun", 's') : integer("vmovn", 'u');
        case 19:
            result.kind = Operation::LONG;
            result.immediate = int(result.size);
            return u && integer("vshll_n", 'u');
        case 22:
            if (upper || (u && size != 1)) return false;
            result.kind = Operation::NARROW;
            result.name = u ? "vcvtx" : "vcvt";
            result.type = 'f';
            result.size = size & 1 ? 64 : 32;
            result.source = size & 1 ? "f32_" : "f16_"; // The narrow type comes first.
            return true;
        case 23:
            if (upper || u) return false;
            result.kind = Operation::LONG;
            result.name = "vcvt";
            result.type = 'f';
            result.size = size & 1 ? 32 : 16;
            result.source = size & 1 ? "f64_" : "f32_"; // The wide type comes first.
            return true;
        case 24: return upper ? !u && floating("vrndp") : floating(u ? "vrnda" : "vrndn");
        case 25: return upper ? floating(u ? "vrndi" : "vrnd") : floating(u ? "vrndx" : "vrndm");
        case 26: return toInteger(upper ? "vcvtp" : "vcvtn");
        case 27: return toInteger(upper ? "vcvt" : "vcvtm");
        case 28:
            if (!upper) return toInteger("vcvta");
            result.size = 32;
            return !(size & 1) && integer(u ? "vrsqrte" : "vrecpe", 'u');
        case 29:
            if (upper) return floating(u ? "vrsqrte" : "vrecpe");
            result.source = size & 1 ? (u ? "_u64" : "_s64") : u ? "_u32" : "_s32";
            return floating("vcvt");
        case 31: return upper && u && floating("vsqrt");
        default: return false;
    }
}

bool acrossLanes(Word word, Operation &result) {
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 12) & 31, size = (word >> 22) & 3;
    result.kind = Operation::ACROSS;
    result.unary = true;
    result.type = u ? 'u' : 's';
    result.size = 8u << size;
    switch (opcode) {
        case 3: result.name = "vaddlv"; break;
        case 10: result.name = "vmaxv"; break;
        case 26: result.name = "vminv"; break;
        case 27: result.name = "vaddv"; result.type = 'u'; break;
        case 12: result.name = size & 2 ? "vminnmv" : "vmaxnmv"; break;
        case 15: result.name = size & 2 ? "vminv" : "vmaxv"; break;
        default: return false;
    }
    if (opcode == 12 || opcode == 15) {
        result.type = 'f';
        result.size = 32;
        return u && !(size & 1);
    }
    return size < 3 && !(opcode == 27 && u);
}

bool shiftByImmediate(Word word, Operation &result) {
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 11) & 31, value = (word >> 16) & 127;
    if (value < 8) return false;
    result.unary = true;
    result.size = value & 64 ? 64 : value & 32 ? 32 : value & 16 ? 16 : 8;
    result.type = u ? 'u' : 's';
    const int right = int(2 * result.size - value), left = int(value - result.size);
    result.immediate = right;
    switch (opcode) {
        case 0: result.name = "vshr_n"; break;
        case 2: result.name = "vsra_n"; result.accumulate = true; break;
        case 4: result.name = "vrshr_n"; break;
        case 6: result.name = "vrsra_n"; result.accumulate = true; break;
        case 8: result.name = "vsri_n"; result.accumulate = true; return u;
        case 10:
            result.name = u ? "vsli_n" : "vshl_n";
            result.accumulate = u;
            result.type = 'u';
            result.immediate = left;
            break;
        case 12: result.name = "vqshlu_n"; result.type = 's'; result.immediate = left; return u;
        case 14: result.name = "vqshl_n"; result.immediate = left; break;
        case 16: case 17: case 18: case 19: {
            static const char *const names[2][4] = {{"vshrn_n", "vrshrn_n", "vqshrn_n", "vqrshrn_n"},
                                                    {"vqshrun_n", "vqrshrun_n", "vqshrn_n", "vqrshrn_n"}};
            result.name = names[u][opcode - 16];
            result.type = opcode < 18 ? (u ? 's' : 'u') : u ? 'u' : 's';
            result.kind = Operation::NARROW;
            result.size *= 2;
            return result.size <= 64;
        }
        case 20:
            result.kind = Operation::LONG;
            result.name = left ? "vshll_n" : "vmovl";
            result.immediate = left ? left : -1;
            return result.size <= 32;
        case 28:
        case 31:
            if (result.size < 32) return false;
            result.name = "vcvt_n";
            if (opcode == 31) {
                result.source = result.size == 64 ? "_f64" : "_f32";
            } else {
                result.source = result.size == 64 ? (u ? "_u64" : "_s64") : u ? "_u32" : "_s32";
                result.type = 'f';
            }
            break;
        default: return false;
    }
    return true;
}

/** The second operand is an element of a register. */
bool byElement(Word word, Operation &result) {
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 12) & 15;
    const unsigned size = (word >> 22) & 3;
    const unsigned h = (word >> 11) & 1, l = (word >> 21) & 1, m = (word >> 20) & 1;
    result.size = 8u << size;
    result.type = u ? 'u' : 's';
    result.laneRegister = (word >> 16) & 31;

    static const char *const names[2][16] = {
        {nullptr, "vfma", "vmlal", "vqdmlal", nullptr, "vfms", "vmlsl", "vqdmlsl",
         "vmul", "vmul", "vmull", "vqdmull", "vqdmulh", "vqrdmulh", "vdot", nullptr},
        {"vmla", nullptr, "vmlal", nullptr, "vmls", nullptr, "vmlsl", nullptr,
         nullptr, "vmulx", "vmull", nullptr, nullptr, "vqrdmlah", "vdot", "vqrdmlsh"},
    };
    result.name = names[u][opcode];
    if (!result.name) return false;
    result.accumulate = opcode < 8 || opcode >= 14 || (u && opcode == 13);
    if (opcode == 2 || opcode == 3 || opcode == 6 || opcode == 7 || opcode == 10 || opcode == 11) result.kind = Operation::LONG;
    if (opcode == 1 || opcode == 5 || opcode == 9) {
        if (size < 2) return false;
        result.type = 'f';
    } else if (size == 0 || size == 3 || (opcode == 14 && size != 2)) {
        return false;
    } else if (opcode == 0 || opcode == 4 || opcode == 8) {
        result.type = 'u';
    } else if (opcode == 13 || opcode == 15) {
        result.type = 's';
    }
    if (size == 1) {
        result.lane = int(h * 4 + l * 2 + m);
        result.laneRegister &= 15;
    } else if (size == 2) {
        result.lane = int(h * 2 + l);
    } else {
        result.lane = int(h);
        if (l) return false;
    }
    return true;
}

/** Dot products and saturating multiply-accumulate. */
bool threeSameExtra(Word word, Operation &result) {
    const bool u = word & (1u << 29);
    const unsigned opcode = (word >> 11) & 15, size = (word >> 22) & 3;
    result.accumulate = true;
    result.size = 8u << size;
    result.type = u ? 'u' : 's';
    if (opcode == 2) {
        result.name = "vdot";
        return size == 2;
    }
    result.name = opcode == 0 ? "vqrdmlah" : "vqrdmlsh";
    result.type = 's';
    return u && opcode < 2 && (size == 1 || size == 2);
}

} // anonymous namespace

std::string VectorOperation::function() const {
    std::string result = name;
    if (lane >= 0) result += "_lane";
    result += '_';
    if (kind != LANES && source[0]) result += source;
    result += type;
    result += std::to_string(size);
    if (kind == LANES) result += source;
    return result;
}

bool decodeVectorOperation(Word word, VectorOperation &result) {
    result = VectorOperation();
    result.scalar = (word & 0x50000000) == 0x50000000;
    const bool full = result.scalar || word & (1u << 30);
    const Word shape = word & (result.scalar ? 0x8f000000 : 0x9f000000);

    bool found = false;
    if (shape == 0x0e000000) {
        if ((word & 0x00200400) == 0x00200400) {
            found = threeSame(word, result);
        } else if ((word & 0x00200c00) == 0x00200000) {
            found = threeDifferent(word, result);
        } else if ((word & 0x003e0c00) == 0x00200800) {
            found = twoRegisters(word, result);
        } else if ((word & 0x003e0c00) == 0x00300800) {
            found = !result.scalar && acrossLanes(word, result);
        } else if ((word & 0x00208400) == 0x00008400) {
            found = threeSameExtra(word, result);
        }
    } else if (shape == 0x0f000000) {
        if (word & 0x400) {
            found = !(word & 0x00800000) && shiftByImmediate(word, result);
        } else {
            found = byElement(word, result);
        }
    }
    // A single 64-bit element is a scalar. Capstone rejects other reserved forms.
    return found && (full || result.size < 64 || result.kind == VectorOperation::NARROW || result.kind == VectorOperation::LONG);
}

}}} // namespace nc::arch::arm64

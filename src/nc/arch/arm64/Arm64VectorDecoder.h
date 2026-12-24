/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <cstdint>
#include <string>

namespace nc { namespace arch { namespace arm64 {

/**
 * Advanced SIMD instruction that computes lanes of a vector register. The
 * name and the type of the elements are those of the matching function in the
 * Arm C Language Extensions, for example vadd and u32.
 */
struct VectorOperation {
    enum Kind {
        LANES,  ///< Each 64-bit half of the result depends on the same half of the operands.
        PAIRS,  ///< Neighboring elements of both operands form the result.
        ACROSS, ///< All elements of one register form a scalar result.
        LONG,   ///< The elements of the result are twice as wide as those of the operands.
        WIDE,   ///< The same, but the first operand already has wide elements.
        NARROW, ///< The elements of the result are half as wide as those of the operands.
    };

    Kind kind = LANES;
    const char *name = nullptr;  ///< Name without the type of the elements.
    char type = 'u';             ///< Type of the elements: u, s, f or p.
    unsigned size = 0;           ///< Size of the elements in the name.
    const char *source = "";     ///< Type of the operand of a conversion, including the underscore.
    bool scalar = false;         ///< The operation uses only the lowest element.
    bool accumulate = false;     ///< The destination is the first operand, too.
    bool unary = false;          ///< There is no second source register.
    int immediate = -1;          ///< Number of bits in a shift or in a fraction.
    int lane = -1;               ///< Position of the only used element in the second source register.
    unsigned laneRegister = 0;   ///< Number of the register with this element.

    /** \return Name of the function that computes one half of the result. */
    std::string function() const;
};

/**
 * \param word      Encoding of an instruction.
 * \param result    Description of the operation.
 *
 * \return True if the encoding is a lane-wise operation.
 */
bool decodeVectorOperation(std::uint32_t word, VectorOperation &result);

}}} // namespace nc::arch::arm64

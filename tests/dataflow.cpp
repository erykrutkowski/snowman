/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include <nc/core/ir/dflow/AbstractValue.h>

#include "Check.h"
#include <climits>
#include <vector>

using nc::ConstantValue;
using nc::SizedValue;
using nc::core::ir::dflow::AbstractValue;

namespace {

// Enumerate each of the 3^4 combinations of zero, one and unknown bits.
std::vector<unsigned> concretize(const AbstractValue &value) {
    std::vector<unsigned> result;
    for (unsigned i = 0; i < 16; ++i) {
        if ((i & value.oneBits()) == i && ((15 ^ i) & value.zeroBits()) == (15 ^ i)) {
            result.push_back(i);
        }
    }
    return result;
}

struct Expected {
    unsigned zeros = 0;
    unsigned ones = 0;

    void add(unsigned n) {
        zeros |= ~n;
        ones |= n;
    }

    void check(const AbstractValue &value, int width) const {
        const auto mask = (1u << width) - 1;
        TEST_CHECK(value.size() == width);
        TEST_CHECK(value.zeroBits() == (zeros & mask));
        TEST_CHECK(value.oneBits() == (ones & mask));
    }
};

int signedNibble(unsigned n) {
    return n >= 8 ? static_cast<int>(n) - 16 : static_cast<int>(n);
}

void checkPair(const AbstractValue &a, const AbstractValue &b) {
    Expected sum, difference, negative, less, leq, signedLess, signedLeq, equal;
    for (auto x : concretize(a)) {
        negative.add(-x);
        for (auto y : concretize(b)) {
            sum.add(x + y);
            difference.add(x - y);
            less.add(x < y);
            leq.add(x <= y);
            signedLess.add(signedNibble(x) < signedNibble(y));
            signedLeq.add(signedNibble(x) <= signedNibble(y));
            equal.add(x == y);
        }
    }
    sum.check(a + b, 4);
    difference.check(a - b, 4);
    negative.check(-a, 4);
    less.check(a.asUnsigned() < b.asUnsigned(), 1);
    leq.check(a.asUnsigned() <= b.asUnsigned(), 1);
    signedLess.check(a.asSigned() < b.asSigned(), 1);
    signedLeq.check(a.asSigned() <= b.asSigned(), 1);
    equal.check(a == b, 1);
}

} // namespace

int main() {
    std::vector<AbstractValue> values;
    for (unsigned zero = 0; zero < 16; ++zero) {
        for (unsigned one = 0; one < 16; ++one) {
            if ((zero | one) == 15) {
                values.emplace_back(4, zero, one);
            }
        }
    }
    TEST_CHECK(values.size() == 81);
    for (const auto &a : values) {
        for (const auto &b : values) {
            checkPair(a, b);
        }
    }

    AbstractValue word = SizedValue(32, 0x12345678);
    TEST_CHECK(word.shift(-8).resize(8).asConcrete().value() == 0x56);
    TEST_CHECK(nc::bitShift(1u, INT_MIN) == 0);
    const AbstractValue min = SizedValue(64, ConstantValue(1) << 63);
    const AbstractValue minusOne = SizedValue(64, -1);
    TEST_CHECK(!(min.asSigned() / minusOne.asSigned()).isConcrete());
    TEST_CHECK(!(min.asSigned() % minusOne.asSigned()).isConcrete());
    TEST_CHECK((-min).asConcrete().value() == min.asConcrete().value());
    TEST_CHECK((minusOne + SizedValue(64, 1)).asConcrete().value() == 0);
    TEST_CHECK((min.asSigned() >> minusOne).asConcrete().signedValue() == -1);
    TEST_CHECK((min.asUnsigned() >> minusOne).asConcrete().value() == 0);
    TEST_CHECK(!AbstractValue(128, -1, 0).isConcrete());
    TEST_CHECK(!(word + AbstractValue(8, 0, 0)).isConcrete());
}

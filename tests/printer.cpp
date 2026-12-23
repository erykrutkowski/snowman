/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include <nc/common/make_unique.h>
#include <nc/core/likec/BinaryOperator.h>
#include <nc/core/likec/CallOperator.h>
#include <nc/core/likec/FunctionDeclaration.h>
#include <nc/core/likec/InlineAssembly.h>
#include <nc/core/likec/IntegerConstant.h>
#include <nc/core/likec/MemberDeclaration.h>
#include <nc/core/likec/Tree.h>
#include <nc/core/likec/Types.h>
#include <nc/core/mangling/DefaultDemangler.h>

#include "Check.h"

using namespace nc::core::likec;

int main() {
    nc::core::mangling::DefaultDemangler demangler;
    TEST_CHECK(demangler.demangle("").isEmpty());
    TEST_CHECK(demangler.demangle("_Z3fooi") == "foo(int)");

    Tree tree;
    tree.setIntSize(32);
    const auto *number = tree.makeIntegerType(32, false);
    const auto *byte = tree.makeIntegerType(8, true);
    const auto *half = tree.makeIntegerType(16, true);
    const auto *word = tree.makeIntegerType(32, true);
    TEST_CHECK(tree.integerPromotion(byte) == number);
    TEST_CHECK(tree.integerPromotion(half) == number);
    TEST_CHECK(tree.usualArithmeticConversion(number, half) == number);
    TEST_CHECK(tree.usualArithmeticConversion(word, half) == word);
    auto value = [=](int n) { return std::make_unique<IntegerConstant>(n, number); };
    BinaryOperator flags(BinaryOperator::BITWISE_XOR,
        std::make_unique<BinaryOperator>(BinaryOperator::LT, value(1), value(2)),
        std::make_unique<BinaryOperator>(BinaryOperator::EQ, value(3), value(4)));
    TEST_CHECK(flags.toString() == "(1 < 2) ^ (3 == 4)");

    const auto *row = tree.makeArrayType(number, 3);
    const auto *matrix = tree.makeArrayType(row, 2);
    const auto *rows = tree.makePointerType(row);
    TEST_CHECK(matrix->sizeOf() == 6 * 32);
    TEST_CHECK(MemberDeclaration("m", matrix).toString() == "int32_t m[2][3];");
    TEST_CHECK(VariableDeclaration("p", rows).toString() == "int32_t (*p)[3];");
    TEST_CHECK(rows->toString() == "int32_t (*)[3]");
    const auto *pointers = tree.makeArrayType(tree.makePointerType(number), 4);
    TEST_CHECK(VariableDeclaration("table", pointers).toString() == "int32_t *table[4];");

    FunctionPointerType callback(64, number, true);
    callback.addArgumentType(rows);
    TEST_CHECK(MemberDeclaration("cb", &callback).toString() == "int32_t (*cb)(int32_t (*)[3], ...);");
    FunctionDeclaration function(tree, "get", rows);
    function.addArgument(std::make_unique<ArgumentDeclaration>("key", row));
    TEST_CHECK(function.toString() == "int32_t (*get(int32_t key[3]))[3];");

    // Repeated argument values do not imply redundant arguments.
    CallOperator call(std::make_unique<FunctionIdentifier>(&function));
    call.addArgument(std::make_unique<IntegerConstant>(7, number));
    call.addArgument(std::make_unique<IntegerConstant>(7, number));
    TEST_CHECK(call.toString() == "get(7, 7)");
    call.setComment("a*/b");
    TEST_CHECK(call.toString() == "/* a* /b */ get(7, 7)");
    function.setComment("a*/b");
    TEST_CHECK(function.toString().startsWith("/* a* /b */"));
    TEST_CHECK(InlineAssembly("a\"b").toString() == "__asm__(\"a\\\"b\");");
}

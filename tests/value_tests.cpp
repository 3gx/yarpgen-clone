#include "value.h"

#include <cstdlib>
#include <iostream>
#include <string>

using namespace yarpgen;

namespace {
int failures = 0;

void check(bool condition, const std::string &message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void check_value(Value value, Type type, WideInt expected, const std::string &message) {
    check(value.type == type && value.data == expected,
          message + ": got " + to_string(value));
}

void test_types() {
    check(bit_width(Type::SChar) == 8, "signed char is 8 bits");
    check(bit_width(Type::UShort) == 16, "unsigned short is 16 bits");
    check(bit_width(Type::SInt) == 32, "int is 32 bits");
    check(bit_width(Type::ULong) == 64, "unsigned long is 64 bits");
    check(promote(Type::Bool) == Type::SInt, "bool promotes to int");
    check(promote(Type::UShort) == Type::SInt, "unsigned short promotes to int");
    check(promote(Type::UInt) == Type::UInt, "unsigned int promotes to itself");
    check(common_type(Type::UInt, Type::SLong) == Type::SLong,
          "LP64 long represents unsigned int");
    check(common_type(Type::ULong, Type::SLongLong) == Type::ULongLong,
          "same-width unsigned long and signed long long use unsigned long long");
    check(common_type(Type::SChar, Type::UShort) == Type::SInt,
          "small operands promote before conversion");
}

void test_conversions() {
    check_value(make_value(Type::UChar, 258), Type::UChar, 2, "unsigned narrowing wraps");
    check_value(make_value(Type::SChar, 255), Type::SChar, -1, "signed narrowing uses target bits");
    check_value(make_value(Type::Bool, -9), Type::Bool, 1, "bool normalizes to one");
    check_value(from_bits(Type::SInt, 0x80000000U), Type::SInt, min_value(Type::SInt),
                "signed minimum bit pattern");
    check(to_bits(make_value(Type::SChar, -1)) == 0xffU, "negative value bits are masked");
    check(to_string(min_value(Type::SLongLong)) == "-9223372036854775808",
          "64-bit minimum formats correctly");
    check(to_string(max_value(Type::ULongLong)) == "18446744073709551615",
          "64-bit unsigned maximum formats correctly");
}

void test_unary() {
    auto min = make_value(Type::SInt, min_value(Type::SInt));
    check(evaluate_unary(UnaryOp::Minus, min).status == OperationStatus::UndefinedBehavior,
          "signed minimum negation is rejected");
    auto wrapped = evaluate_unary(UnaryOp::Minus, make_value(Type::UInt, 1));
    check(wrapped.status == OperationStatus::Defined, "unsigned negation is defined");
    check_value(result_value(wrapped), Type::UInt, max_value(Type::UInt),
                "unsigned negation wraps");
    auto promoted = evaluate_unary(UnaryOp::BitNot, make_value(Type::SChar, 0));
    check_value(result_value(promoted), Type::SInt, -1, "bit-not applies integer promotion");
    check_value(result_value(evaluate_unary(UnaryOp::LogicalNot, make_value(Type::SInt, 0))),
                Type::SInt, 1, "logical not returns int-compatible value");
}

void test_binary_arithmetic() {
    auto int_max = make_value(Type::SInt, max_value(Type::SInt));
    auto int_min = make_value(Type::SInt, min_value(Type::SInt));
    check(evaluate_binary(BinaryOp::Add, int_max, make_value(Type::SInt, 1)).status ==
              OperationStatus::UndefinedBehavior,
          "signed addition overflow is rejected");
    check(evaluate_binary(BinaryOp::Sub, int_min, make_value(Type::SInt, 1)).status ==
              OperationStatus::UndefinedBehavior,
          "signed subtraction overflow is rejected");
    check(evaluate_binary(BinaryOp::Mul, int_max, make_value(Type::SInt, 2)).status ==
              OperationStatus::UndefinedBehavior,
          "signed multiplication overflow is rejected");
    check(evaluate_binary(BinaryOp::Div, int_max, make_value(Type::SInt, 0)).status ==
              OperationStatus::UndefinedBehavior,
          "division by zero is rejected");
    check(evaluate_binary(BinaryOp::Rem, int_min, make_value(Type::SInt, -1)).status ==
              OperationStatus::UndefinedBehavior,
          "minimum remainder minus one is rejected");

    auto sum = evaluate_binary(BinaryOp::Add, make_value(Type::UInt, 0xffffffffU),
                               make_value(Type::UInt, 2));
    check_value(result_value(sum), Type::UInt, 1, "unsigned addition wraps");
    auto mixed = evaluate_binary(BinaryOp::Add, make_value(Type::UInt, 0xffffffffU),
                                 make_value(Type::SLong, -1));
    check_value(result_value(mixed), Type::SLong, 4294967294LL,
                "LP64 mixed arithmetic uses signed long");
}

void test_shifts() {
    check(evaluate_binary(BinaryOp::Shl, make_value(Type::SInt, 1),
                          make_value(Type::SInt, -1)).status == OperationStatus::UndefinedBehavior,
          "negative shift count is rejected");
    check(evaluate_binary(BinaryOp::Shr, make_value(Type::SInt, 1),
                          make_value(Type::SInt, 32)).status == OperationStatus::UndefinedBehavior,
          "oversized shift count is rejected");
    check(evaluate_binary(BinaryOp::Shl, make_value(Type::SInt, -1),
                          make_value(Type::SInt, 1)).status == OperationStatus::UndefinedBehavior,
          "negative signed left shift is rejected");
    check(evaluate_binary(BinaryOp::Shl, make_value(Type::SInt, 0x40000000),
                          make_value(Type::SInt, 1)).status == OperationStatus::UndefinedBehavior,
          "unrepresentable signed left shift is rejected");
    check(evaluate_binary(BinaryOp::Shr, make_value(Type::SInt, -2),
                          make_value(Type::SInt, 1)).status ==
              OperationStatus::ImplementationDefined,
          "negative signed right shift is marked implementation-defined");
    check_value(result_value(evaluate_binary(BinaryOp::Shl, make_value(Type::UInt, 1),
                                             make_value(Type::UInt, 31))),
                Type::UInt, 0x80000000U, "unsigned shift uses promoted left type");
}

void test_bitwise_and_comparison() {
    auto value = evaluate_binary(BinaryOp::BitXor, make_value(Type::SChar, 0x55),
                                 make_value(Type::SChar, 0x0f));
    check_value(result_value(value), Type::SInt, 0x5a, "bitwise operands promote to int");
    check_value(result_value(evaluate_binary(BinaryOp::Less, make_value(Type::SInt, -1),
                                             make_value(Type::UInt, 1))),
                Type::SInt, 0, "usual conversions affect signed comparison");
    check_value(result_value(evaluate_binary(BinaryOp::LogicalAnd, make_value(Type::SInt, 2),
                                             make_value(Type::SInt, 3))),
                Type::SInt, 1, "logical and returns zero or one");
}

void test_exhaustive_char_operations() {
    const BinaryOp operations[] = {
        BinaryOp::Add, BinaryOp::Sub, BinaryOp::Mul, BinaryOp::Div,
        BinaryOp::Rem, BinaryOp::Shl, BinaryOp::Shr, BinaryOp::BitAnd,
        BinaryOp::BitOr, BinaryOp::BitXor,
    };
    for (int lhs = -128; lhs <= 127; ++lhs) {
        for (int rhs = -128; rhs <= 127; ++rhs) {
            for (BinaryOp op : operations) {
                auto result = evaluate_binary(op, make_value(Type::SChar, lhs),
                                              make_value(Type::SChar, rhs));
                if (result.status == OperationStatus::Defined) {
                    auto value = result_value(result);
                    check(value.data >= min_value(value.type) && value.data <= max_value(value.type),
                          "exhaustive signed-char result is in range");
                }
            }
        }
    }
}
} // namespace

int main() {
    test_types();
    test_conversions();
    test_unary();
    test_binary_arithmetic();
    test_shifts();
    test_bitwise_and_comparison();
    test_exhaustive_char_operations();
    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "value tests passed\n";
    return EXIT_SUCCESS;
}

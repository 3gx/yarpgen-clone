#include "expr.h"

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

std::unique_ptr<Expression> repaired(std::unique_ptr<Expression> expression) {
    Environment environment;
    analyze_expression(expression, environment);
    return expression;
}

void check_eval(const std::unique_ptr<Expression> &expression, WideInt expected,
                const std::string &message) {
    check(expression->evaluated == expected,
          message + ": got " + to_string(expression->evaluated) + ", expected " +
              to_string(expected));
}

void test_arithmetic_rewrites() {
    auto add = make_binary(BinaryOp::Add, make_constant(Type::SInt, max_value(Type::SInt)),
                           make_constant(Type::SInt, 1));
    add = repaired(std::move(add));
    check(add->binary_op == BinaryOp::Sub, "overflowing addition becomes subtraction");
    check_eval(add, max_value(Type::SInt) - 1, "addition replacement value");

    auto sub = make_binary(BinaryOp::Sub, make_constant(Type::SInt, min_value(Type::SInt)),
                           make_constant(Type::SInt, 1));
    sub = repaired(std::move(sub));
    check(sub->binary_op == BinaryOp::Add, "overflowing subtraction becomes addition");
    check_eval(sub, min_value(Type::SInt) + 1, "subtraction replacement value");

    auto mul = make_binary(BinaryOp::Mul, make_constant(Type::SInt, max_value(Type::SInt)),
                           make_constant(Type::SInt, 2));
    mul = repaired(std::move(mul));
    check(mul->binary_op == BinaryOp::Div, "overflowing multiplication becomes division");
    check_eval(mul, max_value(Type::SInt) / 2, "multiplication replacement value");

    auto special = make_binary(BinaryOp::Mul, make_constant(Type::SInt, min_value(Type::SInt)),
                               make_constant(Type::SInt, -1));
    special = repaired(std::move(special));
    check(special->binary_op == BinaryOp::Sub, "MIN * -1 falls back to subtraction");
    check_eval(special, min_value(Type::SInt) + 1, "MIN * -1 replacement value");

    auto div = make_binary(BinaryOp::Div, make_constant(Type::SInt, 123),
                           make_constant(Type::SInt, 0));
    div = repaired(std::move(div));
    check(div->binary_op == BinaryOp::Mul, "division by zero becomes multiplication");
    check_eval(div, 0, "division replacement value");

    auto rem = make_binary(BinaryOp::Rem, make_constant(Type::SInt, min_value(Type::SInt)),
                           make_constant(Type::SInt, -1));
    rem = repaired(std::move(rem));
    check(rem->binary_op == BinaryOp::Sub, "MIN % -1 becomes subtraction");
    check_eval(rem, min_value(Type::SInt) + 1, "remainder replacement value");

    auto neg = make_unary(UnaryOp::Minus, make_constant(Type::SInt, min_value(Type::SInt)));
    neg = repaired(std::move(neg));
    check(neg->unary_op == UnaryOp::Plus, "minimum negation becomes unary plus");
    check_eval(neg, min_value(Type::SInt), "negation replacement value");
}

void test_shift_rewrites() {
    auto negative_count = make_binary(BinaryOp::Shl, make_constant(Type::SInt, 1),
                                      make_constant(Type::SInt, -1));
    negative_count = repaired(std::move(negative_count));
    check_eval(negative_count, 2, "negative shift count is made safe");

    auto large_count = make_binary(BinaryOp::Shr, make_constant(Type::UInt, 0x80000000U),
                                   make_constant(Type::UInt, 33));
    large_count = repaired(std::move(large_count));
    check_eval(large_count, 0x40000000U, "oversized shift count is reduced");

    auto negative_left = make_binary(BinaryOp::Shl, make_constant(Type::SInt, -1),
                                     make_constant(Type::SInt, 1));
    negative_left = repaired(std::move(negative_left));
    check_eval(negative_left, max_value(Type::SInt), "negative signed left shift is repaired");

    auto overflow_left = make_binary(BinaryOp::Shl, make_constant(Type::SInt, 0x40000000),
                                     make_constant(Type::SInt, 1));
    overflow_left = repaired(std::move(overflow_left));
    check_eval(overflow_left, 0x40000000, "signed left shift overflow reduces count");

    auto negative_right = make_binary(BinaryOp::Shr, make_constant(Type::SInt, -4),
                                      make_constant(Type::SInt, 1));
    negative_right = repaired(std::move(negative_right));
    check_eval(negative_right, 1073741822, "negative signed right shift is repaired");
}

void test_environment_and_casts() {
    Environment environment;
    environment.add({"x", Type::SInt, make_value(Type::SInt, 7), SymbolCategory::Input, 0, true});
    auto variable = make_variable(*environment.find("x"));
    auto cast = make_cast(Type::ULong, std::move(variable));
    analyze_expression(cast, environment);
    check(cast->type == Type::ULong, "cast result type");
    check_eval(cast, 7, "cast result value");

    auto conditional = make_conditional(make_constant(Type::SInt, 1),
                                        make_constant(Type::SChar, 12),
                                        make_constant(Type::SChar, 99));
    analyze_expression(conditional, environment);
    check_eval(conditional, 12, "conditional selects known branch");
}

void test_exhaustive_signed_char_repairs() {
    const BinaryOp operations[] = {
        BinaryOp::Add, BinaryOp::Sub, BinaryOp::Mul, BinaryOp::Div,
        BinaryOp::Rem, BinaryOp::Shl, BinaryOp::Shr,
    };
    for (int lhs = -128; lhs <= 127; ++lhs) {
        for (int rhs = -128; rhs <= 127; ++rhs) {
            for (BinaryOp op : operations) {
                auto expression = make_binary(op, make_constant(Type::SChar, lhs),
                                              make_constant(Type::SChar, rhs));
                expression = repaired(std::move(expression));
                auto check_result = evaluate_binary(expression->binary_op,
                                                    expression_value(*expression->lhs),
                                                    expression_value(*expression->rhs));
                check(check_result.status == OperationStatus::Defined,
                      "exhaustive repaired operation is defined");
                check(expression->evaluated >= min_value(expression->type) &&
                          expression->evaluated <= max_value(expression->type),
                      "exhaustive repaired value is in range");
            }
        }
    }
}
} // namespace

int main() {
    test_arithmetic_rewrites();
    test_shift_rewrites();
    test_environment_and_casts();
    test_exhaustive_signed_char_repairs();
    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "expression tests passed\n";
    return EXIT_SUCCESS;
}

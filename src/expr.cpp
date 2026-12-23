#include "expr.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace yarpgen {

void Environment::add(Symbol symbol) {
    if (find(symbol.name) != nullptr) {
        throw std::logic_error("duplicate symbol: " + symbol.name);
    }
    symbol.value = make_value(symbol.type, symbol.value.data);
    symbols_.push_back(std::move(symbol));
}

Symbol *Environment::find(const std::string &name) {
    auto found = std::find_if(symbols_.begin(), symbols_.end(),
                              [&](const Symbol &symbol) { return symbol.name == name; });
    return found == symbols_.end() ? nullptr : &*found;
}

const Symbol *Environment::find(const std::string &name) const {
    auto found = std::find_if(symbols_.begin(), symbols_.end(),
                              [&](const Symbol &symbol) { return symbol.name == name; });
    return found == symbols_.end() ? nullptr : &*found;
}

void Environment::set(const std::string &name, Value value) {
    Symbol *symbol = find(name);
    if (symbol == nullptr) {
        throw std::logic_error("unknown symbol: " + name);
    }
    symbol->value = make_value(symbol->type, value.data);
}

void Environment::prune(unsigned scope_depth) {
    symbols_.erase(std::remove_if(symbols_.begin(), symbols_.end(),
                                  [&](const Symbol &symbol) {
                                      return !symbol.global && symbol.scope_depth > scope_depth;
                                  }),
                   symbols_.end());
}

std::vector<const Symbol *> Environment::readable() const {
    std::vector<const Symbol *> result;
    for (const auto &symbol : symbols_) {
        if (symbol.category != SymbolCategory::Output) {
            result.push_back(&symbol);
        }
    }
    return result;
}

std::vector<const Symbol *> Environment::writable() const {
    std::vector<const Symbol *> result;
    for (const auto &symbol : symbols_) {
        if (symbol.category != SymbolCategory::Input) {
            result.push_back(&symbol);
        }
    }
    return result;
}

namespace {

Type binary_result_type(BinaryOp op, Type lhs, Type rhs) {
    if (op == BinaryOp::Shl || op == BinaryOp::Shr) {
        return promote(lhs);
    }
    if (op == BinaryOp::LogicalAnd || op == BinaryOp::LogicalOr ||
        op == BinaryOp::Equal || op == BinaryOp::NotEqual || op == BinaryOp::Less ||
        op == BinaryOp::LessEqual || op == BinaryOp::Greater ||
        op == BinaryOp::GreaterEqual) {
        return Type::SInt;
    }
    return common_type(lhs, rhs);
}

void repair_negative_shift_left(std::unique_ptr<Expression> &expression,
                                const Environment &environment) {
    const Type operand_type = expression->lhs->type;
    auto minimum = make_constant(operand_type, min_value(operand_type));
    expression->lhs = make_binary(BinaryOp::Sub, std::move(expression->lhs), std::move(minimum));
    analyze_expression(expression->lhs, environment);
}

bool repair_shift_count(std::unique_ptr<Expression> &expression,
                        const Environment &environment) {
    const Type result_type = promote(expression->lhs->type);
    WideInt count = expression->rhs->evaluated;
    if (count < 0) {
        count = -count;
    }
    count %= bit_width(result_type);

    for (;;) {
        auto candidate = make_constant(expression->rhs->type, count);
        auto trial = evaluate_binary(expression->binary_op, expression_value(*expression->lhs),
                                     expression_value(*candidate));
        if (trial.status == OperationStatus::Defined) {
            expression->rhs = std::move(candidate);
            analyze_expression(expression->rhs, environment);
            return true;
        }
        if (count == 0) {
            return false;
        }
        --count;
    }
}

} // namespace

std::unique_ptr<Expression> make_constant(Type type, WideInt value) {
    auto expression = std::make_unique<Expression>();
    expression->kind = ExprKind::Constant;
    expression->type = type;
    expression->evaluated = make_value(type, value).data;
    expression->unary_op = UnaryOp::Plus;
    expression->binary_op = BinaryOp::Add;
    return expression;
}

std::unique_ptr<Expression> make_variable(const Symbol &symbol) {
    auto expression = make_constant(symbol.type, symbol.value.data);
    expression->kind = ExprKind::Variable;
    expression->name = symbol.name;
    return expression;
}

std::unique_ptr<Expression> make_unary(UnaryOp op, std::unique_ptr<Expression> operand) {
    auto expression = make_constant(op == UnaryOp::LogicalNot ? Type::SInt : promote(operand->type), 0);
    expression->kind = ExprKind::Unary;
    expression->unary_op = op;
    expression->lhs = std::move(operand);
    return expression;
}

std::unique_ptr<Expression> make_binary(BinaryOp op, std::unique_ptr<Expression> lhs,
                                        std::unique_ptr<Expression> rhs) {
    auto expression = make_constant(binary_result_type(op, lhs->type, rhs->type), 0);
    expression->kind = ExprKind::Binary;
    expression->binary_op = op;
    expression->lhs = std::move(lhs);
    expression->rhs = std::move(rhs);
    return expression;
}

std::unique_ptr<Expression> make_cast(Type type, std::unique_ptr<Expression> operand) {
    if (operand->type == type) {
        return operand;
    }
    auto expression = make_constant(type, 0);
    expression->kind = ExprKind::Cast;
    expression->lhs = std::move(operand);
    return expression;
}

std::unique_ptr<Expression> make_conditional(std::unique_ptr<Expression> condition,
                                             std::unique_ptr<Expression> then_expr,
                                             std::unique_ptr<Expression> else_expr) {
    const Type result_type = then_expr->type == else_expr->type
                                 ? then_expr->type
                                 : common_type(then_expr->type, else_expr->type);
    auto expression = make_constant(result_type, 0);
    expression->kind = ExprKind::Conditional;
    expression->lhs = std::move(condition);
    expression->rhs = std::move(then_expr);
    expression->third = std::move(else_expr);
    return expression;
}

std::unique_ptr<Expression> clone_expression(const Expression &expression) {
    auto result = make_constant(expression.type, expression.evaluated);
    result->kind = expression.kind;
    result->name = expression.name;
    result->unary_op = expression.unary_op;
    result->binary_op = expression.binary_op;
    if (expression.lhs != nullptr) {
        result->lhs = clone_expression(*expression.lhs);
    }
    if (expression.rhs != nullptr) {
        result->rhs = clone_expression(*expression.rhs);
    }
    if (expression.third != nullptr) {
        result->third = clone_expression(*expression.third);
    }
    return result;
}

void analyze_expression(std::unique_ptr<Expression> &expression, const Environment &environment) {
    if (expression == nullptr) {
        throw std::logic_error("cannot analyze a null expression");
    }

    switch (expression->kind) {
    case ExprKind::Constant:
        expression->evaluated = make_value(expression->type, expression->evaluated).data;
        return;
    case ExprKind::Variable: {
        const Symbol *symbol = environment.find(expression->name);
        if (symbol == nullptr) {
            throw std::logic_error("expression refers to unknown symbol: " + expression->name);
        }
        expression->type = symbol->type;
        expression->evaluated = symbol->value.data;
        return;
    }
    case ExprKind::Cast:
        analyze_expression(expression->lhs, environment);
        expression->evaluated = make_value(expression->type, expression->lhs->evaluated).data;
        return;
    case ExprKind::Conditional:
        analyze_expression(expression->lhs, environment);
        analyze_expression(expression->rhs, environment);
        analyze_expression(expression->third, environment);
        expression->type = expression->rhs->type == expression->third->type
                               ? expression->rhs->type
                               : common_type(expression->rhs->type, expression->third->type);
        expression->evaluated =
            make_value(expression->type,
                       expression->lhs->evaluated != 0 ? expression->rhs->evaluated
                                                       : expression->third->evaluated)
                .data;
        return;
    case ExprKind::Unary:
        analyze_expression(expression->lhs, environment);
        for (unsigned attempt = 0; attempt != 2; ++attempt) {
            auto result = evaluate_unary(expression->unary_op, expression_value(*expression->lhs));
            if (result.status == OperationStatus::Defined) {
                expression->type = result.result_type;
                expression->evaluated = result.value;
                return;
            }
            if (expression->unary_op == UnaryOp::Minus &&
                result.status == OperationStatus::UndefinedBehavior) {
                expression->unary_op = UnaryOp::Plus;
                continue;
            }
            throw std::logic_error("unable to repair unary expression");
        }
        throw std::logic_error("unary rewrite did not converge");
    case ExprKind::Binary:
        break;
    }

    analyze_expression(expression->lhs, environment);
    analyze_expression(expression->rhs, environment);
    for (unsigned attempt = 0; attempt != 12; ++attempt) {
        auto result = evaluate_binary(expression->binary_op, expression_value(*expression->lhs),
                                      expression_value(*expression->rhs));
        if (result.status == OperationStatus::Defined) {
            expression->type = result.result_type;
            expression->evaluated = result.value;
            return;
        }

        const bool shift = expression->binary_op == BinaryOp::Shl ||
                           expression->binary_op == BinaryOp::Shr;
        if (shift && is_signed(promote(expression->lhs->type)) &&
            expression->lhs->evaluated < 0) {
            repair_negative_shift_left(expression, environment);
            continue;
        }
        if (shift) {
            if (repair_shift_count(expression, environment)) {
                continue;
            }
            throw std::logic_error("unable to repair shift expression");
        }

        switch (expression->binary_op) {
        case BinaryOp::Add:
            expression->binary_op = BinaryOp::Sub;
            break;
        case BinaryOp::Sub:
            expression->binary_op = BinaryOp::Add;
            break;
        case BinaryOp::Mul:
            expression->binary_op = BinaryOp::Div;
            break;
        case BinaryOp::Div:
        case BinaryOp::Rem:
            expression->binary_op = expression->rhs->evaluated == 0 ? BinaryOp::Mul : BinaryOp::Sub;
            break;
        default:
            throw std::logic_error("unable to repair binary expression");
        }
    }
    throw std::logic_error("binary rewrite did not converge");
}

Value expression_value(const Expression &expression) {
    return make_value(expression.type, expression.evaluated);
}

} // namespace yarpgen

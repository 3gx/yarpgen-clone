#ifndef YARPGEN_EXPR_H
#define YARPGEN_EXPR_H

#include "value.h"

#include <memory>
#include <string>
#include <vector>

namespace yarpgen {

enum class SymbolCategory { Input, Output, Mixed, Local };

struct Symbol {
    std::string name;
    Type type;
    Value value;
    SymbolCategory category;
    unsigned scope_depth;
    bool global;
    bool addressable = true;
};

class Environment {
  public:
    void add(Symbol symbol);
    Symbol *find(const std::string &name);
    const Symbol *find(const std::string &name) const;
    void set(const std::string &name, Value value);
    void prune(unsigned scope_depth);

    std::vector<const Symbol *> readable() const;
    std::vector<const Symbol *> writable() const;
    const std::vector<Symbol> &symbols() const { return symbols_; }

  private:
    std::vector<Symbol> symbols_;
};

enum class ExprKind { Constant, Variable, Unary, Binary, Cast, Conditional };

struct Expression {
    ExprKind kind;
    Type type;
    WideInt evaluated;
    std::string name;
    UnaryOp unary_op;
    BinaryOp binary_op;
    std::unique_ptr<Expression> lhs;
    std::unique_ptr<Expression> rhs;
    std::unique_ptr<Expression> third;
};

std::unique_ptr<Expression> make_constant(Type type, WideInt value);
std::unique_ptr<Expression> make_variable(const Symbol &symbol);
std::unique_ptr<Expression> make_unary(UnaryOp op, std::unique_ptr<Expression> operand);
std::unique_ptr<Expression> make_binary(BinaryOp op, std::unique_ptr<Expression> lhs,
                                        std::unique_ptr<Expression> rhs);
std::unique_ptr<Expression> make_cast(Type type, std::unique_ptr<Expression> operand);
std::unique_ptr<Expression> make_conditional(std::unique_ptr<Expression> condition,
                                             std::unique_ptr<Expression> then_expr,
                                             std::unique_ptr<Expression> else_expr);
std::unique_ptr<Expression> clone_expression(const Expression &expression);

void analyze_expression(std::unique_ptr<Expression> &expression, const Environment &environment);
Value expression_value(const Expression &expression);

} // namespace yarpgen

#endif
